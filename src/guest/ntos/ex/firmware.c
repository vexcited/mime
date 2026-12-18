/*
 * the firmware environment: the uefi variable store behind the NtQuerySystemEnvironmentValueEx family. the layers
 * are windows' own. the system calls validate the caller and take the privilege, the Hal functions turn a request
 * into runtime service calls and the firmware status into an NTSTATUS, and the store below them behaves like the
 * variable services of an edk2 firmware. variables with the non volatile attribute are kept on the drive and
 * come back after a restart, the others live as long as the machine does.
 */
#include "../ntos.h"
#include "../se/se.h"

#ifndef SE_SYSTEM_ENVIRONMENT_PRIVILEGE
#define SE_SYSTEM_ENVIRONMENT_PRIVILEGE 22
#endif

/* ------------------------------------------------------------------ uefi */

#define EFI_VARIABLE_NON_VOLATILE 0x01
#define EFI_VARIABLE_BOOTSERVICE_ACCESS 0x02
#define EFI_VARIABLE_RUNTIME_ACCESS 0x04
#define EFI_VARIABLE_HARDWARE_ERROR_RECORD 0x08
#define EFI_VARIABLE_AUTHENTICATED_WRITE_ACCESS 0x10
#define EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS 0x20
#define EFI_VARIABLE_APPEND_WRITE 0x40
#define EFI_VARIABLE_ATTRIBUTES_MASK 0x7F

typedef ULONG64 EFI_STATUS;
#define EFI_ERROR(code) (0x8000000000000000ull | (code))
#define EFI_SUCCESS 0ull
#define EFI_INVALID_PARAMETER EFI_ERROR(2)
#define EFI_UNSUPPORTED EFI_ERROR(3)
#define EFI_BUFFER_TOO_SMALL EFI_ERROR(5)
#define EFI_DEVICE_ERROR EFI_ERROR(7)
#define EFI_WRITE_PROTECTED EFI_ERROR(8)
#define EFI_OUT_OF_RESOURCES EFI_ERROR(9)
#define EFI_NOT_FOUND EFI_ERROR(14)
#define EFI_SECURITY_VIOLATION EFI_ERROR(26)

/* the table of Hal's HalpConvertEfiToNtStatus, which answers STATUS_UNSUCCESSFUL for what it does not hold. */
static const struct {
    EFI_STATUS Efi;
    NTSTATUS Status;
} g_status_map[] = {
    {EFI_SUCCESS, STATUS_SUCCESS},
    {EFI_ERROR(1), (NTSTATUS)0xC000026C},
    {EFI_ERROR(2), (NTSTATUS)0xC000000D},
    {EFI_ERROR(3), (NTSTATUS)0xC00000BB},
    {EFI_ERROR(4), (NTSTATUS)0xC0000206},
    {EFI_ERROR(5), (NTSTATUS)0xC0000023},
    {EFI_ERROR(6), (NTSTATUS)0xC00000A3},
    {EFI_ERROR(7), (NTSTATUS)0xC0000185},
    {EFI_ERROR(8), (NTSTATUS)0xC00000A2},
    {EFI_ERROR(9), (NTSTATUS)0xC0000454},
    {EFI_ERROR(10), (NTSTATUS)0xC0000185},
    {EFI_ERROR(11), (NTSTATUS)0xC000007F},
    {EFI_ERROR(12), (NTSTATUS)0xC0000178},
    {EFI_ERROR(13), (NTSTATUS)0x8000001C},
    {EFI_ERROR(14), (NTSTATUS)0xC0000100},
    {EFI_ERROR(15), (NTSTATUS)0xC0000022},
    {EFI_ERROR(16), (NTSTATUS)0xC0000185},
    {EFI_ERROR(17), (NTSTATUS)0xC0000088},
    {EFI_ERROR(18), (NTSTATUS)0xC00000B5},
    {EFI_ERROR(19), (NTSTATUS)0xC00000A3},
    {EFI_ERROR(20), (NTSTATUS)0x80000011},
    {EFI_ERROR(21), (NTSTATUS)0xC0000240},
    {EFI_ERROR(22), (NTSTATUS)0xC0000186},
    {EFI_ERROR(23), (NTSTATUS)0xC0000186},
    {EFI_ERROR(24), (NTSTATUS)0xC0000186},
    {EFI_ERROR(25), (NTSTATUS)0xC0000059},
    {EFI_ERROR(26), (NTSTATUS)0xC0000022},
    {EFI_ERROR(27), (NTSTATUS)0xC000003F},
    {1, (NTSTATUS)0xC00A0022},
    {2, (NTSTATUS)0xC0000121},
    {3, (NTSTATUS)0xC0000001},
    {4, (NTSTATUS)0xC0000023},
};

static NTSTATUS efi_to_status(EFI_STATUS efi)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_status_map); i++)
        if (g_status_map[i].Efi == efi)
            return g_status_map[i].Status;
    return STATUS_UNSUCCESSFUL;
}

/* the limits of the store, those of a firmware with a quarter of a megabyte of flash for its variables. */
#define EFI_MAX_NAME_CHARS 255
#define EFI_MAX_VARIABLE_BYTES 0x10000
#define EFI_MAX_HARDWARE_ERROR_BYTES 0x8000
#define EFI_NV_CAPACITY 0x40000
#define EFI_VARIABLE_HEADER_BYTES 60
/* an authenticated write starts with an EFI_TIME and a WIN_CERTIFICATE_UEFI_GUID. */
#define EFI_AUTHENTICATION_2_BYTES 40

static const GUID g_efi_global = {0x8be4df61, 0x93ca, 0x11d2, {0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c}};
static const GUID g_efi_security = {0xd719b2cb, 0x3d3a, 0x4596, {0xa3, 0xbc, 0xda, 0xd0, 0x0e, 0x67, 0x65, 0x6f}};
static const GUID g_efi_hardware_error = {0x414e6bdd, 0xe47b, 0x47cc, {0xb2, 0x44, 0xbb, 0x61, 0x02, 0x0c, 0xf5, 0x16}};
static const GUID g_efi_mor_lock = {
  0xbb983ccf,
  0x151d,
  0x40e1,
  {0xa0, 0x7b, 0x4a, 0x17, 0xbe, 0x16, 0x82, 0x92},
};
static const GUID g_efi_mor = {
  0xe20939be,
  0x32d4,
  0x41be,
  {0xa1, 0x50, 0x89, 0x7f, 0x85, 0xd4, 0x98, 0x29},
};
/* the vendor of the kernel's own variables, which the system calls keep away from callers. */
static const GUID g_secure_boot_vendor = {0x77fa9abd, 0x0359, 0x4d32, {0xbd, 0x60, 0x28, 0xf4, 0xe7, 0x8f, 0x78, 0x4b}};

/* the firmware type of the machine, set at boot from HalBootInfo->host_uefi. */
#define FIRMWARE_TYPE_BIOS 1
#define FIRMWARE_TYPE_UEFI 2
ULONG ExpFirmwareType = FIRMWARE_TYPE_UEFI;

typedef struct EFI_VAR {
    LIST_ENTRY Link;
    GUID Guid;
    ULONG Attributes;
    ULONG DataSize;
    ULONG NameChars;
    BOOLEAN HostMirrored;
    PWCHAR Name;
    PUCHAR Data;
} EFI_VAR;

static LIST_ENTRY g_variables;
static KMUTEX ExpEnvironmentLock;
static BOOLEAN g_loaded;

static ULONG wide_length(PCWSTR s)
{
    ULONG n = 0;
    while (s[n])
        n++;
    return n;
}

static ULONG align4(ULONG value)
{
    return (value + 3) & ~3u;
}

static BOOLEAN name_equals(PCWSTR a, PCWSTR b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static EFI_VAR *variable_allocate(PCWSTR name, ULONG chars, const GUID *guid, ULONG attributes, ULONG data_size)
{
    EFI_VAR *var = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(EFI_VAR) + (chars + 1) * sizeof(WCHAR) + data_size,
                                   KI_TAG('E', 'f', 'i', 'V'));
    if (!var)
        return nullptr;
    var->Guid = *guid;
    var->Attributes = attributes;
    var->DataSize = data_size;
    var->NameChars = chars;
    var->Name = (PWCHAR)(var + 1);
    memcpy(var->Name, name, chars * sizeof(WCHAR));
    var->Name[chars] = 0;
    var->Data = (PUCHAR)(var->Name + chars + 1);
    return var;
}

/* what a variable takes of the flash: a header, the name and the data, each padded. */
static ULONG variable_cost(const EFI_VAR *var)
{
    return align4(EFI_VARIABLE_HEADER_BYTES + align4((var->NameChars + 1) * sizeof(WCHAR)) + var->DataSize);
}

/* the variables a program at runtime sees are the ones that allow runtime access. */
static EFI_VAR *variable_find(PCWSTR name, const GUID *guid)
{
    for (PLIST_ENTRY e = g_variables.Flink; e != &g_variables; e = e->Flink) {
        EFI_VAR *var = CONTAINING_RECORD(e, EFI_VAR, Link);
        if ((var->Attributes & EFI_VARIABLE_RUNTIME_ACCESS) && !memcmp(&var->Guid, guid, sizeof(GUID)) &&
            name_equals(var->Name, name))
            return var;
    }
    return nullptr;
}

/* ------------------------------------------------------------------ the non volatile part on the drive */

/*
 * two slots, each a header and every non volatile variable, written alternately. the header holds a sequence
 * number and a crc, so a write cut short leaves the previous slot to be read.
 */
#define NV_MAGIC 0x4946454Du /* "MEFI". */
#define NV_VERSION 1
#define NV_RECORD_HEADER 28

typedef struct NV_HEADER {
    ULONG Magic;
    ULONG Version;
    ULONG64 Sequence;
    ULONG Length;
    ULONG Crc;
} NV_HEADER;

#define NV_SLOT_BYTES (sizeof(NV_HEADER) + EFI_NV_CAPACITY)

static ULONG64 g_nv_sequence;

static ULONG crc32(ULONG crc, const UCHAR *p, SIZE_T size)
{
    static const ULONG nibble[16] = {0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
                                     0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
                                     0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    crc = ~crc;
    while (size--) {
        crc ^= *p++;
        crc = nibble[crc & 15] ^ (crc >> 4);
        crc = nibble[crc & 15] ^ (crc >> 4);
    }
    return ~crc;
}

static ULONG header_crc(const NV_HEADER *header, const UCHAR *payload)
{
    NV_HEADER copy = *header;
    copy.Crc = 0;
    return crc32(crc32(0, (const UCHAR *)&copy, sizeof(copy)), payload, header->Length);
}

static NTSTATUS nv_open(BOOLEAN create, PFILE_OBJECT *file)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\Windows\\System32\\config\\efivars.nvram");
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE handle;
    IO_STATUS_BLOCK io;
    NTSTATUS status = IopCreateFile(&handle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &attributes, &io,
                                    FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, create ? FILE_OPEN_IF : FILE_OPEN,
                                    FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH,
                                    KernelMode);
    if (!NT_SUCCESS(status))
        return status;
    status = ObReferenceHandle(handle, IoFileObjectTypeObject, KernelMode, (PVOID *)file, nullptr);
    ZwClose(handle);
    return status;
}

static ULONG serialize(PUCHAR out)
{
    ULONG at = 0;
    for (PLIST_ENTRY e = g_variables.Flink; e != &g_variables; e = e->Flink) {
        EFI_VAR *var = CONTAINING_RECORD(e, EFI_VAR, Link);
        if (var->HostMirrored || !(var->Attributes & EFI_VARIABLE_NON_VOLATILE))
            continue;
        ULONG name_bytes = (var->NameChars + 1) * sizeof(WCHAR);
        if (out) {
            memcpy(out + at, &var->Attributes, 4);
            memcpy(out + at + 4, &name_bytes, 4);
            memcpy(out + at + 8, &var->DataSize, 4);
            memcpy(out + at + 12, &var->Guid, 16);
            memcpy(out + at + NV_RECORD_HEADER, var->Name, name_bytes);
            memset(out + at + NV_RECORD_HEADER + name_bytes, 0, align4(name_bytes) - name_bytes);
            memcpy(out + at + NV_RECORD_HEADER + align4(name_bytes), var->Data, var->DataSize);
            memset(out + at + NV_RECORD_HEADER + align4(name_bytes) + var->DataSize, 0,
                   align4(var->DataSize) - var->DataSize);
        }
        at += NV_RECORD_HEADER + align4(name_bytes) + align4(var->DataSize);
    }
    return at;
}

/* writes every non volatile variable to the slot the newest write did not use. */
static NTSTATUS nv_save(void)
{
    ULONG length = serialize(nullptr);
    if (length > EFI_NV_CAPACITY)
        return STATUS_DISK_FULL;
    PUCHAR block = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(NV_HEADER) + length, KI_TAG('E', 'f', 'i', 'N'));
    if (!block)
        return STATUS_INSUFFICIENT_RESOURCES;
    serialize(block + sizeof(NV_HEADER));
    NV_HEADER header = {NV_MAGIC, NV_VERSION, g_nv_sequence + 1, length, 0};
    header.Crc = header_crc(&header, block + sizeof(NV_HEADER));
    memcpy(block, &header, sizeof(header));
    PFILE_OBJECT file;
    NTSTATUS status = nv_open(TRUE, &file);
    if (NT_SUCCESS(status)) {
        IO_STACK_LOCATION params = {};
        params.Parameters.Write.Length = sizeof(NV_HEADER) + length;
        params.Parameters.Write.ByteOffset.QuadPart = (LONGLONG)((header.Sequence & 1) * NV_SLOT_BYTES);
        IO_STATUS_BLOCK io = {};
        status = IopSynchronousRequest(file, IRP_MJ_WRITE, 0, block, sizeof(NV_HEADER) + length, &params, &io);
        if (NT_SUCCESS(status) && io.Information != sizeof(NV_HEADER) + length)
            status = STATUS_DISK_FULL;
        if (NT_SUCCESS(status))
            status = IopSynchronousRequest(file, IRP_MJ_FLUSH_BUFFERS, 0, nullptr, 0, nullptr, nullptr);
        ObDereferenceObject(file);
    }
    ExFreePool(block);
    if (NT_SUCCESS(status))
        g_nv_sequence = header.Sequence;
    else
        KiLogPrintf("firmware: variables not saved: %08x", status);
    return status;
}

/* the newest slot that is whole, or nothing. */
static PUCHAR nv_read_slot(PFILE_OBJECT file, ULONG64 file_size, ULONG slot, NV_HEADER *header)
{
    ULONG64 offset = (ULONG64)slot * NV_SLOT_BYTES;
    ULONG got;
    if (file_size < offset + sizeof(NV_HEADER) ||
        !NT_SUCCESS(IoReadFileObject(file, header, sizeof(*header), offset, &got)) || got != sizeof(*header) ||
        header->Magic != NV_MAGIC || header->Version != NV_VERSION || header->Length > EFI_NV_CAPACITY ||
        file_size < offset + sizeof(NV_HEADER) + header->Length)
        return nullptr;
    PUCHAR payload = ExAllocatePool2(POOL_FLAG_NON_PAGED, header->Length + 1, KI_TAG('E', 'f', 'i', 'N'));
    if (!payload)
        return nullptr;
    if (header->Length && (!NT_SUCCESS(IoReadFileObject(file, payload, header->Length, offset + sizeof(NV_HEADER), &got)) ||
                           got != header->Length)) {
        ExFreePool(payload);
        return nullptr;
    }
    if (header_crc(header, payload) != header->Crc) {
        ExFreePool(payload);
        return nullptr;
    }
    return payload;
}

static BOOLEAN read_only(PCWSTR name, const GUID *guid);
static BOOLEAN authenticated(PCWSTR name, const GUID *guid);

static void nv_parse(const UCHAR *p, ULONG length)
{
    ULONG at = 0;
    while (at < length) {
        ULONG attributes, name_bytes, data_size;
        GUID guid;
        if (length - at < NV_RECORD_HEADER)
            break;
        memcpy(&attributes, p + at, 4);
        memcpy(&name_bytes, p + at + 4, 4);
        memcpy(&data_size, p + at + 8, 4);
        memcpy(&guid, p + at + 12, 16);
        ULONG room = length - at - NV_RECORD_HEADER;
        if (name_bytes < 2 || name_bytes > (EFI_MAX_NAME_CHARS + 1) * sizeof(WCHAR) || (name_bytes & 1) ||
            align4(name_bytes) > room || data_size > room - align4(name_bytes) ||
            !(attributes & EFI_VARIABLE_NON_VOLATILE))
            break;
        const WCHAR *name = (const WCHAR *)(p + at + NV_RECORD_HEADER);
        ULONG chars = name_bytes / sizeof(WCHAR) - 1;
        if (name[chars] || wide_length(name) != chars)
            break;
        if (authenticated(name, &guid) || read_only(name, &guid)) {
            at += NV_RECORD_HEADER + align4(name_bytes) + align4(data_size);
            continue;
        }
        EFI_VAR *var = variable_allocate(name, chars, &guid, attributes, data_size);
        if (!var)
            break;
        memcpy(var->Data, p + at + NV_RECORD_HEADER + align4(name_bytes), data_size);
        BOOLEAN duplicate = FALSE;
        for (PLIST_ENTRY e = g_variables.Flink; e != &g_variables && !duplicate; e = e->Flink) {
            EFI_VAR *old = CONTAINING_RECORD(e, EFI_VAR, Link);
            duplicate = !memcmp(&old->Guid, &guid, sizeof(GUID)) && name_equals(old->Name, name);
        }
        if (duplicate)
            ExFreePool(var);
        else
            InsertTailList(&g_variables, &var->Link);
        at += NV_RECORD_HEADER + align4(name_bytes) + align4(data_size);
    }
}

static void nv_load(void)
{
    PFILE_OBJECT file;
    if (!NT_SUCCESS(nv_open(FALSE, &file)))
        return;
    ULONG64 size;
    if (NT_SUCCESS(IoQueryFileSize(file, &size))) {
        NV_HEADER best = {}, header;
        PUCHAR payload = nullptr;
        for (ULONG slot = 0; slot < 2; slot++) {
            PUCHAR candidate = nv_read_slot(file, size, slot, &header);
            if (!candidate)
                continue;
            if (!payload || header.Sequence > best.Sequence) {
                if (payload)
                    ExFreePool(payload);
                payload = candidate;
                best = header;
            } else {
                ExFreePool(candidate);
            }
        }
        if (payload) {
            nv_parse(payload, best.Length);
            g_nv_sequence = best.Sequence;
            ExFreePool(payload);
        } else if (size) {
            KiLogPrintf("firmware: the saved variables are damaged and left out");
        }
    }
    ObDereferenceObject(file);
}

/* ------------------------------------------------------------------ the variable services */

/* firmware setup variables mirror the host's /sys/firmware/efi/efivars state; read-only to callers. */
static const struct {
    PCWSTR Name;
    UCHAR Bit;
} g_firmware_variables[] = {
    {L"SecureBoot", 1u << 0}, {L"SetupMode", 1u << 1}, {L"AuditMode", 1u << 2},
    {L"DeployedMode", 1u << 3}, {L"VendorKeys", 1u << 4},
};

static void query_gpt_partition(ULONG part_num, ULONG64 *start_lba,
                                ULONG64 *size_lba, UCHAR guid[16])
{
  ULONG64 fallback_start = 2048ull;
  ULONG64 fallback_size = 206848ull;
  if (part_num == 2u) {
    fallback_start = 208896ull;
    fallback_size = 186368ull;
  }
  else if (part_num == 3u) {
    fallback_start = 395264ull;
    fallback_size = 16384ull;
  }
  else if (part_num == 4u) {
    fallback_start = 411648ull;
    ULONG64 total_lba =
      HalBootInfo && HalBootInfo->drive.size_bytes >= 512ull
        ? HalBootInfo->drive.size_bytes / 512ull
        : 0x10000000ull;
    fallback_size = total_lba > 411648ull + 34ull
                      ? total_lba - 34ull - 411648ull + 1ull
                      : 0x100000ull;
  }
  if (start_lba)
    *start_lba = fallback_start;
  if (size_lba)
    *size_lba = fallback_size;
  if (guid)
    MimeGptPartGuid(&HalBootInfo->drive, part_num, guid);

  if (!part_num || part_num > 128u || !KeGetCurrentPrcb() ||
      !KiCurrentThread() || !IoFileObjectTypeObject ||
      KeGetCurrentIrql() != PASSIVE_LEVEL)
    return;
  UNICODE_STRING dev_name;
  RtlInitUnicodeString(&dev_name, L"\\Device\\Harddisk0\\DR0");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &dev_name,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  HANDLE h = nullptr;
  IO_STATUS_BLOCK iosb = {};
  if (!NT_SUCCESS(ZwOpenFile(&h, FILE_READ_DATA | SYNCHRONIZE, &oa, &iosb,
                             FILE_SHARE_READ | FILE_SHARE_WRITE,
                             FILE_SYNCHRONOUS_IO_NONALERT)))
    return;
  UCHAR hdr[512] = {};
  LARGE_INTEGER off = {.QuadPart = 512};
  if (NT_SUCCESS(ZwReadFile(h, nullptr, nullptr, nullptr, &iosb, hdr,
                            sizeof(hdr), &off, nullptr)) &&
      iosb.Information >= 92 && !memcmp(hdr, "EFI PART", 8)) {
    ULONG64 entries_lba = 0;
    ULONG num_entries = 0, entry_size = 0;
    memcpy(&entries_lba, hdr + 72, sizeof(entries_lba));
    memcpy(&num_entries, hdr + 80, sizeof(num_entries));
    memcpy(&entry_size, hdr + 84, sizeof(entry_size));
    if (entries_lba >= 2 && part_num <= num_entries && entry_size >= 128 &&
        entry_size <= 512) {
      ULONG64 byte_off = entries_lba * 512ull +
                         (ULONG64)(part_num - 1u) * entry_size;
      ULONG64 aligned_off = byte_off & ~511ull;
      ULONG delta = (ULONG)(byte_off - aligned_off);
      UCHAR sector[1024] = {};
      off.QuadPart = (LONGLONG)aligned_off;
      if (NT_SUCCESS(ZwReadFile(h, nullptr, nullptr, nullptr, &iosb, sector,
                                sizeof(sector), &off, nullptr)) &&
          iosb.Information >= delta + 56u) {
        const UCHAR *ent = sector + delta;
        ULONG64 first_lba = 0, last_lba = 0;
        memcpy(&first_lba, ent + 32, sizeof(first_lba));
        memcpy(&last_lba, ent + 40, sizeof(last_lba));
        if (first_lba && last_lba >= first_lba) {
          if (start_lba)
            *start_lba = first_lba;
          if (size_lba)
            *size_lba = last_lba - first_lba + 1ull;
          if (guid)
            memcpy(guid, ent + 16, 16);
        }
      }
    }
  }
  ZwClose(h);
}

static void store_populate(void)
{
    InitializeListHead(&g_variables);
    const UCHAR values[5] = {
        HalBootInfo->sb_enabled, HalBootInfo->sb_setup_mode, HalBootInfo->sb_audit_mode,
        HalBootInfo->sb_deployed_mode, HalBootInfo->sb_vendor_keys,
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_firmware_variables); i++) {
        if (!(HalBootInfo->sb_flags & g_firmware_variables[i].Bit))
            continue;
        EFI_VAR *var = variable_allocate(g_firmware_variables[i].Name, wide_length(g_firmware_variables[i].Name),
                                         &g_efi_global, EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS, 1);
        if (!var)
            continue;
        var->Data[0] = values[i];
        InsertTailList(&g_variables, &var->Link);
    }
    static const struct {
        PCWSTR Name;
        const GUID *Guid;
        ULONG DefaultAttrs;
    } host_vars[MIME_BOOT_EFI_VARS] = {
        {L"PK", &g_efi_global,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS |
             EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS},
        {L"KEK", &g_efi_global,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS |
             EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS},
        {L"db", &g_efi_security,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS |
             EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS},
        {L"dbx", &g_efi_security,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS |
             EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS},
        {L"PKDefault", &g_efi_global,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS},
        {L"KEKDefault", &g_efi_global,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS},
        {L"dbDefault", &g_efi_global,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS},
        {L"dbxDefault", &g_efi_global,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS},
        {L"SignatureSupport", &g_efi_global,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS},
        {L"BootCurrent", &g_efi_global,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS},
        {L"BootOrder", &g_efi_global,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS},
        {L"MemoryOverwriteRequestControlLock", &g_efi_mor_lock,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS},
        {L"MemoryOverwriteRequestControl", &g_efi_mor,
         EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
             EFI_VARIABLE_RUNTIME_ACCESS},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(host_vars); i++) {
        const MimeBootEfiVar *src = &HalBootInfo->sb_vars[i];
        if (!src->phys || !src->size)
            continue;
        ULONG attrs = src->attributes ? src->attributes : host_vars[i].DefaultAttrs;
        EFI_VAR *var = variable_allocate(host_vars[i].Name,
                                         wide_length(host_vars[i].Name),
                                         host_vars[i].Guid, attrs, src->size);
        if (!var)
            continue;
        var->HostMirrored = TRUE;
        memcpy(var->Data, HalPhysmap(src->phys), src->size);
        InsertTailList(&g_variables, &var->Link);
    }
    if (HalBootInfo->host_uefi) {
      USHORT boot_id = 0x0001u;
      EFI_VAR *bc = variable_find(L"BootCurrent", &g_efi_global);
      if (bc && bc->DataSize == sizeof(USHORT)) {
        memcpy(&boot_id, bc->Data, sizeof(boot_id));
      }
      else {
        if (bc) {
          RemoveEntryList(&bc->Link);
          ExFreePool(bc);
        }
        ULONG bc_attrs = EFI_VARIABLE_BOOTSERVICE_ACCESS |
                         EFI_VARIABLE_RUNTIME_ACCESS;
        bc = variable_allocate(L"BootCurrent", 11, &g_efi_global, bc_attrs,
                               sizeof(USHORT));
        if (bc) {
          memcpy(bc->Data, &boot_id, sizeof(boot_id));
          bc->HostMirrored = TRUE;
          InsertTailList(&g_variables, &bc->Link);
        }
      }

      ULONG attrs = EFI_VARIABLE_NON_VOLATILE |
                    EFI_VARIABLE_BOOTSERVICE_ACCESS |
                    EFI_VARIABLE_RUNTIME_ACCESS;
      EFI_VAR *bo = variable_find(L"BootOrder", &g_efi_global);
      if (!bo || bo->DataSize < sizeof(USHORT) || (bo->DataSize & 1u)) {
        if (bo) {
          RemoveEntryList(&bo->Link);
          ExFreePool(bo);
        }
        bo = variable_allocate(L"BootOrder", 9, &g_efi_global, attrs,
                               sizeof(USHORT));
        if (bo) {
          memcpy(bo->Data, &boot_id, sizeof(boot_id));
          bo->HostMirrored = TRUE;
          InsertTailList(&g_variables, &bo->Link);
        }
      }

      WCHAR boot_name[12];
      _snwprintf(boot_name, RTL_NUMBER_OF(boot_name), L"Boot%04X",
                 (ULONG)boot_id);
      if (!variable_find(boot_name, &g_efi_global)) {
        static const WCHAR desc[] = L"Windows Boot Manager";
        static const WCHAR loader[] = L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
        static const WCHAR bcd_opt[] =
          L"BCDOBJECT={9dea862c-5cdd-4e70-acc1-f32b344d4795}";
        UCHAR esp_guid[16] = {};
        ULONG64 part_start = 0, part_size = 0;
        query_gpt_partition(2u, &part_start, &part_size, esp_guid);
        ULONG hd_len = 42u;
        ULONG fp_len = 4u + (ULONG)sizeof(loader);
        ULONG end_len = 4u;
        USHORT dp_len = (USHORT)(hd_len + fp_len + end_len);
        ULONG opt_len = 0x88u;
        ULONG total = 6u + (ULONG)sizeof(desc) + dp_len + opt_len;
        EFI_VAR *var = variable_allocate(boot_name, 8, &g_efi_global, attrs,
                                         total);
        if (var) {
          UCHAR *buf = var->Data;
          ULONG at = 0;
          ULONG load_attrs = 1u;
          memcpy(buf + at, &load_attrs, sizeof(load_attrs));
          at += 4;
          memcpy(buf + at, &dp_len, sizeof(dp_len));
          at += 2;
          memcpy(buf + at, desc, sizeof(desc));
          at += (ULONG)sizeof(desc);
          buf[at + 0] = 0x04;
          buf[at + 1] = 0x01;
          buf[at + 2] = (UCHAR)hd_len;
          buf[at + 3] = 0;
          ULONG part_num = 2u;
          memcpy(buf + at + 4, &part_num, sizeof(part_num));
          memcpy(buf + at + 8, &part_start, sizeof(part_start));
          memcpy(buf + at + 16, &part_size, sizeof(part_size));
          memcpy(buf + at + 24, esp_guid, 16);
          buf[at + 40] = 0x02;
          buf[at + 41] = 0x02;
          at += hd_len;
          buf[at + 0] = 0x04;
          buf[at + 1] = 0x04;
          buf[at + 2] = (UCHAR)(fp_len & 0xFFu);
          buf[at + 3] = (UCHAR)(fp_len >> 8);
          memcpy(buf + at + 4, loader, sizeof(loader));
          at += fp_len;
          buf[at + 0] = 0x7F;
          buf[at + 1] = 0xFF;
          buf[at + 2] = 0x04;
          buf[at + 3] = 0x00;
          at += end_len;

          UCHAR *opt = buf + at;
          memset(opt, 0, opt_len);
          memcpy(opt, "WINDOWS", 8);
          ULONG v1 = 1u, vlen = opt_len, voff = 0x78u;
          memcpy(opt + 8, &v1, 4);
          memcpy(opt + 12, &vlen, 4);
          memcpy(opt + 20, &voff, 4);
          memcpy(opt + 24, bcd_opt, sizeof(bcd_opt));
          ULONG tail[3] = {1u, 0x10u, 4u};
          memcpy(opt + 0x7Cu, tail, sizeof(tail));

          var->HostMirrored = TRUE;
          InsertTailList(&g_variables, &var->Link);
        }
      }
    }
}

static void store_ready(void)
{
    if (g_loaded)
        return;
    g_loaded = TRUE;
    nv_load();
}

static BOOLEAN read_only(PCWSTR name, const GUID *guid) {
  static const PCWSTR extra_ro[] = {
      L"PKDefault", L"KEKDefault",       L"dbDefault",
      L"dbxDefault", L"SignatureSupport", L"BootCurrent",
  };
  if (memcmp(guid, &g_efi_global, sizeof(GUID)))
    return FALSE;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_firmware_variables); i++)
    if (name_equals(name, g_firmware_variables[i].Name))
      return TRUE;
  for (ULONG i = 0; i < RTL_NUMBER_OF(extra_ro); i++)
    if (name_equals(name, extra_ro[i]))
      return TRUE;
  return FALSE;
}

/* the keys of secure boot take only writes signed by a key above them, which no caller of ours can make. */
static BOOLEAN authenticated(PCWSTR name, const GUID *guid)
{
    static const PCWSTR global[] = {L"PK", L"KEK"};
    static const PCWSTR security[] = {L"db", L"dbx", L"dbt", L"dbr"};
    if (!memcmp(guid, &g_efi_global, sizeof(GUID))) {
        for (ULONG i = 0; i < RTL_NUMBER_OF(global); i++)
            if (name_equals(name, global[i]))
                return TRUE;
    } else if (!memcmp(guid, &g_efi_security, sizeof(GUID))) {
        for (ULONG i = 0; i < RTL_NUMBER_OF(security); i++)
            if (name_equals(name, security[i]))
                return TRUE;
    }
    return FALSE;
}

/* HwErrRec followed by four hexadecimal digits. */
static BOOLEAN hardware_error_name(PCWSTR name, const GUID *guid)
{
    static const WCHAR prefix[] = L"HwErrRec";
    if (memcmp(guid, &g_efi_hardware_error, sizeof(GUID)) || wide_length(name) != 12)
        return FALSE;
    for (ULONG i = 0; i < 8; i++)
        if (name[i] != prefix[i])
            return FALSE;
    for (ULONG i = 8; i < 12; i++)
        if (!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'A' && name[i] <= 'F')))
            return FALSE;
    return TRUE;
}

static ULONG nv_used(const EFI_VAR *except)
{
    ULONG used = 0;
    for (PLIST_ENTRY e = g_variables.Flink; e != &g_variables; e = e->Flink) {
        EFI_VAR *var = CONTAINING_RECORD(e, EFI_VAR, Link);
        if (var != except && !var->HostMirrored &&
            (var->Attributes & EFI_VARIABLE_NON_VOLATILE))
            used += variable_cost(var);
    }
    return used;
}

/* GetVariable, with the copy of the data to a user buffer as a fault that is reported apart. */
static EFI_STATUS efi_get_variable(PCWSTR name, const GUID *guid, PULONG attributes, PULONG64 size, PVOID data,
                                   NTSTATUS *fault, BOOLEAN user_buffer)
{
    EFI_VAR *var = variable_find(name, guid);
    if (!var)
        return EFI_NOT_FOUND;
    EFI_STATUS status = EFI_SUCCESS;
    if (*size >= var->DataSize) {
        if (!data)
            return EFI_INVALID_PARAMETER;
        if (user_buffer) {
            *fault = KiCopyToUser(data, var->Data, var->DataSize);
            if (!NT_SUCCESS(*fault))
                return EFI_DEVICE_ERROR;
        } else {
            memcpy(data, var->Data, var->DataSize);
        }
    } else {
        status = EFI_BUFFER_TOO_SMALL;
    }
    *size = var->DataSize;
    if (attributes)
        *attributes = var->Attributes;
    return status;
}

/* SetVariable: a write of nothing or without access attributes deletes, as the specification has it. */
static EFI_STATUS efi_set_variable(PCWSTR name, const GUID *guid, ULONG attributes, ULONG64 size, const void *data)
{
    ULONG chars = wide_length(name);
    if (!chars || chars > EFI_MAX_NAME_CHARS)
        return EFI_INVALID_PARAMETER;
    if (attributes & ~EFI_VARIABLE_ATTRIBUTES_MASK)
        return EFI_INVALID_PARAMETER;
    if ((attributes & (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)) == EFI_VARIABLE_RUNTIME_ACCESS)
        return EFI_INVALID_PARAMETER;
    if (attributes & EFI_VARIABLE_HARDWARE_ERROR_RECORD) {
        if ((attributes & 7) != 7 || !hardware_error_name(name, guid))
            return EFI_INVALID_PARAMETER;
    }
    if (attributes & EFI_VARIABLE_AUTHENTICATED_WRITE_ACCESS)
        return EFI_UNSUPPORTED;
    if (read_only(name, guid))
        return EFI_WRITE_PROTECTED;
    if (attributes & EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS) {
        /* the signature cannot be checked against keys that are not there, so the write is refused. */
        return size < EFI_AUTHENTICATION_2_BYTES ? EFI_INVALID_PARAMETER : EFI_SECURITY_VIOLATION;
    }
    if (authenticated(name, guid))
        return EFI_SECURITY_VIOLATION;

    EFI_VAR *old = variable_find(name, guid);
    BOOLEAN append = (attributes & EFI_VARIABLE_APPEND_WRITE) != 0;
    attributes &= ~EFI_VARIABLE_APPEND_WRITE;
    if (size == 0 || !(attributes & (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS))) {
        if (append && size == 0)
            return EFI_SUCCESS;
        if (!old)
            return EFI_NOT_FOUND;
        PLIST_ENTRY before = old->Link.Blink;
        RemoveEntryList(&old->Link);
        if ((old->Attributes & EFI_VARIABLE_NON_VOLATILE) && !NT_SUCCESS(nv_save())) {
            InsertHeadList(before, &old->Link);
            return EFI_DEVICE_ERROR;
        }
        ExFreePool(old);
        return EFI_SUCCESS;
    }

    ULONG limit = (attributes & EFI_VARIABLE_HARDWARE_ERROR_RECORD) ? EFI_MAX_HARDWARE_ERROR_BYTES
                                                                     : EFI_MAX_VARIABLE_BYTES;
    ULONG kept = old && append ? old->DataSize : 0;
    ULONG overhead = EFI_VARIABLE_HEADER_BYTES + align4((chars + 1) * sizeof(WCHAR)) + kept;
    if (overhead > limit || size > limit - overhead)
        return EFI_INVALID_PARAMETER;
    if (old && (old->Attributes != attributes))
        return EFI_INVALID_PARAMETER;
    EFI_VAR *var = variable_allocate(name, chars, guid, attributes, kept + (ULONG)size);
    if (!var)
        return EFI_OUT_OF_RESOURCES;
    if (kept)
        memcpy(var->Data, old->Data, kept);
    memcpy(var->Data + kept, data, (SIZE_T)size);
    if ((attributes & EFI_VARIABLE_NON_VOLATILE) && nv_used(old) + variable_cost(var) > EFI_NV_CAPACITY) {
        ExFreePool(var);
        return EFI_OUT_OF_RESOURCES;
    }
    PLIST_ENTRY before = old ? old->Link.Blink : nullptr;
    if (old)
        RemoveEntryList(&old->Link);
    InsertTailList(&g_variables, &var->Link);
    if ((attributes & EFI_VARIABLE_NON_VOLATILE) && !NT_SUCCESS(nv_save())) {
        RemoveEntryList(&var->Link);
        if (old)
            InsertHeadList(before, &old->Link);
        ExFreePool(var);
        return EFI_DEVICE_ERROR;
    }
    if (old)
        ExFreePool(old);
    return EFI_SUCCESS;
}

/* ------------------------------------------------------------------ hal */

/* a name longer than the 255 characters the runtime keeps comes out empty, which names nothing. */
static PCWSTR hal_name(PCWSTR name)
{
    ULONG n = 0;
    while (n <= EFI_MAX_NAME_CHARS && name[n])
        n++;
    return n > EFI_MAX_NAME_CHARS ? L"" : name;
}

static NTSTATUS hal_get_environment_variable_ex(PCWSTR name, const GUID *guid, PVOID data, PULONG size, PULONG attributes,
                                                BOOLEAN user_buffer)
{
    NTSTATUS fault = STATUS_SUCCESS;
    ULONG64 length = *size;
    EFI_STATUS efi = efi_get_variable(hal_name(name), guid, attributes, &length, data, &fault, user_buffer);
    *size = (ULONG)length;
    return NT_SUCCESS(fault) ? efi_to_status(efi) : fault;
}

/*
 * a write deletes the variable first and then writes it with the runtime and boot service attributes added, so
 * a write that fails leaves the old value gone. the variable must be non volatile.
 */
static NTSTATUS HalSetEnvironmentVariableEx(PCWSTR name, const GUID *guid, const void *data, ULONG size,
                                            ULONG attributes)
{
    if (!(attributes & EFI_VARIABLE_NON_VOLATILE))
        return STATUS_INVALID_PARAMETER;
    name = hal_name(name);
    NTSTATUS status;
    if (attributes & EFI_VARIABLE_APPEND_WRITE)
        status = STATUS_INVALID_PARAMETER;
    else
        status = efi_to_status(efi_set_variable(name, guid, 0, 0, nullptr));
    if (size)
        status = efi_to_status(efi_set_variable(name, guid,
                                                attributes | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                                                size, data));
    return status;
}

typedef struct ENUM_OUT {
    PUCHAR Base;
    NTSTATUS Fault;
    BOOLEAN User;
} ENUM_OUT;

static void enum_put(ENUM_OUT *out, ULONG offset, const void *src, ULONG length)
{
    if (!NT_SUCCESS(out->Fault))
        return;
    if (out->User)
        out->Fault = KiCopyToUser(out->Base + offset, src, length);
    else
        memcpy(out->Base + offset, src, length);
}

/*
 * writes the names, or the names with their values and attributes, of the variables that fit the buffer and
 * counts the room all of them need, which comes back as the length with STATUS_BUFFER_TOO_SMALL.
 */
static NTSTATUS hal_enumerate_environment_variables_ex(ULONG klass, PUCHAR buffer, PULONG length, BOOLEAN user_buffer)
{
    if (klass - 1 > 1 || ((ULONG_PTR)buffer & 3))
        return STATUS_INVALID_PARAMETER;
    ENUM_OUT out = {buffer, STATUS_SUCCESS, user_buffer};
    ULONG header = klass == 1 ? 20 : 32;
    ULONG remaining = *length;
    ULONG offset = 0, last = 0;
    BOOLEAN have_last = FALSE, writing = remaining != 0;
    NTSTATUS result = STATUS_SUCCESS;
    for (PLIST_ENTRY e = g_variables.Flink; e != &g_variables; e = e->Flink) {
        EFI_VAR *var = CONTAINING_RECORD(e, EFI_VAR, Link);
        if (!(var->Attributes & EFI_VARIABLE_RUNTIME_ACCESS))
            continue;
        ULONG aligned = align4(offset);
        if (aligned != offset) {
            ULONG pad = aligned - offset;
            offset = aligned;
            if (remaining < pad) {
                writing = FALSE;
                remaining = 0;
                result = STATUS_BUFFER_TOO_SMALL;
            } else {
                remaining -= pad;
            }
        }
        ULONG name_bytes = (var->NameChars + 1) * sizeof(WCHAR);
        ULONG need = name_bytes + header;
        if (klass != 1)
            need = align4(need);
        if (remaining < need)
            result = STATUS_BUFFER_TOO_SMALL;
        BOOLEAN fits = remaining >= need;
        ULONG after = fits ? remaining - need : 0;
        writing = fits && writing;
        if (klass == 1) {
            if (writing) {
                enum_put(&out, offset + 4, &var->Guid, sizeof(GUID));
                enum_put(&out, offset + 20, var->Name, name_bytes);
                if (have_last) {
                    ULONG next = offset - last;
                    enum_put(&out, last, &next, 4);
                }
                last = offset;
                have_last = TRUE;
            }
            remaining = after;
            offset += need;
            continue;
        }
        if (writing) {
            enum_put(&out, offset + 16, &var->Guid, sizeof(GUID));
            enum_put(&out, offset + 32, var->Name, name_bytes);
            ULONG value_offset = need;
            enum_put(&out, offset + 4, &value_offset, 4);
            enum_put(&out, offset + 12, &var->Attributes, 4);
        }
        if (writing && after >= var->DataSize) {
            enum_put(&out, offset + need, var->Data, var->DataSize);
            enum_put(&out, offset + 8, &var->DataSize, 4);
            remaining = after - var->DataSize;
            if (have_last) {
                ULONG next = offset - last;
                enum_put(&out, last, &next, 4);
            }
            last = offset;
            have_last = TRUE;
        } else {
            remaining = 0;
            result = STATUS_BUFFER_TOO_SMALL;
            writing = FALSE;
        }
        offset += var->DataSize + need;
    }
    if (have_last) {
        ULONG zero = 0;
        enum_put(&out, last, &zero, 4);
    }
    *length = offset;
    return NT_SUCCESS(out.Fault) ? result : out.Fault;
}

/* ------------------------------------------------------------------ kernel callers */

static PWCHAR name_copy(PCUNICODE_STRING name)
{
    PWCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)name->Length + sizeof(WCHAR), KI_TAG('E', 'n', 'v', 'r'));
    if (!copy)
        return nullptr;
    memcpy(copy, name->Buffer, name->Length);
    copy[name->Length / sizeof(WCHAR)] = 0;
    return copy;
}

static void lock_store(void)
{
    KeWaitForSingleObject(&ExpEnvironmentLock, Executive, KernelMode, FALSE, nullptr);
    store_ready();
}

static void unlock_store(void)
{
    KeReleaseMutex(&ExpEnvironmentLock, FALSE);
}

static void boot_store_init(void);

void ExpInitializeFirmware(void)
{
    ExpFirmwareType = HalBootInfo->host_uefi ? FIRMWARE_TYPE_UEFI : FIRMWARE_TYPE_BIOS;
    KeInitializeMutex(&ExpEnvironmentLock, 0);
    store_populate();
    boot_store_init();
}

/* what the kernel tells of the firmware type, the way ExGetFirmwareType does. */
ULONG NTAPI ExGetFirmwareType(void)
{
    return ExpFirmwareType;
}

/* the attributes always come back, the 0xDEADBEEF of the stack when the variable is not there. */
static NTSTATUS get_variable(PCWSTR name, const GUID *guid, PVOID buffer, PULONG size, PULONG attributes)
{
    ULONG value = 0xDEADBEEF;
    lock_store();
    NTSTATUS status = hal_get_environment_variable_ex(name, guid, buffer, size, &value, FALSE);
    unlock_store();
    if (attributes)
        *attributes = value;
    return status;
}

NTSTATUS NTAPI ExGetFirmwareEnvironmentVariable(PUNICODE_STRING name, PGUID guid, PVOID buffer, PULONG size,
                                                PULONG attributes)
{
    if (ExpFirmwareType != FIRMWARE_TYPE_UEFI)
        return STATUS_NOT_IMPLEMENTED;
    PWCHAR copy = name_copy(name);
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = get_variable(copy, guid, buffer, size, attributes);
    ExFreePool(copy);
    return status;
}

static NTSTATUS set_variable(PCWSTR name, const GUID *guid, const void *value, ULONG length, ULONG attributes)
{
    lock_store();
    NTSTATUS status = HalSetEnvironmentVariableEx(name, guid, value, length, attributes);
    unlock_store();
    return status;
}

NTSTATUS NTAPI ExSetFirmwareEnvironmentVariable(PUNICODE_STRING name, PGUID guid, PVOID value, ULONG length,
                                                ULONG attributes)
{
    if (ExpFirmwareType != FIRMWARE_TYPE_UEFI)
        return STATUS_NOT_IMPLEMENTED;
    PWCHAR copy = name_copy(name);
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = set_variable(copy, guid, value, value ? length : 0, attributes);
    ExFreePool(copy);
    return status;
}

/* ------------------------------------------------------------------ caller memory */

/* touches each page of a buffer the way the lock on its pages does, so what cannot be reached is found first. */
static NTSTATUS lock_user_buffer(PVOID address, SIZE_T length, BOOLEAN write)
{
    if (!length || KeGetPreviousMode() != UserMode)
        return STATUS_SUCCESS;
    if (!KiIsUserRange(address, length))
        return STATUS_ACCESS_VIOLATION;
    ULONG_PTR end = (ULONG_PTR)address + length;
    KJUMP_BUFFER jb;
    if (!KI_TRY_USER(jb))
        return KiFaultResult();
    for (ULONG_PTR p = (ULONG_PTR)address; p < end; p = (p & ~(ULONG_PTR)0xFFF) + 0x1000) {
        volatile UCHAR *byte = (volatile UCHAR *)p;
        UCHAR value = *byte;
        if (write)
            __atomic_compare_exchange_n(byte, &value, value, FALSE, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    }
    KI_END_TRY_USER(jb);
    return STATUS_SUCCESS;
}

/* the 16 bytes of a string header, read after the checks windows makes on the pointer and the buffer. */
static NTSTATUS read_name_header(PCUNICODE_STRING user, UNICODE_STRING *header, NTSTATUS empty_status)
{
    if ((ULONG_PTR)user & 3)
        return STATUS_DATATYPE_MISALIGNMENT;
    NTSTATUS status = KiCopyFromUser(header, user, sizeof(*header));
    if (!NT_SUCCESS(status))
        return status;
    if (!header->Length)
        return empty_status;
    if ((ULONG_PTR)header->Buffer & 1)
        return STATUS_DATATYPE_MISALIGNMENT;
    if (header->Length && !KiIsUserRange(header->Buffer, header->Length))
        return STATUS_ACCESS_VIOLATION;
    return STATUS_SUCCESS;
}

static NTSTATUS read_guid(PGUID user, GUID *guid)
{
    if ((ULONG_PTR)user & 3)
        return STATUS_DATATYPE_MISALIGNMENT;
    return KiCopyFromUser(guid, user, sizeof(*guid));
}

static NTSTATUS capture_name(const UNICODE_STRING *header, PWCHAR *copy)
{
    *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)header->Length + sizeof(WCHAR), KI_TAG('E', 'n', 'v', 'r'));
    if (!*copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = KiCopyFromUser(*copy, header->Buffer, header->Length);
    if (!NT_SUCCESS(status)) {
        ExFreePool(*copy);
        *copy = nullptr;
        return status;
    }
    (*copy)[header->Length / sizeof(WCHAR)] = 0;
    return STATUS_SUCCESS;
}

/*
 * an app container process holds the privilege only through the firmware capabilities and a signed process or
 * a machine in test signing mode, which this system has neither of, so it never passes where the token fails.
 */
static BOOLEAN has_privilege(void)
{
    return SepSinglePrivilegeCheck(SE_SYSTEM_ENVIRONMENT_PRIVILEGE, UserMode);
}

/* ------------------------------------------------------------------ system calls */

static NTSTATUS require_uefi(void)
{
  return ExpFirmwareType == FIRMWARE_TYPE_UEFI ? STATUS_SUCCESS
                                               : STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI NtQuerySystemEnvironmentValueEx(PUNICODE_STRING name, PGUID guid, PVOID buffer, PULONG size,
                                               PULONG attributes)
{
    if (KeGetPreviousMode() == KernelMode)
        return ExGetFirmwareEnvironmentVariable(name, guid, buffer, size, attributes);
    if (!has_privilege())
        return STATUS_PRIVILEGE_NOT_HELD;
    NTSTATUS uefi_status = require_uefi();
    if (!NT_SUCCESS(uefi_status))
        return uefi_status;
    UNICODE_STRING header;
    NTSTATUS status = read_name_header(name, &header, STATUS_ACCESS_VIOLATION);
    if (!NT_SUCCESS(status))
        return status;
    if ((ULONG_PTR)guid & 3)
        return STATUS_DATATYPE_MISALIGNMENT;
    GUID vendor;
    ULONG capacity;
    if (!NT_SUCCESS(status = lock_user_buffer(guid, 1, FALSE)) || !NT_SUCCESS(status = lock_user_buffer(size, 4, TRUE)) ||
        !NT_SUCCESS(status = KiCopyFromUser(&capacity, size, sizeof(capacity))))
        return status;
    if (!buffer)
        capacity = 0;
    /* probing the buffer for writing touches each page of it. */
    if (!NT_SUCCESS(status = lock_user_buffer(buffer, capacity, TRUE)))
        return status;
    if (attributes && !NT_SUCCESS(status = lock_user_buffer(attributes, 4, TRUE)))
        return status;
    status = read_guid(guid, &vendor);
    if (!NT_SUCCESS(status))
        return status;
    PWCHAR copy;
    status = capture_name(&header, &copy);
    if (!NT_SUCCESS(status))
        return status;
    ULONG value = 0;
    ULONG length = capacity;
    lock_store();
    status = hal_get_environment_variable_ex(copy, &vendor, capacity ? buffer : nullptr, &length, &value, TRUE);
    unlock_store();
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_TOO_SMALL)
        KiCopyToUser(size, &length, sizeof(length));
    if (attributes && NT_SUCCESS(status))
        KiCopyToUser(attributes, &value, sizeof(value));
    ExFreePool(copy);
    return status;
}

NTSTATUS NTAPI NtSetSystemEnvironmentValueEx(PUNICODE_STRING name, PGUID guid, PVOID value, ULONG length,
                                             ULONG attributes)
{
    NTSTATUS uefi_status = require_uefi();
    if (!NT_SUCCESS(uefi_status))
        return uefi_status;
    if (KeGetPreviousMode() == KernelMode)
        return ExSetFirmwareEnvironmentVariable(name, guid, value, length, attributes);
    UNICODE_STRING header;
    NTSTATUS status = read_name_header(name, &header, STATUS_ACCESS_VIOLATION);
    if (!NT_SUCCESS(status))
        return status;
    if ((ULONG_PTR)guid & 3)
        return STATUS_DATATYPE_MISALIGNMENT;
    status = lock_user_buffer(guid, 1, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    if (!value)
        length = 0;
    if (length && !KiIsUserRange(value, length))
        return STATUS_ACCESS_VIOLATION;
    if (!has_privilege())
        return STATUS_PRIVILEGE_NOT_HELD;
    GUID vendor;
    status = read_guid(guid, &vendor);
    if (!NT_SUCCESS(status))
        return status;
    PWCHAR copy;
    status = capture_name(&header, &copy);
    if (!NT_SUCCESS(status))
        return status;
    if (!memcmp(&vendor, &g_secure_boot_vendor, sizeof(GUID)) && !_wcsnicmp(copy, L"Kernel_", 7)) {
        ExFreePool(copy);
        return STATUS_ACCESS_DENIED;
    }
    /* a value that is too long to keep is still read, since the write deletes the variable before it fails. */
    PUCHAR data = nullptr;
    status = STATUS_SUCCESS;
    if (length && length <= EFI_MAX_VARIABLE_BYTES) {
        data = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, KI_TAG('E', 'n', 'v', 'r'));
        status = data ? KiCopyFromUser(data, value, length) : STATUS_INSUFFICIENT_RESOURCES;
    } else if (length) {
        status = lock_user_buffer(value, length, FALSE);
    }
    if (NT_SUCCESS(status))
        status = set_variable(copy, &vendor, data, length, attributes);
    if (data)
        ExFreePool(data);
    ExFreePool(copy);
    return status;
}

NTSTATUS NTAPI NtEnumerateSystemEnvironmentValuesEx(ULONG information_class, PVOID buffer, PULONG length)
{
    NTSTATUS uefi_status = require_uefi();
    if (!NT_SUCCESS(uefi_status))
        return uefi_status;
    ULONG capacity;
    NTSTATUS status;
    if (KeGetPreviousMode() == UserMode) {
        if (!NT_SUCCESS(status = lock_user_buffer(length, 4, TRUE)) ||
            !NT_SUCCESS(status = KiCopyFromUser(&capacity, length, sizeof(capacity))))
            return status;
        if (!buffer)
            capacity = 0;
        if (capacity) {
            if ((ULONG_PTR)buffer & 3)
                return STATUS_DATATYPE_MISALIGNMENT;
            if (!NT_SUCCESS(status = lock_user_buffer(buffer, capacity, TRUE)))
                return status;
        }
        if (!has_privilege())
            return STATUS_PRIVILEGE_NOT_HELD;
    } else {
        capacity = *length;
        if (!buffer)
            capacity = 0;
    }
    BOOLEAN user_mode = KeGetPreviousMode() == UserMode;
    lock_store();
    status = hal_enumerate_environment_variables_ex(information_class, capacity ? buffer : nullptr, &capacity, user_mode);
    unlock_store();
    if (user_mode)
        KiCopyToUser(length, &capacity, sizeof(capacity));
    else
        *length = capacity;
    return status;
}

NTSTATUS NTAPI HalGetEnvironmentVariableEx(PCWSTR name, PGUID guid, PVOID data, PULONG size, PULONG attributes)
{
    if (ExpFirmwareType != FIRMWARE_TYPE_UEFI)
        return STATUS_NOT_IMPLEMENTED;
    if (!name || !guid || !size)
        return STATUS_INVALID_PARAMETER;
    ULONG value = 0;
    lock_store();
    NTSTATUS status = hal_get_environment_variable_ex(name, guid, data, size, &value, FALSE);
    unlock_store();
    if (attributes)
        *attributes = value;
    return status;
}

NTSTATUS NTAPI HalEnumerateEnvironmentVariablesEx(ULONG information_class, PVOID buffer, PULONG length)
{
    if (ExpFirmwareType != FIRMWARE_TYPE_UEFI)
        return STATUS_NOT_IMPLEMENTED;
    if (!length)
        return STATUS_INVALID_PARAMETER;
    ULONG capacity = buffer ? *length : 0;
    lock_store();
    NTSTATUS status = hal_enumerate_environment_variables_ex(information_class, capacity ? (PUCHAR)buffer : nullptr,
                                                            &capacity, FALSE);
    unlock_store();
    *length = capacity;
    return status;
}

/*
 * the names the machine had before uefi, kept in the nvram of a bios. a uefi machine has none of them, so the
 * calls end in their own failures once the caller's memory and privilege have been looked at.
 */
NTSTATUS NTAPI NtQuerySystemEnvironmentValue(PUNICODE_STRING name, PWSTR value, USHORT length, PUSHORT returned)
{
    if (KeGetPreviousMode() == UserMode) {
        UNICODE_STRING header;
        NTSTATUS status = read_name_header(name, &header, STATUS_ACCESS_VIOLATION);
        if (!NT_SUCCESS(status))
            return status;
        if (length && ((ULONG_PTR)value & 1))
            return STATUS_DATATYPE_MISALIGNMENT;
        if (length && !NT_SUCCESS(status = lock_user_buffer(value, length, TRUE)))
            return status;
        if (returned && !NT_SUCCESS(status = lock_user_buffer(returned, 2, TRUE)))
            return status;
        if (!has_privilege())
            return STATUS_PRIVILEGE_NOT_HELD;
        PWCHAR copy;
        status = capture_name(&header, &copy);
        if (!NT_SUCCESS(status))
            return status;
        ExFreePool(copy);
    }
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS NTAPI NtSetSystemEnvironmentValue(PUNICODE_STRING name, PUNICODE_STRING value)
{
    if (KeGetPreviousMode() == UserMode) {
        UNICODE_STRING name_header, value_header;
        NTSTATUS status = read_name_header(name, &name_header, STATUS_INSUFFICIENT_RESOURCES);
        if (!NT_SUCCESS(status))
            return status;
        status = read_name_header(value, &value_header, STATUS_INSUFFICIENT_RESOURCES);
        if (!NT_SUCCESS(status))
            return status;
        if (!has_privilege())
            return STATUS_PRIVILEGE_NOT_HELD;
        PWCHAR name_copy_buffer, value_copy_buffer;
        status = capture_name(&name_header, &name_copy_buffer);
        if (!NT_SUCCESS(status))
            return status;
        status = capture_name(&value_header, &value_copy_buffer);
        ExFreePool(name_copy_buffer);
        if (!NT_SUCCESS(status))
            return status;
        ExFreePool(value_copy_buffer);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
}

#define BOOT_TAG KI_TAG('E', 'f', 'i', 'B')
#define BOOT_ENTRY_VERSION 1u
#define BOOT_ENTRY_HEADER_SIZE 28u
#define BOOT_ENTRY_ATTR_ACTIVE 0x00000001u
#define BOOT_ENTRY_ATTR_WINDOWS 0x00000004u

#define EFI_DRIVER_ENTRY_VERSION 1u
#define EFI_DRIVER_ENTRY_HEADER_SIZE 20u

#define BOOT_OPTIONS_VERSION 1u
#define BOOT_OPTIONS_HEADER_SIZE 20u
#define BOOT_OPTIONS_FIELD_TIMEOUT 0x00000001u
#define BOOT_OPTIONS_FIELD_NEXT_BOOT_ENTRY_ID 0x00000002u
#define BOOT_OPTIONS_FIELD_HEADLESS_REDIRECTION 0x00000004u

#define FILE_PATH_VERSION 1u
#define FILE_PATH_HEADER_SIZE 12u
#define FILE_PATH_TYPE_ARC 1u
#define FILE_PATH_TYPE_ARC_SIGNATURE 2u
#define FILE_PATH_TYPE_NT 3u
#define FILE_PATH_TYPE_EFI 4u

#define BOOT_MAX_ENTRY_BYTES 0x10000u
#define BOOT_MAX_ORDER_COUNT 1024u
#define BOOT_MAX_HEADLESS_CHARS 256u
#define BOOT_MAX_PATH_CHARS 512u

#define FILTER_BOOT_OPEN_SYSTEM_STORE 0u
#define FILTER_BOOT_SET_ELEMENT 1u
#define FILTER_BOOT_DELETE_ELEMENT 2u
#define STATUS_SECUREBOOT_POLICY_VIOLATION_ ((NTSTATUS)0xC0430005L)

typedef struct {
  ULONG Version;
  ULONG Length;
  ULONG Id;
  ULONG Attributes;
  ULONG FriendlyNameOffset;
  ULONG BootFilePathOffset;
  ULONG OsOptionsLength;
} BOOT_ENTRY_HEADER;

typedef struct {
  ULONG Version;
  ULONG Length;
  ULONG Id;
  ULONG FriendlyNameOffset;
  ULONG DriverFilePathOffset;
} DRIVER_ENTRY_HEADER;

typedef struct {
  ULONG Version;
  ULONG Length;
  ULONG Timeout;
  ULONG CurrentBootEntryId;
  ULONG NextBootEntryId;
} BOOT_OPTIONS_HEADER;

typedef struct {
  ULONG Version;
  ULONG Length;
  ULONG Type;
} FILE_PATH_HEADER;

typedef struct BOOT_RECORD {
  LIST_ENTRY Link;
  ULONG Id;
  ULONG Length;
  PUCHAR Data;
} BOOT_RECORD;

typedef struct FILTERED_OPTION {
  LIST_ENTRY Link;
  ULONG ObjectType;
  ULONG ElementType;
  ULONG DataSize;
  PUCHAR Data;
} FILTERED_OPTION;

static LIST_ENTRY g_boot_entries;
static LIST_ENTRY g_driver_entries;
static LIST_ENTRY g_filtered_options;
static PULONG g_boot_order;
static ULONG g_boot_order_count;
static PULONG g_driver_order;
static ULONG g_driver_order_count;
static ULONG g_boot_timeout = 30u;
static ULONG g_boot_current_id = 1u;
static ULONG g_boot_next_id;
static WCHAR g_boot_headless[BOOT_MAX_HEADLESS_CHARS + 1];
static BOOLEAN g_boot_store_ready;

static ULONG align8(ULONG value)
{
  return (value + 7u) & ~7u;
}

static NTSTATUS boot_copy_in(void *dst, const void *src, SIZE_T len)
{
  if (!len)
    return STATUS_SUCCESS;
  if (KeGetPreviousMode() == UserMode)
    return KiCopyFromUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS boot_copy_out(void *dst, const void *src, SIZE_T len)
{
  if (!len)
    return STATUS_SUCCESS;
  if (KeGetPreviousMode() == UserMode)
    return KiCopyToUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static BOOLEAN boot_check_privilege(void)
{
  if (KeGetPreviousMode() == KernelMode)
    return TRUE;
  return has_privilege();
}

static BOOT_RECORD *record_find(PLIST_ENTRY head, ULONG id)
{
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    BOOT_RECORD *r = CONTAINING_RECORD(e, BOOT_RECORD, Link);
    if (r->Id == id)
      return r;
  }
  return nullptr;
}

static ULONG record_next_id(PLIST_ENTRY head)
{
  for (ULONG id = 1; id <= 0xFFFFu; id++) {
    if (!record_find(head, id))
      return id;
  }
  return 0;
}

static void order_remove_id(PULONG *order, PULONG count, ULONG id)
{
  ULONG out = 0;
  for (ULONG i = 0; i < *count; i++) {
    if ((*order)[i] != id)
      (*order)[out++] = (*order)[i];
  }
  *count = out;
}

static void boot_store_seed_default(void)
{
  static const WCHAR desc[] = L"Windows Boot Manager";
  static const WCHAR loader[] = L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
  static const WCHAR bcd_opt[] =
    L"BCDOBJECT={9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  UCHAR esp_guid[16] = {};
  MimeGptPartGuid(&HalBootInfo->drive, 2, esp_guid);

  ULONG os_len = 0x88u;
  ULONG name_off = align4(BOOT_ENTRY_HEADER_SIZE + os_len);
  ULONG fp_off = align4(name_off + (ULONG)sizeof(desc));
  ULONG hd_len = 42u;
  ULONG fpn_len = 4u + (ULONG)sizeof(loader);
  ULONG end_len = 4u;
  ULONG dp_len = hd_len + fpn_len + end_len;
  ULONG fp_len = FILE_PATH_HEADER_SIZE + dp_len;
  ULONG total = align4(fp_off + fp_len);

  BOOT_RECORD *rec =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rec) + total, BOOT_TAG);
  if (!rec)
    return;

  rec->Id = 1u;
  rec->Length = total;
  rec->Data = (PUCHAR)(rec + 1);
  PUCHAR buf = rec->Data;

  BOOT_ENTRY_HEADER hdr = {};
  hdr.Version = BOOT_ENTRY_VERSION;
  hdr.Length = total;
  hdr.Id = 1u;
  hdr.Attributes = BOOT_ENTRY_ATTR_ACTIVE | BOOT_ENTRY_ATTR_WINDOWS;
  hdr.FriendlyNameOffset = name_off;
  hdr.BootFilePathOffset = fp_off;
  hdr.OsOptionsLength = os_len;
  memcpy(buf, &hdr, sizeof(hdr));

  PUCHAR opt = buf + BOOT_ENTRY_HEADER_SIZE;
  memcpy(opt, "WINDOWS", 8);
  ULONG v1 = 1u;
  ULONG vlen = os_len;
  ULONG voff = 0x78u;
  memcpy(opt + 8, &v1, 4);
  memcpy(opt + 12, &vlen, 4);
  memcpy(opt + 20, &voff, 4);
  memcpy(opt + 24, bcd_opt, sizeof(bcd_opt));
  ULONG tail[3] = {1u, 0x10u, 4u};
  memcpy(opt + 0x7Cu, tail, sizeof(tail));

  memcpy(buf + name_off, desc, sizeof(desc));

  FILE_PATH_HEADER fph = {FILE_PATH_VERSION, fp_len, FILE_PATH_TYPE_EFI};
  memcpy(buf + fp_off, &fph, sizeof(fph));
  ULONG at = fp_off + FILE_PATH_HEADER_SIZE;

  buf[at + 0] = 0x04;
  buf[at + 1] = 0x01;
  buf[at + 2] = (UCHAR)hd_len;
  buf[at + 3] = 0;
  ULONG part_num = 2u;
  ULONG64 part_start = 0, part_size = 0;
  query_gpt_partition(part_num, &part_start, &part_size, esp_guid);
  memcpy(buf + at + 4, &part_num, 4);
  memcpy(buf + at + 8, &part_start, 8);
  memcpy(buf + at + 16, &part_size, 8);
  memcpy(buf + at + 24, esp_guid, 16);
  buf[at + 40] = 0x02;
  buf[at + 41] = 0x02;
  at += hd_len;

  buf[at + 0] = 0x04;
  buf[at + 1] = 0x04;
  buf[at + 2] = (UCHAR)(fpn_len & 0xFFu);
  buf[at + 3] = (UCHAR)(fpn_len >> 8);
  memcpy(buf + at + 4, loader, sizeof(loader));
  at += fpn_len;

  buf[at + 0] = 0x7F;
  buf[at + 1] = 0xFF;
  buf[at + 2] = 0x04;
  buf[at + 3] = 0x00;

  InsertTailList(&g_boot_entries, &rec->Link);

  g_boot_order = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ULONG), BOOT_TAG);
  if (g_boot_order) {
    g_boot_order[0] = 1u;
    g_boot_order_count = 1u;
  }
}

static void boot_store_init(void)
{
  if (g_boot_store_ready)
    return;
  InitializeListHead(&g_boot_entries);
  InitializeListHead(&g_driver_entries);
  InitializeListHead(&g_filtered_options);
  g_boot_timeout = 30u;
  g_boot_current_id = 1u;
  g_boot_next_id = 0u;
  g_boot_headless[0] = 0;
  g_boot_store_ready = TRUE;
  boot_store_seed_default();
}

static NTSTATUS enumerate_records(PLIST_ENTRY head, PVOID buffer,
                                  PULONG buffer_length)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!buffer_length)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode && ((ULONG_PTR)buffer_length & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  ULONG capacity = 0;
  NTSTATUS status = boot_copy_in(&capacity, buffer_length, sizeof(capacity));
  if (!NT_SUCCESS(status))
    return status;
  if (!buffer)
    capacity = 0;
  if (capacity && KeGetPreviousMode() == UserMode && ((ULONG_PTR)buffer & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  lock_store();
  boot_store_init();

  ULONG total = 0;
  ULONG count = 0;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    BOOT_RECORD *r = CONTAINING_RECORD(e, BOOT_RECORD, Link);
    if (count)
      total = align8(total);
    total += sizeof(ULONG) + r->Length;
    count++;
  }

  PUCHAR flat = nullptr;
  if (total && capacity >= total) {
    flat = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, BOOT_TAG);
    if (!flat) {
      status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else {
      ULONG offset = 0;
      ULONG idx = 0;
      for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink, idx++) {
        BOOT_RECORD *r = CONTAINING_RECORD(e, BOOT_RECORD, Link);
        ULONG next_off = 0;
        if (e->Flink != head) {
          ULONG after = align8(offset + sizeof(ULONG) + r->Length);
          next_off = after - offset;
        }
        memcpy(flat + offset, &next_off, sizeof(ULONG));
        memcpy(flat + offset + sizeof(ULONG), r->Data, r->Length);
        offset += next_off;
      }
    }
  }
  unlock_store();

  if (!NT_SUCCESS(status))
    return status;

  status = boot_copy_out(buffer_length, &total, sizeof(total));
  if (!NT_SUCCESS(status)) {
    if (flat)
      ExFreePool(flat);
    return status;
  }
  if (!total)
    return STATUS_SUCCESS;
  if (capacity < total)
    return STATUS_BUFFER_TOO_SMALL;

  status = boot_copy_out(buffer, flat, total);
  ExFreePool(flat);
  return status;
}

static NTSTATUS query_order(PULONG *store_order, PULONG store_count, PULONG ids,
                            PULONG count)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!count)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode && ((ULONG_PTR)count & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  ULONG capacity = 0;
  NTSTATUS status = boot_copy_in(&capacity, count, sizeof(capacity));
  if (!NT_SUCCESS(status))
    return status;
  if (!ids)
    capacity = 0;
  if (capacity && KeGetPreviousMode() == UserMode && ((ULONG_PTR)ids & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  PULONG copy = nullptr;
  ULONG actual = 0;

  lock_store();
  boot_store_init();
  actual = *store_count;
  if (actual && capacity >= actual) {
    copy = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                           (SIZE_T)actual * sizeof(ULONG), BOOT_TAG);
    if (!copy)
      status = STATUS_INSUFFICIENT_RESOURCES;
    else
      memcpy(copy, *store_order, (SIZE_T)actual * sizeof(ULONG));
  }
  unlock_store();

  if (!NT_SUCCESS(status))
    return status;

  status = boot_copy_out(count, &actual, sizeof(actual));
  if (!NT_SUCCESS(status)) {
    if (copy)
      ExFreePool(copy);
    return status;
  }
  if (!actual)
    return STATUS_SUCCESS;
  if (capacity < actual)
    return STATUS_BUFFER_TOO_SMALL;

  status = boot_copy_out(ids, copy, (SIZE_T)actual * sizeof(ULONG));
  ExFreePool(copy);
  return status;
}

static NTSTATUS set_order(PULONG *store_order, PULONG store_count, PULONG ids,
                          ULONG count)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (count > BOOT_MAX_ORDER_COUNT || (count && !ids))
    return STATUS_INVALID_PARAMETER;
  if (count && KeGetPreviousMode() == UserMode && ((ULONG_PTR)ids & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  PULONG fresh = nullptr;
  if (count) {
    fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                            (SIZE_T)count * sizeof(ULONG), BOOT_TAG);
    if (!fresh)
      return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = boot_copy_in(fresh, ids, (SIZE_T)count * sizeof(ULONG));
    if (!NT_SUCCESS(status)) {
      ExFreePool(fresh);
      return status;
    }
  }

  lock_store();
  boot_store_init();
  PULONG old = *store_order;
  *store_order = fresh;
  *store_count = count;
  unlock_store();

  if (old)
    ExFreePool(old);
  return STATUS_SUCCESS;
}

static NTSTATUS validate_boot_entry(const BOOT_ENTRY_HEADER *hdr)
{
  if (hdr->Version != BOOT_ENTRY_VERSION)
    return STATUS_INVALID_PARAMETER;
  if (hdr->Length < BOOT_ENTRY_HEADER_SIZE ||
      hdr->Length > BOOT_MAX_ENTRY_BYTES)
    return STATUS_INVALID_PARAMETER;
  if (hdr->OsOptionsLength > hdr->Length - BOOT_ENTRY_HEADER_SIZE)
    return STATUS_INVALID_PARAMETER;
  if (hdr->FriendlyNameOffset && hdr->FriendlyNameOffset >= hdr->Length)
    return STATUS_INVALID_PARAMETER;
  if (hdr->BootFilePathOffset &&
      hdr->BootFilePathOffset + FILE_PATH_HEADER_SIZE > hdr->Length)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

static NTSTATUS validate_driver_entry(const DRIVER_ENTRY_HEADER *hdr)
{
  if (hdr->Version != EFI_DRIVER_ENTRY_VERSION)
    return STATUS_INVALID_PARAMETER;
  if (hdr->Length < EFI_DRIVER_ENTRY_HEADER_SIZE ||
      hdr->Length > BOOT_MAX_ENTRY_BYTES)
    return STATUS_INVALID_PARAMETER;
  if (hdr->FriendlyNameOffset && hdr->FriendlyNameOffset >= hdr->Length)
    return STATUS_INVALID_PARAMETER;
  if (hdr->DriverFilePathOffset &&
      hdr->DriverFilePathOffset + FILE_PATH_HEADER_SIZE > hdr->Length)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtAddBootEntry(PVOID boot_entry, PULONG id)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!boot_entry)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode) {
    if (((ULONG_PTR)boot_entry & 3) || (id && ((ULONG_PTR)id & 3)))
      return STATUS_DATATYPE_MISALIGNMENT;
  }

  BOOT_ENTRY_HEADER hdr;
  NTSTATUS status = boot_copy_in(&hdr, boot_entry, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  status = validate_boot_entry(&hdr);
  if (!NT_SUCCESS(status))
    return status;

  BOOT_RECORD *rec =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rec) + hdr.Length, BOOT_TAG);
  if (!rec)
    return STATUS_INSUFFICIENT_RESOURCES;
  rec->Length = hdr.Length;
  rec->Data = (PUCHAR)(rec + 1);
  status = boot_copy_in(rec->Data, boot_entry, hdr.Length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(rec);
    return status;
  }

  lock_store();
  boot_store_init();
  ULONG assigned = record_next_id(&g_boot_entries);
  if (!assigned) {
    status = STATUS_INSUFFICIENT_RESOURCES;
  }
  else {
    rec->Id = assigned;
    memcpy(rec->Data + 8, &assigned, sizeof(assigned));
    InsertTailList(&g_boot_entries, &rec->Link);
  }
  unlock_store();

  if (!NT_SUCCESS(status)) {
    ExFreePool(rec);
    return status;
  }
  if (id)
    status = boot_copy_out(id, &assigned, sizeof(assigned));
  return status;
}

NTSTATUS NTAPI NtDeleteBootEntry(ULONG id)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;

  lock_store();
  boot_store_init();
  BOOT_RECORD *rec = record_find(&g_boot_entries, id);
  if (!rec) {
    unlock_store();
    return STATUS_VARIABLE_NOT_FOUND;
  }
  RemoveEntryList(&rec->Link);
  order_remove_id(&g_boot_order, &g_boot_order_count, id);
  unlock_store();

  ExFreePool(rec);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtModifyBootEntry(PVOID boot_entry)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!boot_entry)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode && ((ULONG_PTR)boot_entry & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  BOOT_ENTRY_HEADER hdr;
  NTSTATUS status = boot_copy_in(&hdr, boot_entry, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  status = validate_boot_entry(&hdr);
  if (!NT_SUCCESS(status))
    return status;

  BOOT_RECORD *rec =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rec) + hdr.Length, BOOT_TAG);
  if (!rec)
    return STATUS_INSUFFICIENT_RESOURCES;
  rec->Id = hdr.Id;
  rec->Length = hdr.Length;
  rec->Data = (PUCHAR)(rec + 1);
  status = boot_copy_in(rec->Data, boot_entry, hdr.Length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(rec);
    return status;
  }

  lock_store();
  boot_store_init();
  BOOT_RECORD *old = record_find(&g_boot_entries, hdr.Id);
  if (!old) {
    unlock_store();
    ExFreePool(rec);
    return STATUS_VARIABLE_NOT_FOUND;
  }
  PLIST_ENTRY before = old->Link.Blink;
  RemoveEntryList(&old->Link);
  InsertHeadList(before, &rec->Link);
  unlock_store();

  ExFreePool(old);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtEnumerateBootEntries(PVOID buffer, PULONG buffer_length)
{
  return enumerate_records(&g_boot_entries, buffer, buffer_length);
}

NTSTATUS NTAPI NtQueryBootEntryOrder(PULONG ids, PULONG count)
{
  return query_order(&g_boot_order, &g_boot_order_count, ids, count);
}

NTSTATUS NTAPI NtSetBootEntryOrder(PULONG ids, ULONG count)
{
  return set_order(&g_boot_order, &g_boot_order_count, ids, count);
}

NTSTATUS NTAPI NtQueryBootOptions(PVOID boot_options,
                                  PULONG boot_options_length)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!boot_options_length)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode && ((ULONG_PTR)boot_options_length & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  ULONG capacity = 0;
  NTSTATUS status =
    boot_copy_in(&capacity, boot_options_length, sizeof(capacity));
  if (!NT_SUCCESS(status))
    return status;
  if (!boot_options)
    capacity = 0;
  if (capacity && KeGetPreviousMode() == UserMode &&
      ((ULONG_PTR)boot_options & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  lock_store();
  boot_store_init();
  ULONG chars = wide_length(g_boot_headless);
  ULONG str_bytes = (chars + 1u) * sizeof(WCHAR);
  ULONG needed = align4(BOOT_OPTIONS_HEADER_SIZE + str_bytes);
  PUCHAR buf = nullptr;
  if (capacity >= needed) {
    buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, BOOT_TAG);
    if (!buf) {
      status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else {
      BOOT_OPTIONS_HEADER hdr = {
        BOOT_OPTIONS_VERSION, needed, g_boot_timeout, g_boot_current_id,
        g_boot_next_id
      };
      memcpy(buf, &hdr, sizeof(hdr));
      memcpy(buf + BOOT_OPTIONS_HEADER_SIZE, g_boot_headless, str_bytes);
    }
  }
  unlock_store();

  if (!NT_SUCCESS(status))
    return status;

  status = boot_copy_out(boot_options_length, &needed, sizeof(needed));
  if (!NT_SUCCESS(status)) {
    if (buf)
      ExFreePool(buf);
    return status;
  }
  if (capacity < needed)
    return STATUS_BUFFER_TOO_SMALL;

  status = boot_copy_out(boot_options, buf, needed);
  ExFreePool(buf);
  return status;
}

NTSTATUS NTAPI NtSetBootOptions(PVOID boot_options, ULONG fields_to_change)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!boot_options)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode && ((ULONG_PTR)boot_options & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  BOOT_OPTIONS_HEADER hdr;
  NTSTATUS status = boot_copy_in(&hdr, boot_options, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  if (hdr.Version != BOOT_OPTIONS_VERSION ||
      hdr.Length < BOOT_OPTIONS_HEADER_SIZE ||
      hdr.Length > BOOT_MAX_ENTRY_BYTES)
    return STATUS_INVALID_PARAMETER;

  WCHAR headless[BOOT_MAX_HEADLESS_CHARS + 1] = {};
  if (fields_to_change & BOOT_OPTIONS_FIELD_HEADLESS_REDIRECTION) {
    ULONG avail = hdr.Length - BOOT_OPTIONS_HEADER_SIZE;
    ULONG max_bytes = BOOT_MAX_HEADLESS_CHARS * sizeof(WCHAR);
    ULONG read_bytes = avail < max_bytes ? avail : max_bytes;
    read_bytes &= ~1u;
    if (read_bytes) {
      status = boot_copy_in(
        headless, (const UCHAR *)boot_options + BOOT_OPTIONS_HEADER_SIZE,
        read_bytes);
      if (!NT_SUCCESS(status))
        return status;
    }
    headless[read_bytes / sizeof(WCHAR)] = 0;
  }

  lock_store();
  boot_store_init();
  if (fields_to_change & BOOT_OPTIONS_FIELD_TIMEOUT)
    g_boot_timeout = hdr.Timeout;
  if (fields_to_change & BOOT_OPTIONS_FIELD_NEXT_BOOT_ENTRY_ID)
    g_boot_next_id = hdr.NextBootEntryId;
  if (fields_to_change & BOOT_OPTIONS_FIELD_HEADLESS_REDIRECTION) {
    ULONG len = wide_length(headless);
    memcpy(g_boot_headless, headless, (len + 1u) * sizeof(WCHAR));
  }
  unlock_store();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtAddDriverEntry(PVOID driver_entry, PULONG id)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!driver_entry)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode) {
    if (((ULONG_PTR)driver_entry & 3) || (id && ((ULONG_PTR)id & 3)))
      return STATUS_DATATYPE_MISALIGNMENT;
  }

  DRIVER_ENTRY_HEADER hdr;
  NTSTATUS status = boot_copy_in(&hdr, driver_entry, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  status = validate_driver_entry(&hdr);
  if (!NT_SUCCESS(status))
    return status;

  BOOT_RECORD *rec =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rec) + hdr.Length, BOOT_TAG);
  if (!rec)
    return STATUS_INSUFFICIENT_RESOURCES;
  rec->Length = hdr.Length;
  rec->Data = (PUCHAR)(rec + 1);
  status = boot_copy_in(rec->Data, driver_entry, hdr.Length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(rec);
    return status;
  }

  lock_store();
  boot_store_init();
  ULONG assigned = record_next_id(&g_driver_entries);
  if (!assigned) {
    status = STATUS_INSUFFICIENT_RESOURCES;
  }
  else {
    rec->Id = assigned;
    memcpy(rec->Data + 8, &assigned, sizeof(assigned));
    InsertTailList(&g_driver_entries, &rec->Link);
  }
  unlock_store();

  if (!NT_SUCCESS(status)) {
    ExFreePool(rec);
    return status;
  }
  if (id)
    status = boot_copy_out(id, &assigned, sizeof(assigned));
  return status;
}

NTSTATUS NTAPI NtDeleteDriverEntry(ULONG id)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;

  lock_store();
  boot_store_init();
  BOOT_RECORD *rec = record_find(&g_driver_entries, id);
  if (!rec) {
    unlock_store();
    return STATUS_VARIABLE_NOT_FOUND;
  }
  RemoveEntryList(&rec->Link);
  order_remove_id(&g_driver_order, &g_driver_order_count, id);
  unlock_store();

  ExFreePool(rec);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtModifyDriverEntry(PVOID driver_entry)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!driver_entry)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode && ((ULONG_PTR)driver_entry & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  DRIVER_ENTRY_HEADER hdr;
  NTSTATUS status = boot_copy_in(&hdr, driver_entry, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  status = validate_driver_entry(&hdr);
  if (!NT_SUCCESS(status))
    return status;

  BOOT_RECORD *rec =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*rec) + hdr.Length, BOOT_TAG);
  if (!rec)
    return STATUS_INSUFFICIENT_RESOURCES;
  rec->Id = hdr.Id;
  rec->Length = hdr.Length;
  rec->Data = (PUCHAR)(rec + 1);
  status = boot_copy_in(rec->Data, driver_entry, hdr.Length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(rec);
    return status;
  }

  lock_store();
  boot_store_init();
  BOOT_RECORD *old = record_find(&g_driver_entries, hdr.Id);
  if (!old) {
    unlock_store();
    ExFreePool(rec);
    return STATUS_VARIABLE_NOT_FOUND;
  }
  PLIST_ENTRY before = old->Link.Blink;
  RemoveEntryList(&old->Link);
  InsertHeadList(before, &rec->Link);
  unlock_store();

  ExFreePool(old);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtEnumerateDriverEntries(PVOID buffer, PULONG buffer_length)
{
  return enumerate_records(&g_driver_entries, buffer, buffer_length);
}

NTSTATUS NTAPI NtQueryDriverEntryOrder(PULONG ids, PULONG count)
{
  return query_order(&g_driver_order, &g_driver_order_count, ids, count);
}

NTSTATUS NTAPI NtSetDriverEntryOrder(PULONG ids, ULONG count)
{
  return set_order(&g_driver_order, &g_driver_order_count, ids, count);
}

static ULONG parse_uint_w(PCWSTR s, ULONG max_chars)
{
  ULONG val = 0;
  for (ULONG i = 0; i < max_chars && s[i] >= '0' && s[i] <= '9'; i++)
    val = val * 10u + (ULONG)(s[i] - '0');
  return val;
}

static ULONG parse_uint_a(const CHAR *s, ULONG max_chars)
{
  ULONG val = 0;
  for (ULONG i = 0; i < max_chars && s[i] >= '0' && s[i] <= '9'; i++)
    val = val * 10u + (ULONG)(s[i] - '0');
  return val;
}

static ULONG format_uint_a(CHAR *dst, ULONG val)
{
  CHAR tmp[16];
  ULONG n = 0;
  if (!val) {
    dst[0] = '0';
    return 1;
  }
  while (val) {
    tmp[n++] = (CHAR)('0' + (val % 10u));
    val /= 10u;
  }
  for (ULONG i = 0; i < n; i++)
    dst[i] = tmp[n - 1 - i];
  return n;
}

static ULONG format_uint_w(WCHAR *dst, ULONG val)
{
  CHAR tmp[16];
  ULONG n = format_uint_a(tmp, val);
  for (ULONG i = 0; i < n; i++)
    dst[i] = (WCHAR)tmp[i];
  return n;
}

static void parse_file_path(const UCHAR *payload, ULONG payload_len, ULONG type,
                            ULONG *part_out, WCHAR *path_out,
                            ULONG *path_chars_out)
{
  *part_out = 2u;
  *path_chars_out = 0;
  path_out[0] = 0;

  if (type == FILE_PATH_TYPE_NT) {
    const WCHAR *w = (const WCHAR *)payload;
    ULONG wlen = payload_len / sizeof(WCHAR);
    ULONG i = 0;
    while (i < wlen && w[i]) {
      if ((w[i] == 'e' || w[i] == 'E') && i + 1 < wlen &&
          w[i + 1] >= '0' && w[i + 1] <= '9') {
        ULONG p = parse_uint_w(w + i + 1, wlen - i - 1);
        if (p)
          *part_out = p;
      }
      else if ((w[i] == 'n' || w[i] == 'N') && i + 1 < wlen &&
               w[i + 1] >= '0' && w[i + 1] <= '9') {
        ULONG p = parse_uint_w(w + i + 1, wlen - i - 1);
        if (p)
          *part_out = p;
      }
      i++;
    }
    if (i < wlen)
      i++;
    ULONG n = 0;
    while (i < wlen && w[i] && n < BOOT_MAX_PATH_CHARS)
      path_out[n++] = w[i++];
    path_out[n] = 0;
    *path_chars_out = n;
  }
  else if (type == FILE_PATH_TYPE_ARC || type == FILE_PATH_TYPE_ARC_SIGNATURE) {
    const CHAR *a = (const CHAR *)payload;
    ULONG i = 0;
    while (i < payload_len && a[i] && a[i] != '\\') {
      if (i + 10 < payload_len &&
          (a[i] == 'p' || a[i] == 'P') && a[i + 1] == 'a' && a[i + 2] == 'r' &&
          a[i + 3] == 't' && a[i + 4] == 'i' && a[i + 5] == 't' &&
          a[i + 6] == 'i' && a[i + 7] == 'o' && a[i + 8] == 'n' &&
          a[i + 9] == '(') {
        ULONG p = parse_uint_a(a + i + 10, payload_len - i - 10);
        if (p)
          *part_out = p;
      }
      i++;
    }
    ULONG n = 0;
    while (i < payload_len && a[i] && n < BOOT_MAX_PATH_CHARS)
      path_out[n++] = (WCHAR)(UCHAR)a[i++];
    path_out[n] = 0;
    *path_chars_out = n;
  }
  else if (type == FILE_PATH_TYPE_EFI) {
    ULONG at = 0;
    while (at + 4 <= payload_len) {
      UCHAR ntype = payload[at];
      UCHAR nsub = payload[at + 1];
      ULONG nlen = (ULONG)payload[at + 2] | ((ULONG)payload[at + 3] << 8);
      if (nlen < 4 || at + nlen > payload_len)
        break;
      if (ntype == 0x7F && nsub == 0xFF)
        break;
      if (ntype == 0x04 && nsub == 0x01 && nlen >= 42) {
        ULONG p = 0;
        memcpy(&p, payload + at + 4, 4);
        if (p)
          *part_out = p;
      }
      else if (ntype == 0x04 && nsub == 0x04 && nlen > 4) {
        const WCHAR *w = (const WCHAR *)(payload + at + 4);
        ULONG wlen = (nlen - 4) / sizeof(WCHAR);
        ULONG n = 0;
        while (n < wlen && w[n] && n < BOOT_MAX_PATH_CHARS) {
          path_out[n] = w[n];
          n++;
        }
        path_out[n] = 0;
        *path_chars_out = n;
      }
      at += nlen;
    }
  }
}

NTSTATUS NTAPI NtTranslateFilePath(PVOID input_file_path, ULONG output_type,
                                   PVOID output_file_path,
                                   PULONG output_file_path_length)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!input_file_path || !output_file_path_length)
    return STATUS_INVALID_PARAMETER;
  if (output_type < FILE_PATH_TYPE_ARC || output_type > FILE_PATH_TYPE_EFI)
    return STATUS_INVALID_PARAMETER;
  if (KeGetPreviousMode() == UserMode) {
    if (((ULONG_PTR)input_file_path & 3) ||
        ((ULONG_PTR)output_file_path_length & 3))
      return STATUS_DATATYPE_MISALIGNMENT;
  }

  ULONG out_cap = 0;
  NTSTATUS status =
    boot_copy_in(&out_cap, output_file_path_length, sizeof(out_cap));
  if (!NT_SUCCESS(status))
    return status;
  if (!output_file_path)
    out_cap = 0;
  if (out_cap && KeGetPreviousMode() == UserMode &&
      ((ULONG_PTR)output_file_path & 3))
    return STATUS_DATATYPE_MISALIGNMENT;

  FILE_PATH_HEADER hdr;
  status = boot_copy_in(&hdr, input_file_path, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;
  if (hdr.Version != FILE_PATH_VERSION || hdr.Length < FILE_PATH_HEADER_SIZE ||
      hdr.Length > BOOT_MAX_ENTRY_BYTES || hdr.Type < FILE_PATH_TYPE_ARC ||
      hdr.Type > FILE_PATH_TYPE_EFI)
    return STATUS_INVALID_PARAMETER;

  PUCHAR in_buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, hdr.Length, BOOT_TAG);
  if (!in_buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  status = boot_copy_in(in_buf, input_file_path, hdr.Length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(in_buf);
    return status;
  }

  PUCHAR out_buf = nullptr;
  ULONG out_len = 0;

  if (hdr.Type == output_type) {
    out_len = hdr.Length;
    out_buf = in_buf;
    in_buf = nullptr;
  }
  else {
    ULONG part = 2u;
    WCHAR path[BOOT_MAX_PATH_CHARS + 1];
    ULONG path_chars = 0;
    parse_file_path(in_buf + FILE_PATH_HEADER_SIZE,
                    hdr.Length - FILE_PATH_HEADER_SIZE, hdr.Type, &part, path,
                    &path_chars);
    ExFreePool(in_buf);
    in_buf = nullptr;

    if (output_type == FILE_PATH_TYPE_NT) {
      static const WCHAR dev_prefix[] = L"\\Device\\HarddiskVolume";
      WCHAR dev[64];
      ULONG pfx = (ULONG)(RTL_NUMBER_OF(dev_prefix) - 1);
      memcpy(dev, dev_prefix, pfx * sizeof(WCHAR));
      ULONG num_len = format_uint_w(dev + pfx, part);
      dev[pfx + num_len] = 0;
      ULONG dev_bytes = (pfx + num_len + 1u) * sizeof(WCHAR);
      ULONG path_bytes = (path_chars + 1u) * sizeof(WCHAR);
      out_len = align4(FILE_PATH_HEADER_SIZE + dev_bytes + path_bytes);
      out_buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, out_len, BOOT_TAG);
      if (!out_buf)
        return STATUS_INSUFFICIENT_RESOURCES;
      FILE_PATH_HEADER oh = {FILE_PATH_VERSION, out_len, FILE_PATH_TYPE_NT};
      memcpy(out_buf, &oh, sizeof(oh));
      memcpy(out_buf + FILE_PATH_HEADER_SIZE, dev, dev_bytes);
      memcpy(out_buf + FILE_PATH_HEADER_SIZE + dev_bytes, path, path_bytes);
    }
    else if (output_type == FILE_PATH_TYPE_ARC ||
             output_type == FILE_PATH_TYPE_ARC_SIGNATURE) {
      CHAR arc[64 + BOOT_MAX_PATH_CHARS + 2];
      ULONG pos = 0;
      if (output_type == FILE_PATH_TYPE_ARC) {
        static const CHAR pfx[] = "multi(0)disk(0)rdisk(0)partition(";
        memcpy(arc, pfx, sizeof(pfx) - 1);
        pos = (ULONG)(sizeof(pfx) - 1);
      }
      else {
        static const CHAR hex[] = "0123456789abcdef";
        UCHAR guid[16] = {};
        MimeGptPartGuid(&HalBootInfo->drive, part, guid);
        ULONG sig = crc32(0, guid, sizeof(guid));
        static const CHAR spfx[] = "signature(";
        memcpy(arc, spfx, sizeof(spfx) - 1);
        pos = (ULONG)(sizeof(spfx) - 1);
        for (int shift = 28; shift >= 0; shift -= 4)
          arc[pos++] = hex[(sig >> shift) & 0xFu];
        static const CHAR mid[] = ")disk(0)rdisk(0)partition(";
        memcpy(arc + pos, mid, sizeof(mid) - 1);
        pos += (ULONG)(sizeof(mid) - 1);
      }
      pos += format_uint_a(arc + pos, part);
      arc[pos++] = ')';
      for (ULONG i = 0; i < path_chars; i++)
        arc[pos++] = (CHAR)(path[i] < 0x80 ? path[i] : '?');
      arc[pos++] = 0;
      out_len = align4(FILE_PATH_HEADER_SIZE + pos);
      out_buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, out_len, BOOT_TAG);
      if (!out_buf)
        return STATUS_INSUFFICIENT_RESOURCES;
      FILE_PATH_HEADER oh = {FILE_PATH_VERSION, out_len, output_type};
      memcpy(out_buf, &oh, sizeof(oh));
      memcpy(out_buf + FILE_PATH_HEADER_SIZE, arc, pos);
    }
    else {
      UCHAR guid[16] = {};
      MimeGptPartGuid(&HalBootInfo->drive, part, guid);
      ULONG hd_len = 42u;
      ULONG path_bytes = (path_chars + 1u) * sizeof(WCHAR);
      ULONG fpn_len = 4u + path_bytes;
      ULONG end_len = 4u;
      out_len = align4(FILE_PATH_HEADER_SIZE + hd_len + fpn_len + end_len);
      out_buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, out_len, BOOT_TAG);
      if (!out_buf)
        return STATUS_INSUFFICIENT_RESOURCES;
      FILE_PATH_HEADER oh = {FILE_PATH_VERSION, out_len, FILE_PATH_TYPE_EFI};
      memcpy(out_buf, &oh, sizeof(oh));
      ULONG at = FILE_PATH_HEADER_SIZE;
      out_buf[at + 0] = 0x04;
      out_buf[at + 1] = 0x01;
      out_buf[at + 2] = (UCHAR)hd_len;
      out_buf[at + 3] = 0;
      ULONG64 part_start = 0, part_size = 0;
      query_gpt_partition(part, &part_start, &part_size, guid);
      memcpy(out_buf + at + 4, &part, 4);
      memcpy(out_buf + at + 8, &part_start, 8);
      memcpy(out_buf + at + 16, &part_size, 8);
      memcpy(out_buf + at + 24, guid, 16);
      out_buf[at + 40] = 0x02;
      out_buf[at + 41] = 0x02;
      at += hd_len;
      out_buf[at + 0] = 0x04;
      out_buf[at + 1] = 0x04;
      out_buf[at + 2] = (UCHAR)(fpn_len & 0xFFu);
      out_buf[at + 3] = (UCHAR)(fpn_len >> 8);
      memcpy(out_buf + at + 4, path, path_bytes);
      at += fpn_len;
      out_buf[at + 0] = 0x7F;
      out_buf[at + 1] = 0xFF;
      out_buf[at + 2] = 0x04;
      out_buf[at + 3] = 0x00;
    }
  }

  status = boot_copy_out(output_file_path_length, &out_len, sizeof(out_len));
  if (NT_SUCCESS(status)) {
    if (out_cap < out_len)
      status = STATUS_BUFFER_TOO_SMALL;
    else
      status = boot_copy_out(output_file_path, out_buf, out_len);
  }
  if (out_buf)
    ExFreePool(out_buf);
  return status;
}

static BOOLEAN is_sb_protected_bcd_element(ULONG element_type)
{
  return element_type == 0x16000048u || element_type == 0x16000049u ||
         element_type == 0x1600004Au || element_type == 0x260000A0u;
}

NTSTATUS NTAPI NtFilterBootOption(ULONG filter_operation, ULONG object_type,
                                  ULONG element_type, PVOID data,
                                  ULONG data_size)
{
  if (!boot_check_privilege())
    return STATUS_PRIVILEGE_NOT_HELD;
  if (filter_operation > FILTER_BOOT_DELETE_ELEMENT)
    return STATUS_INVALID_PARAMETER;
  if ((data_size && !data) || data_size > BOOT_MAX_ENTRY_BYTES)
    return STATUS_INVALID_PARAMETER;

  PUCHAR copy = nullptr;
  if (data_size) {
    copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, data_size, BOOT_TAG);
    if (!copy)
      return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = boot_copy_in(copy, data, data_size);
    if (!NT_SUCCESS(status)) {
      ExFreePool(copy);
      return status;
    }
  }

  if (filter_operation != FILTER_BOOT_OPEN_SYSTEM_STORE &&
      HalBootInfo->sb_enabled && is_sb_protected_bcd_element(element_type)) {
    if (copy)
      ExFreePool(copy);
    return STATUS_SECUREBOOT_POLICY_VIOLATION_;
  }

  NTSTATUS status = STATUS_SUCCESS;
  lock_store();
  boot_store_init();
  if (filter_operation == FILTER_BOOT_SET_ELEMENT) {
    FILTERED_OPTION *found = nullptr;
    for (PLIST_ENTRY e = g_filtered_options.Flink; e != &g_filtered_options;
         e = e->Flink) {
      FILTERED_OPTION *opt = CONTAINING_RECORD(e, FILTERED_OPTION, Link);
      if (opt->ObjectType == object_type && opt->ElementType == element_type) {
        found = opt;
        break;
      }
    }
    if (found) {
      if (found->Data)
        ExFreePool(found->Data);
      found->Data = copy;
      found->DataSize = data_size;
      copy = nullptr;
    }
    else {
      FILTERED_OPTION *opt =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*opt), BOOT_TAG);
      if (!opt) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        opt->ObjectType = object_type;
        opt->ElementType = element_type;
        opt->Data = copy;
        opt->DataSize = data_size;
        copy = nullptr;
        InsertTailList(&g_filtered_options, &opt->Link);
      }
    }
  }
  else if (filter_operation == FILTER_BOOT_DELETE_ELEMENT) {
    for (PLIST_ENTRY e = g_filtered_options.Flink; e != &g_filtered_options;
         e = e->Flink) {
      FILTERED_OPTION *opt = CONTAINING_RECORD(e, FILTERED_OPTION, Link);
      if (opt->ObjectType == object_type && opt->ElementType == element_type) {
        RemoveEntryList(&opt->Link);
        if (opt->Data)
          ExFreePool(opt->Data);
        ExFreePool(opt);
        break;
      }
    }
  }
  unlock_store();

  if (copy)
    ExFreePool(copy);
  return status;
}
