#include "../ntos.h"

extern void IoPurgeKernelEas(PCWSTR path);

static void purge_file_kernel_eas(PFILE_OBJECT file)
{
  if (!file || !file->FileName.Buffer || !file->FileName.Length)
    return;
  ULONG chars = file->FileName.Length / sizeof(WCHAR);
  WCHAR stack_buf[260];
  PWSTR buf = stack_buf;
  if (chars >= RTL_NUMBER_OF(stack_buf)) {
    buf = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                          (SIZE_T)(chars + 1u) * sizeof(WCHAR),
                          KI_TAG('N', 't', 'f', 's'));
    if (!buf)
      return;
  }
  memcpy(buf, file->FileName.Buffer, chars * sizeof(WCHAR));
  buf[chars] = 0;
  IoPurgeKernelEas(buf);
  if (buf != stack_buf)
    ExFreePool(buf);
}

#define MIMEFS_CHUNK (128 * 1024)
/* the host lists a directory several entries per call. */
#define DIR_BATCH 64
#define MIMEFS_BOUNCE_CACHE_CAP 8u
static PUCHAR g_mimefs_bounce_cache[MIMEFS_BOUNCE_CACHE_CAP];
static ULONG g_mimefs_bounce_count;
static volatile LONG g_mimefs_bounce_lock;

static BOOLEAN physmap_ram_pa(const void *va, ULONG length, PULONG64 pa_out)
{
  if (!HalBootInfo || !length)
    return FALSE;
  ULONG_PTR v = (ULONG_PTR)va;
  ULONG64 ram_start = KiPhysmapBase + HalBootInfo->ram_base;
  if (v < ram_start || length > HalBootInfo->ram_size)
    return FALSE;
  if ((ULONG64)(v - ram_start) > HalBootInfo->ram_size - length)
    return FALSE;
  *pa_out = (ULONG64)(v - KiPhysmapBase);
  return TRUE;
}

static PUCHAR mimefs_bounce_alloc(ULONG *cap_out, BOOLEAN *cached_out)
{
  *cached_out = FALSE;
  ULONG64 state = KiAcquireRawLock(&g_mimefs_bounce_lock);
  PUCHAR cached =
    g_mimefs_bounce_count ? g_mimefs_bounce_cache[--g_mimefs_bounce_count]
                          : nullptr;
  KiReleaseRawLock(&g_mimefs_bounce_lock, state);
  if (cached) {
    *cap_out = MIMEFS_CHUNK;
    *cached_out = TRUE;
    return cached;
  }
  ULONG64 pa = MmAllocateContiguousNoZero(BYTES_TO_PAGES(MIMEFS_CHUNK));
  if (pa) {
    *cap_out = MIMEFS_CHUNK;
    *cached_out = TRUE;
    return HalPhysmap(pa);
  }
  pa = MmAllocatePageNoZero();
  if (!pa)
    return nullptr;
  *cap_out = PAGE_SIZE;
  return HalPhysmap(pa);
}

static void mimefs_bounce_free(PUCHAR buf, ULONG cap, BOOLEAN cached)
{
  if (!buf)
    return;
  if (!cached) {
    MmFreeContiguous(HalPhysicalOf(buf), BYTES_TO_PAGES(cap));
    return;
  }
  ULONG64 state = KiAcquireRawLock(&g_mimefs_bounce_lock);
  BOOLEAN kept = g_mimefs_bounce_count < MIMEFS_BOUNCE_CACHE_CAP;
  if (kept)
    g_mimefs_bounce_cache[g_mimefs_bounce_count++] = buf;
  KiReleaseRawLock(&g_mimefs_bounce_lock, state);
  if (!kept)
    MmFreeContiguous(HalPhysicalOf(buf), BYTES_TO_PAGES(MIMEFS_CHUNK));
}
#define STATUS_USER_MAPPED_FILE ((NTSTATUS)0xC0000243L)
#define STATUS_CANNOT_DELETE ((NTSTATUS)0xC0000121L)
#define STATUS_FILE_DELETED ((NTSTATUS)0xC0000123L)
#define STATUS_INVALID_VOLUME_LABEL ((NTSTATUS)0xC0000086L)

typedef struct MIMEFS_COUNTERS {
    ULONG64 Reads;
    ULONG64 ReadBytes;
    ULONG64 Writes;
    ULONG64 WriteBytes;
} MIMEFS_COUNTERS;

#define MIMEFS_MAX_CPUS 64

#ifndef FILE_DEVICE_CD_ROM
#define FILE_DEVICE_CD_ROM 0x00000002
#endif
#define FILE_REMOVABLE_MEDIA 0x00000001
#define FILE_READ_ONLY_DEVICE 0x00000002
#define FILE_READ_ONLY_VOLUME 0x00080000

typedef struct MIMEFS_VOLUME {
    ULONG HostVolume;
    ULONG Serial;
    ULONG64 VolumeSerial64;
    BOOLEAN Raw;     /* the disk device, \\.\PhysicalDrive0, which has the volume's drive behind it. */
    BOOLEAN Control; /* the \Ntfs file system control device registered with IoRegisterFileSystem. */
    BOOLEAN Esp;     /* EFI System Partition volume (GPT partition 2). */
    BOOLEAN Gone;    /* a host drive that was unplugged, its letter taken away. */
    ULONG DriveFlags; /* MIME_FS_DRIVE_* of a host drive. */
    WCHAR Label[33]; /* ntfs takes 32 characters. */
    MimeBootDrive Drive;
    BOOLEAN HasDrive;
    /* what the volume read and wrote, for each processor, as the statistics of the file system tell. */
    MIMEFS_COUNTERS Counters[MIMEFS_MAX_CPUS];
} MIMEFS_VOLUME;

static NTSTATUS volume_bytes(MIMEFS_VOLUME *vol, ULONGLONG *bytes);
static BOOLEAN stat_name(ULONG volume, const WCHAR *path, ULONG chars, MimeFsInfo *info);
static NTSTATUS volume_size(MIMEFS_VOLUME *vol, ULONG64 host, MimeFsVolumeInfo *out);
static void usn_record(ULONG volume, ULONG64 file_id, PCUNICODE_STRING path,
                       ULONG reason, ULONG attrs);

typedef struct ESP_NODE ESP_NODE;

typedef struct MIMEFS_SOP {
  SECTION_OBJECT_POINTERS Pointers;
  struct MIMEFS_SOP *Next;
  ULONG Volume;
  ULONG64 FileId;
  LONG RefCount;
  UNICODE_STRING RenamedName;
} MIMEFS_SOP;

typedef struct MIMEFS_FCB {
    const MimeRomEntry *Rom; /* set for system files served from the rom. */
    const ESP_NODE *EspNode; /* set for virtual ESP directories and synthetic files. */
    MIMEFS_SOP *Sop;         /* shared SectionObjectPointer for this stream. */
    ULONG64 Genuine;         /* host handle of microsoft's copy of a rom file of the manifest, 0 until it is opened, see host/genuine.c. */
    ULONG64 GenuineSize;     /* its size, which reads and data sections of the rom file show instead of the rom's. */
    MIMEFS_CACHE *Cache;     /* read only opens of host files. */
    ULONG Volume;
    ULONG64 FileId;
    ULONG64 HostHandle;
    FS_WB Wb;            /* small writes buffered for the host, see io/fswrite.c. */
    BOOLEAN Buffered;    /* not opened for write through or unbuffered i/o, so it may buffer. */
    BOOLEAN NoAccessTime; /* reads leave the access time alone. */
    LONGLONG LastTouch;   /* when a read last set the access time. */
    BOOLEAN StatOnly;    /* answers one query by name: no host handle, OpenInfo is the answer. */
    BOOLEAN Deferred;    /* opened for its attributes alone, without a host handle until one is needed, see ensure_host. */
    ULONG DeferredFlags; /* MIME_FS_OPEN_* of the open, for the host handle made later. */
    MimeFsInfo OpenInfo; /* what the host reported at open. */
    BOOLEAN OpenInfoWatched; /* OpenInfo answers queries while FsAttrUnchanged says so, see query. */
    LONG OpenInfoToken;
    LONGLONG OpenInfoTime;
    PFILE_OBJECT OpenFile;
    BOOLEAN Directory;
    BOOLEAN Link;         /* opened as the symbolic link or junction itself, which has no data. */
    ACCESS_MASK Access;   /* what the handle was given. */
    BOOLEAN Modified;     /* written through this handle: its last cleanup marks the file for archiving, as ntfs. */
    BOOLEAN DeleteOnClose;
    BOOLEAN DotsDone;
    UCHAR DotIndex;
    BOOLEAN DotQueried;
    BOOLEAN HostFiltered;
    BOOLEAN BatchEof;
    MimeFsInfo DotInfo;
    BOOLEAN HostDone; /* directories list host entries, then rom children. */
    ULONG DirIndex;
    ULONG RomIndex;
    BOOLEAN IsRoot;
    MimeFsDirEntry *Batch; /* host listing entries fetched together, starting at BatchFirst. */
    ULONG BatchFirst;
    ULONG BatchCount;
    UNICODE_STRING Pattern;
    WCHAR PatternBuffer[260];
    UCHAR Sharing;       /* SHARE_* of the open while it counts among the opens of the file, see share_open. */
    BOOLEAN ShareHeld;   /* the open is counted. */
} MIMEFS_FCB;

static NTSTATUS ensure_host(MIMEFS_FCB *fcb, PFILE_OBJECT file);

/*
 * the opens of each host file, as IoCheckShareAccess keeps them for a file: who reads, writes or may delete, and who
 * lets others do so. an open that would do what another forbids, or that forbids what another does, is
 * STATUS_SHARING_VIOLATION. an open that asks for attributes only does not count, yet it is a handle, and a file with
 * a handle open is not replaced by a rename.
 */
#ifndef FILE_ATTRIBUTE_TEMPORARY
#define FILE_ATTRIBUTE_TEMPORARY 0x00000100
#endif

#define SHARE_READS 0x01
#define SHARE_WRITES 0x02
#define SHARE_DELETES 0x04
#define SHARE_LETS_READ 0x08
#define SHARE_LETS_WRITE 0x10
#define SHARE_LETS_DELETE 0x20

typedef struct SHARE_FILE {
    struct SHARE_FILE *Next;
    ULONG Volume;
    ULONG64 FileId;
    ULONG Handles; /* every open with a host handle. */
    ULONG Opens;   /* those that read, write or may delete. */
    ULONG Readers, Writers, Deleters;
    ULONG LetRead, LetWrite, LetDelete;
} SHARE_FILE;

#define SHARE_BUCKETS 256
static SHARE_FILE *g_share[SHARE_BUCKETS];
static MIMEFS_SOP *g_sops[SHARE_BUCKETS];
static FAST_MUTEX g_share_lock;

static MIMEFS_SOP **sop_slot(ULONG volume, ULONG64 file_id)
{
  ULONG h = (ULONG)(file_id ^ (file_id >> 32) ^ ((ULONG64)volume * 2654435761u));
  MIMEFS_SOP **link = &g_sops[h & (SHARE_BUCKETS - 1)];
  while (*link && ((*link)->Volume != volume || (*link)->FileId != file_id))
    link = &(*link)->Next;
  return link;
}

static MIMEFS_SOP *sop_acquire(ULONG volume, ULONG64 file_id)
{
  ExAcquireFastMutex(&g_share_lock);
  MIMEFS_SOP **link = sop_slot(volume, file_id);
  MIMEFS_SOP *sop = *link;
  if (!sop) {
    sop = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*sop),
                          KI_TAG('N', 't', 'f', 'c'));
    if (sop) {
      sop->Volume = volume;
      sop->FileId = file_id;
      sop->Next = nullptr;
      *link = sop;
    }
  }
  if (sop)
    sop->RefCount++;
  ExReleaseFastMutex(&g_share_lock);
  return sop;
}

static void sop_release(MIMEFS_SOP *sop)
{
  if (!sop)
    return;
  PWCHAR renamed = nullptr;
  ExAcquireFastMutex(&g_share_lock);
  if (--sop->RefCount == 0) {
    MIMEFS_SOP **link = sop_slot(sop->Volume, sop->FileId);
    if (*link == sop)
      *link = sop->Next;
    renamed = sop->RenamedName.Buffer;
    ExFreePool(sop);
  }
  ExReleaseFastMutex(&g_share_lock);
  if (renamed)
    ExFreePool(renamed);
}

BOOLEAN IoCopyRenamedFileName(PFILE_OBJECT file, PWCHAR *out_buf,
                              USHORT *out_len)
{
  if (!file || !out_buf || !out_len || !IopIsMimeFs(file) || !file->FsContext)
    return FALSE;
  MIMEFS_FCB *fcb = file->FsContext;
  MIMEFS_SOP *sop = fcb->Sop;
  if (!sop)
    return FALSE;
  PWCHAR copy = nullptr;
  USHORT len = 0;
  ExAcquireFastMutex(&g_share_lock);
  if (sop->RenamedName.Buffer && sop->RenamedName.Length) {
    len = sop->RenamedName.Length;
    copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, len + sizeof(WCHAR),
                           KI_TAG('M', 'm', 'F', 'n'));
    if (copy) {
      memcpy(copy, sop->RenamedName.Buffer, len);
      copy[len / sizeof(WCHAR)] = 0;
    }
  }
  ExReleaseFastMutex(&g_share_lock);
  if (!copy)
    return FALSE;
  *out_buf = copy;
  *out_len = len;
  return TRUE;
}

static void sop_attach(PFILE_OBJECT file, MIMEFS_FCB *fcb, ULONG volume,
                       ULONG64 file_id)
{
  if (fcb->Directory)
    return;
  MIMEFS_SOP *sop = sop_acquire(volume, file_id);
  if (sop) {
    fcb->Sop = sop;
    file->SectionObjectPointer = &sop->Pointers;
  }
}

static UCHAR share_bits(ACCESS_MASK access, ULONG share)
{
    UCHAR bits = 0;
    if (access & (FILE_READ_DATA | FILE_EXECUTE | GENERIC_READ | GENERIC_EXECUTE | GENERIC_ALL | MAXIMUM_ALLOWED))
        bits |= SHARE_READS;
    if (access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED))
        bits |= SHARE_WRITES;
    if (access & (DELETE | GENERIC_ALL | MAXIMUM_ALLOWED))
        bits |= SHARE_DELETES;
    if (!bits)
        return 0;
    if (share & FILE_SHARE_READ)
        bits |= SHARE_LETS_READ;
    if (share & FILE_SHARE_WRITE)
        bits |= SHARE_LETS_WRITE;
    if (share & FILE_SHARE_DELETE)
        bits |= SHARE_LETS_DELETE;
    return bits;
}

static SHARE_FILE **share_slot(ULONG volume, ULONG64 file_id)
{
    SHARE_FILE **link = &g_share[(file_id * 0x9E3779B97F4A7C15ull >> 56) % SHARE_BUCKETS];
    while (*link && ((*link)->Volume != volume || (*link)->FileId != file_id))
        link = &(*link)->Next;
    return link;
}

static BOOLEAN share_allows(const SHARE_FILE *f, UCHAR bits)
{
    if (!f || !bits)
        return TRUE;
    if (((bits & SHARE_READS) && f->LetRead < f->Opens) || ((bits & SHARE_WRITES) && f->LetWrite < f->Opens) ||
        ((bits & SHARE_DELETES) && f->LetDelete < f->Opens))
        return FALSE;
    return !((f->Readers && !(bits & SHARE_LETS_READ)) || (f->Writers && !(bits & SHARE_LETS_WRITE)) ||
             (f->Deleters && !(bits & SHARE_LETS_DELETE)));
}

/* whether an open like this one would be let in, for an open that empties the file and cannot be taken back. */
static BOOLEAN share_would_allow(ULONG volume, ULONG64 file_id, UCHAR bits)
{
    ExAcquireFastMutex(&g_share_lock);
    BOOLEAN allowed = share_allows(*share_slot(volume, file_id), bits);
    ExReleaseFastMutex(&g_share_lock);
    return allowed;
}

/* whether an open of the file may write it. */
static BOOLEAN share_writers(ULONG volume, ULONG64 file_id)
{
    ExAcquireFastMutex(&g_share_lock);
    SHARE_FILE *f = *share_slot(volume, file_id);
    BOOLEAN writers = f && f->Writers;
    ExReleaseFastMutex(&g_share_lock);
    return writers;
}

/* counts the open of the file, or refuses it. */
static NTSTATUS share_open(MIMEFS_FCB *fcb, UCHAR bits)
{
    NTSTATUS status = STATUS_SUCCESS;
    ExAcquireFastMutex(&g_share_lock);
    SHARE_FILE **link = share_slot(fcb->Volume, fcb->FileId), *f = *link;
    if (!share_allows(f, bits)) {
        status = STATUS_SHARING_VIOLATION;
    } else if (!f && !(f = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*f), KI_TAG('N', 't', 'f', 'c')))) {
        status = STATUS_INSUFFICIENT_RESOURCES;
    } else {
        if (!*link) {
            memset(f, 0, sizeof(*f));
            f->Volume = fcb->Volume;
            f->FileId = fcb->FileId;
            *link = f;
        }
        f->Handles++;
        if (bits) {
            f->Opens++;
            f->Readers += (bits & SHARE_READS) != 0;
            f->Writers += (bits & SHARE_WRITES) != 0;
            f->Deleters += (bits & SHARE_DELETES) != 0;
            f->LetRead += (bits & SHARE_LETS_READ) != 0;
            f->LetWrite += (bits & SHARE_LETS_WRITE) != 0;
            f->LetDelete += (bits & SHARE_LETS_DELETE) != 0;
        }
        fcb->Sharing = bits;
        fcb->ShareHeld = TRUE;
    }
    ExReleaseFastMutex(&g_share_lock);
    return status;
}

/* the handle of the open closed. */
static void share_close(MIMEFS_FCB *fcb)
{
    if (!fcb->ShareHeld)
        return;
    ExAcquireFastMutex(&g_share_lock);
    SHARE_FILE **link = share_slot(fcb->Volume, fcb->FileId), *f = *link;
    if (f) {
        UCHAR bits = fcb->Sharing;
        f->Handles--;
        if (bits) {
            f->Opens--;
            f->Readers -= (bits & SHARE_READS) != 0;
            f->Writers -= (bits & SHARE_WRITES) != 0;
            f->Deleters -= (bits & SHARE_DELETES) != 0;
            f->LetRead -= (bits & SHARE_LETS_READ) != 0;
            f->LetWrite -= (bits & SHARE_LETS_WRITE) != 0;
            f->LetDelete -= (bits & SHARE_LETS_DELETE) != 0;
        }
        if (!f->Handles) {
            *link = f->Next;
            ExFreePool(f);
        }
    }
    fcb->ShareHeld = FALSE;
    ExReleaseFastMutex(&g_share_lock);
}

/*
 * the open is of another host file now, as when a link takes the place of the file or directory it was made from. its
 * count follows it, or the count of the old file would stay for whichever file the host gives that id next.
 */
static void share_moved(MIMEFS_FCB *fcb, ULONG64 file_id)
{
    if (fcb->FileId == file_id)
        return;
    BOOLEAN held = fcb->ShareHeld;
    UCHAR bits = fcb->Sharing;
    share_close(fcb);
    fcb->FileId = file_id;
    if (held)
        share_open(fcb, bits);
}

/* how many handles are open on the file. */
static ULONG share_handles(ULONG volume, ULONG64 file_id)
{
    ExAcquireFastMutex(&g_share_lock);
    SHARE_FILE *f = *share_slot(volume, file_id);
    ULONG handles = f ? f->Handles : 0;
    ExReleaseFastMutex(&g_share_lock);
    return handles;
}

static NTSTATUS host_status(ULONG64 hs, BOOLEAN path_missing)
{
    switch (hs) {
    case MIME_HC_STATUS_OK: return STATUS_SUCCESS;
    case MIME_HC_STATUS_NOT_FOUND: return path_missing ? STATUS_OBJECT_PATH_NOT_FOUND : STATUS_OBJECT_NAME_NOT_FOUND;
    case MIME_HC_STATUS_ACCESS_DENIED: return STATUS_ACCESS_DENIED;
    case MIME_HC_STATUS_EXISTS: return STATUS_OBJECT_NAME_COLLISION;
    case MIME_HC_STATUS_NOT_DIRECTORY: return STATUS_NOT_A_DIRECTORY;
    case MIME_HC_STATUS_IS_DIRECTORY: return STATUS_FILE_IS_A_DIRECTORY;
    case MIME_HC_STATUS_NO_MEMORY: return STATUS_INSUFFICIENT_RESOURCES;
    case MIME_HC_STATUS_NOT_EMPTY: return STATUS_DIRECTORY_NOT_EMPTY;
    case MIME_HC_STATUS_INVALID: return STATUS_INVALID_PARAMETER;
    case MIME_HC_STATUS_CROSS_DEVICE: return STATUS_NOT_SAME_DEVICE;
    case MIME_HC_STATUS_TOO_MANY_LINKS: return STATUS_TOO_MANY_LINKS;
    default: return STATUS_UNSUCCESSFUL;
    }
}

NTSTATUS MimeFsHostStatus(ULONG64 hs, BOOLEAN path_missing)
{
    return host_status(hs, path_missing);
}

static NTSTATUS complete(PIRP irp, NTSTATUS status, ULONG_PTR info)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = info;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    if (NT_SUCCESS(status) && info && (stack->MajorFunction == IRP_MJ_READ || stack->MajorFunction == IRP_MJ_WRITE) &&
        stack->DeviceObject) {
        MIMEFS_VOLUME *vol = stack->DeviceObject->DeviceExtension;
        MIMEFS_COUNTERS *counters = &vol->Counters[KeGetCurrentPrcb()->Number % MIMEFS_MAX_CPUS];
        if (stack->MajorFunction == IRP_MJ_READ) {
            counters->Reads++;
            counters->ReadBytes += info;
        } else {
            counters->Writes++;
            counters->WriteBytes += info;
        }
    }
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static PDRIVER_OBJECT g_driver;
static PDRIVER_OBJECT g_disk_driver;
static PDRIVER_OBJECT g_volmgr_driver;
static PDRIVER_OBJECT g_raid_driver;
volatile LONG MimeFsAllowCmJournal;

static BOOLEAN is_cm_journal_path(const WCHAR *name, ULONG chars)
{
  while (chars && name[0] == L'\\') {
    name++;
    chars--;
  }
  while (chars && name[chars - 1] == L'\\')
    chars--;
  static const WCHAR j1[] = L"Windows\\System32\\config\\registry.journal";
  static const WCHAR j2[] = L"Windows\\System32\\config\\registry.journal.new";
  const WCHAR *targets[2] = {j1, j2};
  ULONG lens[2] = {RTL_NUMBER_OF(j1) - 1, RTL_NUMBER_OF(j2) - 1};
  for (ULONG t = 0; t < 2; t++) {
    if (chars != lens[t])
      continue;
    BOOLEAN eq = TRUE;
    for (ULONG i = 0; i < chars; i++) {
      WCHAR a = name[i];
      WCHAR b = targets[t][i];
      if (a >= L'A' && a <= L'Z')
        a += L'a' - L'A';
      if (b >= L'A' && b <= L'Z')
        b += L'a' - L'A';
      if (a != b) {
        eq = FALSE;
        break;
      }
    }
    if (eq)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN is_mimefs_device(PDEVICE_OBJECT dev)
{
  if (!dev)
    return FALSE;
  if (dev->DriverObject == g_driver ||
      (g_disk_driver && dev->DriverObject == g_disk_driver) ||
      (g_volmgr_driver && dev->DriverObject == g_volmgr_driver) ||
      (g_raid_driver && dev->DriverObject == g_raid_driver))
    return TRUE;
  if (dev->Vpb && dev->Vpb->DeviceObject &&
      dev->Vpb->DeviceObject->DriverObject == g_driver)
    return TRUE;
  return FALSE;
}

BOOLEAN MimeFsLockIdentity(PFILE_OBJECT file, PULONG volume, PULONG64 file_id)
{
    if (!IopIsMimeFs(file))
        return FALSE;
    MIMEFS_FCB *fcb = file->FsContext;
    if (!fcb || fcb->Directory || fcb->StatOnly)
        return FALSE;
    *volume = (fcb->Rom || fcb->EspNode) ? ~0u : fcb->Volume;
    *file_id = fcb->Rom ? (ULONG64)(ULONG_PTR)fcb->Rom : fcb->FileId;
    return TRUE;
}

static WCHAR fold(WCHAR c)
{
    return c >= 'a' && c <= 'z' ? (WCHAR)(c - 32) : c;
}

#define KEY_FILE_SYSTEM L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\FileSystem"

/*
 * NtfsDisableLastAccessUpdate: with the value set, bit 0 decides whether reads set the access time. without it the
 * system manages the setting, and ntfs.sys of Windows 11 disables the updates on every volume of a client: the
 * default is 0x80000003, and the size threshold only matters on a server. writes set the access time either way.
 */
static BOOLEAN access_time_disabled(void)
{
    ULONG type, value, length = sizeof(value);
    if (NT_SUCCESS(CmQueryValueUnlessBusy(KEY_FILE_SYSTEM, L"NtfsDisableLastAccessUpdate", &type, &value, &length)) &&
        type == 4 /* REG_DWORD */ && length >= sizeof(value))
        return (value & 1) != 0;
    return TRUE;
}

static ULONG64 rom_base_filetime(void)
{
  return HalBootInfo && HalBootInfo->install_filetime
           ? HalBootInfo->install_filetime
           : HalRomFiletime();
}

static void rom_timestamps(const char *path, ULONG64 size, ULONG64 *created,
                           ULONG64 *written)
{
  ULONG64 base = rom_base_filetime();
  ULONG64 h = 0xCBF29CE484222325ull ^ size;
  for (ULONG i = 0; path && path[i]; i++)
    h = (h ^ (UCHAR)path[i]) * 0x100000001B3ull;
  ULONG64 age_sec = h % (30ull * 86400ull);
  ULONG64 sub_tick = (h >> 24) % 10000000ull;
  ULONG64 inst_off = ((h >> 12) % 3600ull) * 10000000ull + sub_tick;
  *created = base + inst_off;
  *written = base > age_sec * 10000000ull + sub_tick
               ? base - age_sec * 10000000ull - sub_tick
               : base;
}

static BOOLEAN gpu_vendor_present(ULONG vendor)
{
  if (!HalBootInfo) {
    return FALSE;
  }
  ULONG n = HalBootInfo->gpu_count;
  if (n > MIME_BOOT_GPUS) {
    n = MIME_BOOT_GPUS;
  }
  for (ULONG i = 0; i < n; i++) {
    if (HalBootInfo->gpus[i].vendor == vendor) {
      return TRUE;
    }
  }
  return FALSE;
}

static BOOLEAN vulkan_icd_override(const char *path, const char **out,
                                   ULONG *len)
{
  static const char nv64[] =
    "{\n"
    "    \"file_format_version\": \"1.0.0\",\n"
    "    \"ICD\": {\n"
    "        \"library_path\": \".\\\\nvoglv64.dll\",\n"
    "        \"api_version\": \"1.4.0\"\n"
    "    }\n"
    "}\n";
  static const char nv32[] =
    "{\n"
    "    \"file_format_version\": \"1.0.0\",\n"
    "    \"ICD\": {\n"
    "        \"library_path\": \".\\\\nvoglv32.dll\",\n"
    "        \"api_version\": \"1.4.0\"\n"
    "    }\n"
    "}\n";
  static const char amd64[] =
    "{\n"
    "    \"file_format_version\": \"1.0.0\",\n"
    "    \"ICD\": {\n"
    "        \"library_path\": \".\\\\amdvlk64.dll\",\n"
    "        \"api_version\": \"1.4.0\"\n"
    "    }\n"
    "}\n";
  static const char amd32[] =
    "{\n"
    "    \"file_format_version\": \"1.0.0\",\n"
    "    \"ICD\": {\n"
    "        \"library_path\": \".\\\\amdvlk32.dll\",\n"
    "        \"api_version\": \"1.4.0\"\n"
    "    }\n"
    "}\n";
  static const char intel64[] =
    "{\n"
    "    \"file_format_version\": \"1.0.0\",\n"
    "    \"ICD\": {\n"
    "        \"library_path\": \".\\\\igvk64.dll\",\n"
    "        \"api_version\": \"1.4.0\"\n"
    "    }\n"
    "}\n";
  static const char intel32[] =
    "{\n"
    "    \"file_format_version\": \"1.0.0\",\n"
    "    \"ICD\": {\n"
    "        \"library_path\": \".\\\\igvk32.dll\",\n"
    "        \"api_version\": \"1.4.0\"\n"
    "    }\n"
    "}\n";
  if (!path) {
    return FALSE;
  }
  const char *pick = nullptr;
  if (!_stricmp(path, "\\Windows\\System32\\nv-vk64.json")) {
    pick = nv64;
  }
  else if (!_stricmp(path, "\\Windows\\SysWOW64\\nv-vk32.json")) {
    pick = nv32;
  }
  else if (!_stricmp(path, "\\Windows\\System32\\amd-vulkan64.json")) {
    pick = amd64;
  }
  else if (!_stricmp(path, "\\Windows\\SysWOW64\\amd-vulkan32.json")) {
    pick = amd32;
  }
  else if (!_stricmp(path, "\\Windows\\System32\\igvk64.json")) {
    pick = intel64;
  }
  else if (!_stricmp(path, "\\Windows\\SysWOW64\\igvk32.json")) {
    pick = intel32;
  }
  else if (!_stricmp(path, "\\Windows\\System32\\vulkan-icd.json") ||
           !_stricmp(path, "\\Windows\\SysWOW64\\vulkan-icd.json")) {
    BOOLEAN wow = !_strnicmp(path, "\\Windows\\SysWOW64\\", 18);
    if (gpu_vendor_present(0x10DEu)) {
      pick = wow ? nv32 : nv64;
    }
    else if (gpu_vendor_present(0x1002u)) {
      pick = wow ? amd32 : amd64;
    }
    else if (gpu_vendor_present(0x8086u)) {
      pick = wow ? intel32 : intel64;
    }
  }
  if (!pick) {
    return FALSE;
  }
  if (out) {
    *out = pick;
  }
  if (len) {
    *len = (ULONG)strlen(pick);
  }
  return TRUE;
}

static const MimeRomEntry *vulkan_icd_dll_alias(PCWSTR path, ULONG chars,
                                                PCWSTR *alias)
{
  static const struct {
    PCWSTR path;
    ULONG vendor;
    BOOLEAN wow;
  } aliases[] = {
    {L"\\Windows\\System32\\nvoglv64.dll", 0x10DEu, FALSE},
    {L"\\Windows\\SysWOW64\\nvoglv32.dll", 0x10DEu, TRUE},
    {L"\\Windows\\System32\\amdvlk64.dll", 0x1002u, FALSE},
    {L"\\Windows\\SysWOW64\\amdvlk32.dll", 0x1002u, TRUE},
    {L"\\Windows\\System32\\igvk64.dll", 0x8086u, FALSE},
    {L"\\Windows\\SysWOW64\\igvk32.dll", 0x8086u, TRUE},
  };
  static const WCHAR vk64[] = L"\\Windows\\System32\\vulkan-1.dll";
  static const WCHAR vk32[] = L"\\Windows\\SysWOW64\\vulkan-1.dll";
  for (ULONG i = 0; i < RTL_NUMBER_OF(aliases); i++) {
    ULONG n = (ULONG)wcslen(aliases[i].path);
    if (chars == n && !_wcsnicmp(path, aliases[i].path, n) &&
        gpu_vendor_present(aliases[i].vendor)) {
      if (alias) {
        *alias = aliases[i].path;
      }
      return aliases[i].wow
        ? HalRomFind(vk32, RTL_NUMBER_OF(vk32) - 1)
        : HalRomFind(vk64, RTL_NUMBER_OF(vk64) - 1);
    }
  }
  return nullptr;
}

static ULONG64 rom_shown_size(const MimeRomEntry *rom)
{
  ULONG icd_len = 0;
  if (vulkan_icd_override(rom->path, nullptr, &icd_len)) {
    return icd_len;
  }
  return rom->genuine ? rom->genuine_size : rom->size;
}

static void rom_info(const MimeRomEntry *rom, MimeFsInfo *info)
{
  memset(info, 0, sizeof(*info));
  info->size = rom_shown_size(rom);
  info->allocation_size = (info->size + PAGE_SIZE - 1) & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 created = 0, written = 0;
  rom_timestamps(rom->path, info->size, &created, &written);
  info->creation_time = created;
  info->access_time = created;
  info->write_time = written;
  info->change_time = created;
  info->file_id = (1ull << 48) | (0x1000 + (ULONG64)(rom - HalRomEntry(0)));
  info->attributes = FILE_ATTRIBUTE_ARCHIVE;
  info->links = 1;
}

/* the length of the rom entry name when it is a direct child of dir, else 0. */
static ULONG rom_child(PCUNICODE_STRING dir, const MimeRomEntry *rom, WCHAR *name, ULONG capacity)
{
    if (!mime_rom_visible(rom, HalBootInfo->rom_hardware))
        return 0;
    ULONG dlen = dir->Length / sizeof(WCHAR);
    while (dlen && dir->Buffer[dlen - 1] == '\\')
        dlen--;
    ULONG plen = 0;
    while (plen < sizeof(rom->path) && rom->path[plen])
        plen++;
    if (plen <= dlen + 1 || rom->path[dlen] != '\\')
        return 0;
    for (ULONG i = 0; i < dlen; i++)
        if (fold((WCHAR)(UCHAR)rom->path[i]) != fold(dir->Buffer[i]))
            return 0;
    ULONG n = 0;
    for (ULONG i = dlen + 1; i < plen; i++) {
        if (rom->path[i] == '\\' || n == capacity)
            return 0;
        name[n++] = (WCHAR)(UCHAR)rom->path[i];
    }
    return n;
}

/* small hash set of directory paths that have at least one direct ROM child, built once. */
#define ROM_DIR_SLOTS 128
static ULONG g_rom_dir_hashes[ROM_DIR_SLOTS];
static volatile LONG g_rom_dirs_ready;

static ULONG rom_dir_hash_ascii(const char *s, ULONG len)
{
    ULONG h = 2166136261u;
    for (ULONG i = 0; i < len; i++)
        h = (h ^ fold((WCHAR)(UCHAR)s[i])) * 16777619u;
    return h ? h : 1;
}

static ULONG rom_dir_hash_wide(const WCHAR *s, ULONG len)
{
    ULONG h = 2166136261u;
    for (ULONG i = 0; i < len; i++)
        h = (h ^ fold(s[i])) * 16777619u;
    return h ? h : 1;
}

static void init_rom_dirs(void)
{
    if (__atomic_load_n(&g_rom_dirs_ready, __ATOMIC_ACQUIRE) == 2)
        return;
    LONG expected = 0;
    if (!__atomic_compare_exchange_n(&g_rom_dirs_ready, &expected, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_rom_dirs_ready, __ATOMIC_ACQUIRE) != 2)
            KiPause();
        return;
    }
    for (ULONG i = 0;; i++) {
        const MimeRomEntry *rom = HalRomEntry(i);
        if (!rom)
            break;
        if (!mime_rom_visible(rom, HalBootInfo->rom_hardware))
            continue;
        ULONG plen = 0;
        while (plen < sizeof(rom->path) && rom->path[plen])
            plen++;
        ULONG slash = plen;
        while (slash && rom->path[slash - 1] != '\\')
            slash--;
        if (!slash)
            continue;
        ULONG dlen = slash - 1;
        ULONG h = rom_dir_hash_ascii(rom->path, dlen);
        for (ULONG slot = h & (ROM_DIR_SLOTS - 1); ; slot = (slot + 1) & (ROM_DIR_SLOTS - 1)) {
            if (!g_rom_dir_hashes[slot] || g_rom_dir_hashes[slot] == h) {
                g_rom_dir_hashes[slot] = h;
                break;
            }
        }
    }
    __atomic_store_n(&g_rom_dirs_ready, 2, __ATOMIC_RELEASE);
}

static BOOLEAN rom_dir_has_children(PCUNICODE_STRING dir)
{
    init_rom_dirs();
    ULONG dlen = dir->Length / sizeof(WCHAR);
    while (dlen && dir->Buffer[dlen - 1] == '\\')
        dlen--;
    ULONG h = rom_dir_hash_wide(dir->Buffer, dlen);
    for (ULONG slot = h & (ROM_DIR_SLOTS - 1); g_rom_dir_hashes[slot]; slot = (slot + 1) & (ROM_DIR_SLOTS - 1))
        if (g_rom_dir_hashes[slot] == h)
            return TRUE;
    return FALSE;
}

static BOOLEAN rom_allows_host_override(const MimeRomEntry *rom)
{
  if (!rom || rom->genuine)
    return FALSE;
  return !_stricmp(rom->path, "\\Windows\\System32\\xinput1_3.dll") ||
         !_stricmp(rom->path, "\\Windows\\SysWOW64\\xinput1_3.dll");
}

static BOOLEAN rom_host_file_exists(ULONG volume, const MimeRomEntry *rom)
{
  if (!rom_allows_host_override(rom))
    return FALSE;
  WCHAR wpath[128];
  ULONG n = 0;
  while (n < sizeof(rom->path) && n < RTL_NUMBER_OF(wpath) && rom->path[n]) {
    wpath[n] = (WCHAR)(UCHAR)rom->path[n];
    n++;
  }
  if (!n)
    return FALSE;
  MimeFsInfo info;
  return stat_name(volume, wpath, n, &info) &&
         !(info.attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* host entries named like a rom file are stale copies, the rom wins. */
static BOOLEAN shadowed_by_rom(PCUNICODE_STRING dir, const WCHAR *name, ULONG chars)
{
    WCHAR path[128];
    ULONG dlen = dir->Length / sizeof(WCHAR);
    while (dlen && dir->Buffer[dlen - 1] == '\\')
        dlen--;
    if (dlen + 1 + chars > RTL_NUMBER_OF(path))
        return FALSE;
    memcpy(path, dir->Buffer, dlen * sizeof(WCHAR));
    path[dlen] = '\\';
    memcpy(path + dlen + 1, name, chars * sizeof(WCHAR));
    const MimeRomEntry *rom = HalRomFind(path, dlen + 1 + chars);
    return rom != nullptr && !rom_allows_host_override(rom);
}

static NTSTATUS create_rom(PIRP irp, PFILE_OBJECT file, const MimeRomEntry *rom, ACCESS_MASK access, ULONG options,
                           ULONG disposition, PIO_SECURITY_CONTEXT security, BOOLEAN check)
{
    if (options & FILE_DIRECTORY_FILE)
        return complete(irp, STATUS_NOT_A_DIRECTORY, 0);
    if ((disposition != FILE_OPEN && disposition != FILE_OPEN_IF) || (file->Flags & FO_DELETE_ON_CLOSE) ||
        (access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL | DELETE)))
        return complete(irp, STATUS_ACCESS_DENIED, 0);
    if (check) {
        ACCESS_MASK granted;
        NTSTATUS status = MimeFsCheckRomOpen(access, options, &granted);
        if (!NT_SUCCESS(status))
            return complete(irp, status, 0);
        security->GrantedAccess = granted;
        security->Checked = TRUE;
        file->ReadAccess = (granted & (FILE_READ_DATA | FILE_EXECUTE)) != 0;
    }
    MIMEFS_FCB *fcb = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MIMEFS_FCB), KI_TAG('N', 't', 'f', 'c'));
    if (!fcb)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    fcb->Rom = rom;
    file->FsContext = fcb;
    sop_attach(file, fcb, ~0u, (ULONG64)(ULONG_PTR)rom);
    return complete(irp, STATUS_SUCCESS, FILE_OPENED);
}

struct ESP_NODE {
  ULONG Id;
  ULONG ParentId;
  BOOLEAN Directory;
  UCHAR Synthetic;
  PCWSTR Path;
  PCWSTR Name;
  PCWSTR RomPath;
};

#define ESP_SYNTH_BOOTSTAT 1u
#define ESP_SYNTH_BCD 2u
#define ESP_SYNTH_BCD_LOG 3u
#define ESP_BOOTSTAT_SIZE 0x10000u
#define ESP_BCD_SIZE 0x6000u
#define ESP_BCD_LOG_SIZE 0x4000u

static const ESP_NODE g_esp_nodes[] = {
  {1, 0, TRUE, 0, L"\\", L"", nullptr},
  {2, 1, TRUE, 0, L"\\EFI", L"EFI", nullptr},
  {3, 2, TRUE, 0, L"\\EFI\\Boot", L"Boot", nullptr},
#if defined(__aarch64__)
  {4, 3, FALSE, 0, L"\\EFI\\Boot\\bootaa64.efi", L"bootaa64.efi",
   L"\\Windows\\Boot\\EFI\\bootmgfw.efi"},
#else
  {4, 3, FALSE, 0, L"\\EFI\\Boot\\bootx64.efi", L"bootx64.efi",
   L"\\Windows\\Boot\\EFI\\bootmgfw.efi"},
#endif
  {5, 2, TRUE, 0, L"\\EFI\\Microsoft", L"Microsoft", nullptr},
  {6, 5, TRUE, 0, L"\\EFI\\Microsoft\\Boot", L"Boot", nullptr},
  {7, 6, TRUE, 0, L"\\EFI\\Microsoft\\Boot\\en-US", L"en-US", nullptr},
  {8, 5, TRUE, 0, L"\\EFI\\Microsoft\\Recovery", L"Recovery", nullptr},
  {9, 6, FALSE, 0, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", L"bootmgfw.efi",
   L"\\Windows\\Boot\\EFI\\bootmgfw.efi"},
  {10, 6, FALSE, 0, L"\\EFI\\Microsoft\\Boot\\bootmgr.efi", L"bootmgr.efi",
   L"\\Windows\\Boot\\EFI\\bootmgr.efi"},
  {11, 6, FALSE, ESP_SYNTH_BOOTSTAT, L"\\EFI\\Microsoft\\Boot\\BOOTSTAT.DAT",
   L"BOOTSTAT.DAT", nullptr},
  {12, 6, FALSE, ESP_SYNTH_BCD, L"\\EFI\\Microsoft\\Boot\\BCD", L"BCD",
   nullptr},
  {13, 7, FALSE, 0, L"\\EFI\\Microsoft\\Boot\\en-US\\bootmgfw.efi.mui",
   L"bootmgfw.efi.mui", L"\\Windows\\Boot\\EFI\\en-US\\bootmgfw.efi.mui"},
  {14, 7, FALSE, 0, L"\\EFI\\Microsoft\\Boot\\en-US\\bootmgr.efi.mui",
   L"bootmgr.efi.mui", L"\\Windows\\Boot\\EFI\\en-US\\bootmgr.efi.mui"},
  {15, 7, FALSE, 0, L"\\EFI\\Microsoft\\Boot\\en-US\\memtest.efi.mui",
   L"memtest.efi.mui", L"\\Windows\\Boot\\EFI\\en-US\\memtest.efi.mui"},
  {16, 6, FALSE, 0, L"\\EFI\\Microsoft\\Boot\\memtest.efi", L"memtest.efi",
   L"\\Windows\\Boot\\EFI\\memtest.efi"},
  {17, 6, FALSE, ESP_SYNTH_BCD_LOG, L"\\EFI\\Microsoft\\Boot\\BCD.LOG",
   L"BCD.LOG", nullptr},
};

static const ESP_NODE *esp_find(const WCHAR *name, ULONG chars)
{
  while (chars > 1 && name[chars - 1] == '\\')
    chars--;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_esp_nodes); i++) {
    PCWSTR p = g_esp_nodes[i].Path;
    ULONG n = (ULONG)wcslen(p);
    if (n != chars)
      continue;
    BOOLEAN eq = TRUE;
    for (ULONG j = 0; j < n; j++) {
      if (fold(p[j]) != fold(name[j])) {
        eq = FALSE;
        break;
      }
    }
    if (eq)
      return &g_esp_nodes[i];
  }
  return nullptr;
}

static ULONG esp_synth_size(UCHAR kind)
{
  if (kind == ESP_SYNTH_BOOTSTAT)
    return ESP_BOOTSTAT_SIZE;
  if (kind == ESP_SYNTH_BCD)
    return ESP_BCD_SIZE;
  if (kind == ESP_SYNTH_BCD_LOG)
    return ESP_BCD_LOG_SIZE;
  return 0;
}

static const MimeRomEntry *esp_find_rom(const ESP_NODE *node)
{
  if (!node->RomPath)
    return nullptr;
  const MimeRomEntry *rom =
    HalRomFind(node->RomPath, (ULONG)wcslen(node->RomPath));
  if (!rom && node->Id == 16) {
    static const WCHAR fb[] = L"\\Windows\\Boot\\EFI\\bootmgr.efi";
    rom = HalRomFind(fb, RTL_NUMBER_OF(fb) - 1);
  }
  return rom;
}

static void esp_info(const ESP_NODE *node, MimeFsInfo *info)
{
  memset(info, 0, sizeof(*info));
  const MimeRomEntry *rom = esp_find_rom(node);
  if (rom) {
    rom_info(rom, info);
    info->file_id = (1ull << 48) | (0x2000ull + node->Id);
    return;
  }
  ULONG sz = esp_synth_size(node->Synthetic);
  info->size = sz;
  info->allocation_size = (sz + PAGE_SIZE - 1) & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 ts = rom_base_filetime() + (ULONG64)node->Id * 1370000000ull;
  info->creation_time = ts;
  info->access_time = ts;
  info->write_time = ts + 10000000ull;
  info->change_time = ts + 10000000ull;
  info->file_id = (1ull << 48) | (0x2000ull + node->Id);
  info->attributes = node->Directory
    ? FILE_ATTRIBUTE_DIRECTORY
    : (FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_SYSTEM);
  info->links = 1;
}

static void esp_fill_bootstat(UCHAR *buf, ULONG size)
{
  memset(buf, 0, size);
  if (size < 64)
    return;
  ULONG version = 5u;
  ULONG product = 1u;
  ULONG timeout = 30u;
  memcpy(buf + 0, &version, 4);
  memcpy(buf + 4, &product, 4);
  memcpy(buf + 12, &timeout, 4);
  buf[16] = 1;
  buf[17] = 1;
  buf[20] = 1;
  buf[22] = 1;
  buf[23] = 1;
}

typedef struct BCD_HIVE_BUILDER {
  UCHAR *Hbin;
  ULONG Cap;
  ULONG Cursor;
  ULONG SkOff;
  ULONG NkCount;
  ULONG64 Ts;
} BCD_HIVE_BUILDER;

static ULONG bcd_alloc_cell(BCD_HIVE_BUILDER *b, ULONG payload)
{
  ULONG total = (4u + payload + 7u) & ~7u;
  if (b->Cursor + total > b->Cap)
    return 0xFFFFFFFFu;
  ULONG off = b->Cursor;
  b->Cursor += total;
  LONG neg = -(LONG)total;
  memcpy(b->Hbin + off, &neg, 4);
  memset(b->Hbin + off + 4, 0, total - 4);
  return off;
}

static ULONG bcd_add_vk(BCD_HIVE_BUILDER *b, const char *name, ULONG type,
                        const void *data, ULONG len)
{
  ULONG nlen = (ULONG)strlen(name);
  ULONG data_off = 0xFFFFFFFFu;
  ULONG raw_len = len;
  if (len <= 4u) {
    raw_len = len | 0x80000000u;
    data_off = 0;
    if (len && data)
      memcpy(&data_off, data, len);
  }
  else {
    data_off = bcd_alloc_cell(b, len);
    if (data_off == 0xFFFFFFFFu)
      return 0xFFFFFFFFu;
    memcpy(b->Hbin + data_off + 4, data, len);
  }
  ULONG off = bcd_alloc_cell(b, 20u + nlen);
  if (off == 0xFFFFFFFFu)
    return 0xFFFFFFFFu;
  UCHAR *p = b->Hbin + off + 4;
  p[0] = 'v';
  p[1] = 'k';
  USHORT nl = (USHORT)nlen;
  USHORT fl = 0x0001u;
  memcpy(p + 2, &nl, 2);
  memcpy(p + 4, &raw_len, 4);
  memcpy(p + 8, &data_off, 4);
  memcpy(p + 12, &type, 4);
  memcpy(p + 16, &fl, 2);
  memcpy(p + 20, name, nlen);
  return off;
}

static ULONG bcd_add_nk(BCD_HIVE_BUILDER *b, const char *name, ULONG parent,
                        BOOLEAN is_root, const ULONG *vks, ULONG vk_count)
{
  ULONG nlen = (ULONG)strlen(name);
  ULONG vlist = 0xFFFFFFFFu;
  ULONG max_vn = 0, max_vd = 0;
  if (vk_count) {
    vlist = bcd_alloc_cell(b, vk_count * 4u);
    if (vlist == 0xFFFFFFFFu)
      return 0xFFFFFFFFu;
    for (ULONG i = 0; i < vk_count; i++) {
      memcpy(b->Hbin + vlist + 4 + i * 4u, &vks[i], 4);
      const UCHAR *vp = b->Hbin + vks[i] + 4;
      USHORT vnl = 0;
      ULONG vdl = 0;
      memcpy(&vnl, vp + 2, 2);
      memcpy(&vdl, vp + 4, 4);
      vdl &= 0x7FFFFFFFu;
      if ((ULONG)vnl * 2u > max_vn)
        max_vn = (ULONG)vnl * 2u;
      if (vdl > max_vd)
        max_vd = vdl;
    }
  }
  ULONG off = bcd_alloc_cell(b, 76u + nlen);
  if (off == 0xFFFFFFFFu)
    return 0xFFFFFFFFu;
  b->NkCount++;
  UCHAR *p = b->Hbin + off + 4;
  p[0] = 'n';
  p[1] = 'k';
  USHORT flags = is_root ? 0x002Cu : 0x0020u;
  ULONG none = 0xFFFFFFFFu;
  USHORT nl = (USHORT)nlen;
  memcpy(p + 2, &flags, 2);
  memcpy(p + 4, &b->Ts, 8);
  memcpy(p + 16, &parent, 4);
  memcpy(p + 28, &none, 4);
  memcpy(p + 32, &none, 4);
  memcpy(p + 36, &vk_count, 4);
  memcpy(p + 40, &vlist, 4);
  memcpy(p + 44, &b->SkOff, 4);
  memcpy(p + 48, &none, 4);
  memcpy(p + 60, &max_vn, 4);
  memcpy(p + 64, &max_vd, 4);
  memcpy(p + 72, &nl, 2);
  memcpy(p + 76, name, nlen);
  return off;
}

static void bcd_attach_children(BCD_HIVE_BUILDER *b, ULONG parent_off,
                                const ULONG *kids, const char *const *names,
                                ULONG count)
{
  if (!count || parent_off == 0xFFFFFFFFu)
    return;
  ULONG order[16];
  if (count > RTL_NUMBER_OF(order))
    count = RTL_NUMBER_OF(order);
  for (ULONG i = 0; i < count; i++) {
    if (kids[i] == 0xFFFFFFFFu)
      return;
    order[i] = i;
  }
  for (ULONG i = 1; i < count; i++) {
    ULONG cur = order[i];
    ULONG j = i;
    while (j > 0 && _stricmp(names[order[j - 1]], names[cur]) > 0) {
      order[j] = order[j - 1];
      j--;
    }
    order[j] = cur;
  }
  ULONG lf = bcd_alloc_cell(b, 4u + count * 8u);
  if (lf == 0xFFFFFFFFu)
    return;
  UCHAR *lp = b->Hbin + lf + 4;
  lp[0] = 'l';
  lp[1] = 'f';
  USHORT cnt = (USHORT)count;
  memcpy(lp + 2, &cnt, 2);
  ULONG max_kn = 0;
  for (ULONG i = 0; i < count; i++) {
    ULONG idx = order[i];
    ULONG k_off = kids[idx];
    const char *kn = names[idx];
    ULONG kl = (ULONG)strlen(kn);
    if (kl * 2u > max_kn)
      max_kn = kl * 2u;
    memcpy(lp + 4 + i * 8u, &k_off, 4);
    for (ULONG c = 0; c < 4 && c < kl; c++)
      lp[4 + i * 8u + 4 + c] = (UCHAR)kn[c];
    memcpy(b->Hbin + k_off + 4 + 16, &parent_off, 4);
  }
  UCHAR *pp = b->Hbin + parent_off + 4;
  memcpy(pp + 20, &count, 4);
  memcpy(pp + 28, &lf, 4);
  memcpy(pp + 52, &max_kn, 4);
}

static ULONG bcd_elem_bin(BCD_HIVE_BUILDER *b, const char *id_name,
                          const void *data, ULONG len)
{
  ULONG vk = bcd_add_vk(b, "Element", 3u, data, len);
  return bcd_add_nk(b, id_name, 0xFFFFFFFFu, FALSE, &vk, 1u);
}

static ULONG bcd_elem_sz(BCD_HIVE_BUILDER *b, const char *id_name, PCWSTR text)
{
  ULONG bytes = (ULONG)((wcslen(text) + 1u) * sizeof(WCHAR));
  ULONG vk = bcd_add_vk(b, "Element", 1u, text, bytes);
  return bcd_add_nk(b, id_name, 0xFFFFFFFFu, FALSE, &vk, 1u);
}

static ULONG bcd_build_object(BCD_HIVE_BUILDER *b, const char *guid_str,
                              ULONG obj_type, const ULONG *elems,
                              const char *const *elem_names, ULONG elem_count)
{
  ULONG type_vk = bcd_add_vk(b, "Type", 4u, &obj_type, 4u);
  ULONG desc_nk = bcd_add_nk(b, "Description", 0xFFFFFFFFu, FALSE, &type_vk, 1);
  ULONG elems_nk = bcd_add_nk(b, "Elements", 0xFFFFFFFFu, FALSE, nullptr, 0);
  bcd_attach_children(b, elems_nk, elems, elem_names, elem_count);
  ULONG obj_nk = bcd_add_nk(b, guid_str, 0xFFFFFFFFu, FALSE, nullptr, 0);
  ULONG kids[2] = {desc_nk, elems_nk};
  const char *knames[2] = {"Description", "Elements"};
  bcd_attach_children(b, obj_nk, kids, knames, 2);
  return obj_nk;
}

static void esp_fill_bcd(UCHAR *buf, ULONG size)
{
  memset(buf, 0, size);
  if (size < 0x2000u)
    return;
  ULONG hbin_sz = size - 0x1000u;
  ULONG64 ts = rom_base_filetime() + 4500000000ull;
  UCHAR *hbin = buf + 0x1000u;
  memcpy(hbin, "hbin", 4);
  memcpy(hbin + 8, &hbin_sz, 4);
  memcpy(hbin + 16, &ts, 8);

  BCD_HIVE_BUILDER b = {hbin, hbin_sz, 0x20u, 0xFFFFFFFFu, 0, ts};

  /* root cell must start at offset 0x20 so root_off = 0x20 is exact. */
  ULONG root_nk = bcd_add_nk(&b, "BCD00000000", 0xFFFFFFFFu, TRUE, nullptr, 0);

  /* minimal valid self-relative sk cell shared by every nk cell. */
  static const UCHAR sd[] = {
    0x01, 0x00, 0x04, 0x80, 0x14, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x34, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x05, 0x20, 0x00, 0x00, 0x00, 0x20, 0x02, 0x00, 0x00,
    0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x20, 0x00, 0x00, 0x00,
    0x20, 0x02, 0x00, 0x00, 0x02, 0x00, 0x1c, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x14, 0x00, 0x3f, 0x00, 0x0f, 0x00, 0x01, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
  };
  ULONG sk_off = bcd_alloc_cell(&b, 20u + sizeof(sd));
  if (sk_off != 0xFFFFFFFFu) {
    UCHAR *sp = hbin + sk_off + 4;
    sp[0] = 's';
    sp[1] = 'k';
    ULONG sd_len = sizeof(sd);
    memcpy(sp + 4, &sk_off, 4);
    memcpy(sp + 8, &sk_off, 4);
    memcpy(sp + 16, &sd_len, 4);
    memcpy(sp + 20, sd, sizeof(sd));
    b.SkOff = sk_off;
    memcpy(hbin + root_nk + 4 + 44, &sk_off, 4);
  }

  /* hive Description key. */
  static const WCHAR kname[] = L"BCD00000000";
  ULONG one = 1u;
  ULONG d_vks[3] = {
    bcd_add_vk(&b, "KeyName", 1u, kname, sizeof(kname)),
    bcd_add_vk(&b, "System", 4u, &one, 4u),
    bcd_add_vk(&b, "TreatAsSystem", 4u, &one, 4u),
  };
  ULONG desc_nk = bcd_add_nk(&b, "Description", root_nk, FALSE, d_vks, 3);

  GUID boot_id;
  KiBootIdentifier(&boot_id);
  char cur_guid[48] = {};
  WCHAR cur_wguid[48] = {};
  _snprintf(cur_guid, sizeof(cur_guid) - 1,
            "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
            boot_id.Data1, boot_id.Data2, boot_id.Data3, boot_id.Data4[0],
            boot_id.Data4[1], boot_id.Data4[2], boot_id.Data4[3],
            boot_id.Data4[4], boot_id.Data4[5], boot_id.Data4[6],
            boot_id.Data4[7]);
  for (ULONG i = 0; cur_guid[i] && i < 47; i++)
    cur_wguid[i] = (WCHAR)(UCHAR)cur_guid[i];

  UCHAR zero1 = 0;
  UCHAR one8[8] = {1};
  UCHAR hv8[8] = {HalBootInfo->vbs_enabled ? 1u : 0u};

  /* {bootmgr} object. */
  ULONG bm_el[5] = {
    bcd_elem_sz(&b, "12000002", L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"),
    bcd_elem_sz(&b, "12000004", L"Windows Boot Manager"),
    bcd_elem_bin(&b, "16000048", &zero1, 1u),
    bcd_elem_bin(&b, "16000049", &zero1, 1u),
    bcd_elem_sz(&b, "23000003", cur_wguid),
  };
  const char *bm_names[5] = {
    "12000002", "12000004", "16000048", "16000049", "23000003",
  };
  ULONG bm_nk = bcd_build_object(
    &b, "{9dea862c-5cdd-4e70-acc1-f32b344d4795}", 0x10100002u,
    bm_el, bm_names, 5);

  /* {current} OS loader object matching KiBootIdentifier. */
  ULONG cur_el[7] = {
    bcd_elem_sz(&b, "12000002", L"\\Windows\\system32\\winload.efi"),
    bcd_elem_sz(&b, "12000004", L"Windows 11"),
    bcd_elem_bin(&b, "16000048", &zero1, 1u),
    bcd_elem_bin(&b, "16000049", &zero1, 1u),
    bcd_elem_sz(&b, "22000002", L"\\Windows"),
    bcd_elem_bin(&b, "250000c2", one8, 8u),
    bcd_elem_bin(&b, "250000f0", hv8, 8u),
  };
  const char *cur_names[7] = {
    "12000002", "12000004", "16000048", "16000049",
    "22000002", "250000c2", "250000f0",
  };
  ULONG cur_nk = bcd_build_object(
    &b, cur_guid, 0x10200003u, cur_el, cur_names, 7);

  /* {memdiag} object. */
  ULONG md_el[2] = {
    bcd_elem_sz(&b, "12000002", L"\\EFI\\Microsoft\\Boot\\memtest.efi"),
    bcd_elem_sz(&b, "12000004", L"Windows Memory Diagnostic"),
  };
  const char *md_names[2] = {"12000002", "12000004"};
  ULONG md_nk = bcd_build_object(
    &b, "{b2721d73-1db4-4c62-bf78-c548a880142d}", 0x10200005u,
    md_el, md_names, 2);

  ULONG objs_nk = bcd_add_nk(&b, "Objects", root_nk, FALSE, nullptr, 0);
  ULONG obj_kids[3] = {bm_nk, cur_nk, md_nk};
  const char *obj_names[3] = {
    "{9dea862c-5cdd-4e70-acc1-f32b344d4795}",
    cur_guid,
    "{b2721d73-1db4-4c62-bf78-c548a880142d}",
  };
  bcd_attach_children(&b, objs_nk, obj_kids, obj_names, 3);

  ULONG root_kids[2] = {desc_nk, objs_nk};
  const char *root_names[2] = {"Description", "Objects"};
  bcd_attach_children(&b, root_nk, root_kids, root_names, 2);

  if (sk_off != 0xFFFFFFFFu)
    memcpy(hbin + sk_off + 4 + 12, &b.NkCount, 4);
  if (b.Cursor + 4u <= b.Cap) {
    LONG free_sz = (LONG)(b.Cap - b.Cursor);
    memcpy(hbin + b.Cursor, &free_sz, 4);
  }

  memcpy(buf, "regf", 4);
  ULONG seq = 1u, major = 1u, minor = 5u, format = 1u, cluster = 1u;
  memcpy(buf + 4, &seq, 4);
  memcpy(buf + 8, &seq, 4);
  memcpy(buf + 12, &ts, 8);
  memcpy(buf + 20, &major, 4);
  memcpy(buf + 24, &minor, 4);
  memcpy(buf + 32, &format, 4);
  memcpy(buf + 36, &root_nk, 4);
  memcpy(buf + 40, &hbin_sz, 4);
  memcpy(buf + 44, &cluster, 4);
  static const WCHAR fname[] = L"BCD";
  memcpy(buf + 48, fname, sizeof(fname));
  ULONG csum = 0;
  for (ULONG i = 0; i < 127; i++) {
    ULONG v;
    memcpy(&v, buf + i * 4, 4);
    csum ^= v;
  }
  if (csum == 0)
    csum = 1u;
  else if (csum == 0xFFFFFFFFu)
    csum = 0xFFFFFFFEu;
  memcpy(buf + 508, &csum, 4);
}

static NTSTATUS create_esp(PIRP irp, PFILE_OBJECT file, ACCESS_MASK access,
                           ULONG options, ULONG disposition,
                           PIO_SECURITY_CONTEXT security, BOOLEAN check)
{
  ULONG chars = file->FileName.Length / sizeof(WCHAR);
  const ESP_NODE *node = esp_find(file->FileName.Buffer, chars);
  if (!node)
    return complete(irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);
  if (node->RomPath) {
    const MimeRomEntry *rom = esp_find_rom(node);
    if (!rom)
      return complete(irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);
    return create_rom(irp, file, rom, access, options, disposition, security,
                      check);
  }
  if (node->Directory && (options & FILE_NON_DIRECTORY_FILE))
    return complete(irp, STATUS_FILE_IS_A_DIRECTORY, 0);
  if (!node->Directory && (options & FILE_DIRECTORY_FILE))
    return complete(irp, STATUS_NOT_A_DIRECTORY, 0);
  if ((disposition != FILE_OPEN && disposition != FILE_OPEN_IF) ||
      (file->Flags & FO_DELETE_ON_CLOSE) ||
      (access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL | DELETE)))
    return complete(irp, STATUS_ACCESS_DENIED, 0);
  if (check) {
    ACCESS_MASK granted;
    NTSTATUS status = MimeFsCheckRomOpen(access, options, &granted);
    if (!NT_SUCCESS(status))
      return complete(irp, status, 0);
    security->GrantedAccess = granted;
    security->Checked = TRUE;
    file->ReadAccess = (granted & (FILE_READ_DATA | FILE_EXECUTE)) != 0;
  }
  MIMEFS_FCB *fcb = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MIMEFS_FCB),
                                    KI_TAG('N', 't', 'f', 'c'));
  if (!fcb)
    return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
  fcb->EspNode = node;
  fcb->Directory = node->Directory;
  fcb->IsRoot = node->Id == 1;
  fcb->FileId = (1ull << 48) | (0x2000ull + node->Id);
  file->FsContext = fcb;
  sop_attach(file, fcb, ~1u, fcb->FileId);
  return complete(irp, STATUS_SUCCESS, FILE_OPENED);
}

/* the rom file behind a file object of this driver, for zero copy image sections. */
const MimeRomEntry *IoGetRomFile(PFILE_OBJECT file)
{
  if (!IopIsMimeFs(file) || !file->FsContext)
    return nullptr;
  return ((MIMEFS_FCB *)file->FsContext)->Rom;
}

/*
 * the host handle of microsoft's copy of a rom file, opened on the first read or section that needs it, 0 for a file
 * the manifest does not list or when the host cannot open it. one open per file object at most: an open or a stat
 * never asks for it. GenuineSize is published before the handle, so a reader that sees the handle sees the size.
 */
static ULONG64 ensure_genuine(MIMEFS_FCB *fcb)
{
    ULONG64 handle = __atomic_load_n(&fcb->Genuine, __ATOMIC_ACQUIRE);
    if (handle)
        return handle;
    if (!fcb->Rom->genuine)
        return 0;
    MimeFsInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), KI_TAG('N', 't', 'f', 's'));
    if (!info)
        return 0;
    ULONG64 opened = 0;
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_GENUINE_OPEN, fcb->Rom->genuine - 1, HalPhysicalOf(info), 0, 0, 0, 0,
                                      &opened);
    ULONG64 size = info->size;
    ExFreePool(info);
    if (hs != MIME_HC_STATUS_OK || !opened)
        return 0;
    fcb->GenuineSize = size;
    ULONG64 expected = 0;
    if (!__atomic_compare_exchange_n(&fcb->Genuine, &expected, opened, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        /* another reader opened it first: keep theirs and close ours. */
        HalHypercallUnlocked(MIME_HC_FS_CLOSE, opened, 0, 0, 0, 0, 0, nullptr);
        return expected;
    }
    return opened;
}

/*
 * the pages backing a file for sections: the rom, or a window on the host's page cache, so a view and reads or writes
 * of the file see each other at once. a read-only file's window is shared by its readers; one for a handle opened
 * for writing, or for a writable view, belongs to the section. a file with a window in use buffers no writes, see
 * io/fswrite.c, and what it buffered is flushed before the window is made. *ref is released with IoReleaseFileWindow.
 */
typedef struct MIMEFS_WINDOW_REF {
    MIMEFS_CACHE *Cache; /* a shared window, held by the cache entry. */
    ULONG64 Private;     /* guest address of the section's private window. */
    ULONG Volume;
    ULONG64 FileId;
    BOOLEAN Image; /* the window of an image section. */
    BOOLEAN Genuine; /* a private window of a rom file's genuine host handle, released by unmapping alone. */
} MIMEFS_WINDOW_REF;

static NTSTATUS query(MIMEFS_FCB *fcb, MimeFsInfo *info);
#define FILE_ATTRIBUTE_SPARSE_FILE 0x00000200
static NTSTATUS current_attributes(MIMEFS_FCB *fcb, ULONG *attributes);
static void add_attributes(PFILE_OBJECT file, MIMEFS_FCB *fcb, ULONG attributes);
static ULONG64 compressed_size(MIMEFS_FCB *fcb, const MimeFsInfo *info);

BOOLEAN IoFileIdentity(PFILE_OBJECT file, PULONG volume, PULONG64 file_id)
{
    if (!IopIsMimeFs(file) || !file->FsContext)
        return FALSE;
    MIMEFS_FCB *fcb = file->FsContext;
    if (fcb->Rom || fcb->EspNode || fcb->Directory || fcb->Link || fcb->StatOnly)
        return FALSE;
    *volume = fcb->Volume;
    *file_id = fcb->FileId;
    return TRUE;
}

BOOLEAN IoGetFileWindowEx(PFILE_OBJECT file, BOOLEAN writable, ULONG64 minimum_size, PULONG64 pa, PULONG64 size, PVOID *ref)
{
    *ref = nullptr;
    if (!IopIsMimeFs(file) || !file->FsContext)
        return FALSE;
    MIMEFS_FCB *fcb = file->FsContext;
    if (fcb->Rom) {
        if (writable || vulkan_icd_override(fcb->Rom->path, nullptr, nullptr))
            return FALSE;
        /* a data section of a file of the manifest maps microsoft's copy. */
        if (fcb->Rom->genuine) {
            ULONG64 genuine = ensure_genuine(fcb);
            MIMEFS_WINDOW_REF *r =
                genuine ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('N', 't', 'f', 'f')) : nullptr;
            ULONG64 window = 0;
            if (r && FsCacheMapPrivate(genuine, FALSE, &window)) {
                memset(r, 0, sizeof(*r));
                r->Private = window;
                r->Genuine = TRUE;
                *pa = window;
                *size = fcb->GenuineSize;
                *ref = r;
                return TRUE;
            }
            if (r)
                ExFreePool(r);
            return FALSE;
        }
        *pa = HalRomPhysical(fcb->Rom);
        *size = fcb->Rom->size;
        return TRUE;
    }
    if (fcb->EspNode)
        return FALSE;
    if (fcb->Directory || fcb->StatOnly || (writable && !file->WriteAccess) || !NT_SUCCESS(ensure_host(fcb, file)))
        return FALSE;
    MIMEFS_WINDOW_REF *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('N', 't', 'f', 'f'));
    if (!r)
        return FALSE;
    memset(r, 0, sizeof(*r));
    r->Volume = fcb->Volume;
    r->FileId = fcb->FileId;
    /* counted first so concurrent writes go to the host, then what was buffered is flushed. */
    FsWbMapped(r->Volume, r->FileId, 1);
    FsWbSync(&fcb->Wb);
    BOOLEAN done = FALSE;
    if (!writable && fcb->Cache && FsCacheGetWindow(fcb->Cache, fcb->HostHandle, pa, size)) {
        r->Cache = fcb->Cache;
        done = TRUE;
    }
    if (!done) {
        MimeFsInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), KI_TAG('N', 't', 'f', 's'));
        if (info && NT_SUCCESS(query(fcb, info)) && (info->size || (writable && minimum_size))) {
            ULONG64 length = info->size;
            /* a section larger than the file extends the file. */
            if (writable && minimum_size > length) {
                FsCacheInvalidate(fcb->Volume, fcb->FileId);
                if (HalHypercallUnlocked(MIME_HC_FS_SET_SIZE, fcb->HostHandle, minimum_size, 0, 0, 0, 0, nullptr) == MIME_HC_STATUS_OK) {
                    length = minimum_size;
                    FsNotifyReport(fcb->Volume, &file->FileName, FILE_ACTION_MODIFIED,
                                   FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
                }
            }
            if (length >= minimum_size || !writable) {
                done = FsCacheMapPrivate(fcb->HostHandle, writable, pa);
                if (done) {
                    r->Private = *pa;
                    *size = length;
                }
            }
        }
        if (info)
            ExFreePool(info);
    }
    if (!done) {
        FsWbMapped(r->Volume, r->FileId, -1);
        ExFreePool(r);
        return FALSE;
    }
    *ref = r;
    return TRUE;
}

BOOLEAN IoGetFileWindow(PFILE_OBJECT file, PULONG64 pa, PULONG64 size, PVOID *ref)
{
    return IoGetFileWindowEx(file, FALSE, 0, pa, size, ref);
}

BOOLEAN IoGetGenuineFileWindow(PFILE_OBJECT file, PULONG64 pa, PULONG64 size,
                               PVOID *ref)
{
  *ref = nullptr;
  if (!file || !IopIsMimeFs(file) || !file->FsContext)
    return FALSE;
  MIMEFS_FCB *fcb = file->FsContext;
  if (!fcb->Rom || !fcb->Rom->genuine)
    return FALSE;
  ULONG64 genuine = ensure_genuine(fcb);
  if (!genuine)
    return FALSE;
  MIMEFS_WINDOW_REF *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r),
                                         KI_TAG('N', 't', 'f', 'f'));
  ULONG64 window = 0;
  if (r && FsCacheMapPrivate(genuine, FALSE, &window)) {
    memset(r, 0, sizeof(*r));
    r->Private = window;
    r->Genuine = TRUE;
    *pa = window;
    *size = fcb->GenuineSize;
    *ref = r;
    return TRUE;
  }
  if (r)
    ExFreePool(r);
  return FALSE;
}

/*
 * pure manifest files (rom->size == 0) map microsoft's copy; dual-entry files (rom->size != 0 && rom->genuine != 0)
 * execute mime's image from ROM while exposing microsoft's signed file on disk through mimefs reads/data sections.
 */
BOOLEAN IoGetImageFileWindow(PFILE_OBJECT file, PULONG64 pa, PULONG64 size, PVOID *ref)
{
  *ref = nullptr;
  if (IopIsMimeFs(file) && file->FsContext &&
      ((MIMEFS_FCB *)file->FsContext)->Rom &&
      ((MIMEFS_FCB *)file->FsContext)->Rom->size) {
        const MimeRomEntry *rom = ((MIMEFS_FCB *)file->FsContext)->Rom;
        *pa = HalRomPhysical(rom);
        *size = rom->size;
        return TRUE;
    }
    if (!IoGetFileWindowEx(file, FALSE, 0, pa, size, ref))
        return FALSE;
    MIMEFS_WINDOW_REF *r = *ref;
    if (r && !r->Genuine) {
        r->Image = TRUE;
        FsWbImageMapped(r->Volume, r->FileId, 1);
    }
    return TRUE;
}

void IoReleaseFileWindow(PVOID ref)
{
    MIMEFS_WINDOW_REF *r = ref;
    if (!r)
        return;
    if (r->Cache)
        FsCacheClose(r->Cache);
    if (r->Private)
        FsCacheUnmapPrivate(r->Private);
    if (r->Genuine) {
        /* a genuine window of a rom file is not counted among the writable mappings of a host file. */
        ExFreePool(r);
        return;
    }
    if (r->Image)
        FsWbImageMapped(r->Volume, r->FileId, -1);
    FsWbMapped(r->Volume, r->FileId, -1);
    ExFreePool(r);
}

BOOLEAN IopIsMimeFs(PFILE_OBJECT file)
{
  return file && is_mimefs_device(file->DeviceObject);
}

NTSTATUS MimeFsDirectoryVolume(PFILE_OBJECT file, PULONG volume, PULONG64 host_handle)
{
    if (!IopIsMimeFs(file) || !file->FsContext)
        return STATUS_INVALID_DEVICE_REQUEST;
    MIMEFS_FCB *fcb = file->FsContext;
    if (fcb->Rom || fcb->EspNode || !fcb->Directory)
        return STATUS_INVALID_PARAMETER;
    if (host_handle) {
        NTSTATUS status = ensure_host(fcb, file);
        if (!NT_SUCCESS(status))
            return status;
    }
    *volume = fcb->Volume;
    if (host_handle)
        *host_handle = fcb->HostHandle;
    return STATUS_SUCCESS;
}

NTSTATUS MimeFsHostFile(PFILE_OBJECT file, PULONG64 host_handle)
{
  if (!IopIsMimeFs(file) || !file->FsContext)
    return STATUS_INVALID_DEVICE_REQUEST;

  MIMEFS_FCB *fcb = file->FsContext;

  if (fcb->Rom && !fcb->Directory) {
    *host_handle = ensure_genuine(fcb);
    return *host_handle ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  }
  if (fcb->Rom || fcb->EspNode || fcb->Directory || fcb->StatOnly)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = ensure_host(fcb, file);

  if (NT_SUCCESS(status))
    status = FsWbSync(&fcb->Wb);
  *host_handle = fcb->HostHandle;

  return status;
}

/* as long as the attribute cache would keep an answer of the host, see io/fsattr.c. */
#define OPEN_INFO_LIFE 5000000ll

/* a host handle for the file of a deferred open, by its name or its id: 0 when the file is gone. */
static ULONG64 open_deferred(MIMEFS_FCB *fcb, PFILE_OBJECT file, BOOLEAN by_id)
{
    MimeFsOpen *req = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MimeFsOpen), KI_TAG('N', 't', 'f', 's'));
    ULONG chars = file->FileName.Length / sizeof(WCHAR);
    if (!req || (!by_id && chars > RTL_NUMBER_OF(req->path))) {
        if (req)
            ExFreePool(req);
        return 0;
    }
    memset(req, 0, sizeof(*req));
    req->volume = fcb->Volume;
    req->flags = fcb->DeferredFlags;
    req->disposition = MIME_FS_DISP_OPEN;
    if (by_id) {
        req->flags |= MIME_FS_OPEN_BY_ID;
        memcpy(req->path, &fcb->FileId, sizeof(fcb->FileId));
        req->path_chars = sizeof(fcb->FileId) / sizeof(WCHAR);
    } else {
        memcpy(req->path, file->FileName.Buffer, chars * sizeof(WCHAR));
        req->path_chars = chars;
    }
    ULONG64 host = 0;
    if (HalHypercallUnlocked(MIME_HC_FS_OPEN, HalPhysicalOf(req), 0, 0, 0, 0, 0, nullptr) == MIME_HC_STATUS_OK) {
        host = req->handle_out;
        /* the name may be another file's by now: a rename or a delete since the open. */
        if (host && req->info_out.file_id != fcb->FileId) {
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
            host = 0;
        }
    }
    ExFreePool(req);
    return host;
}

/*
 * gives a deferred open its host handle, for anything but the attribute queries: by its name, else by its id when the
 * name has moved on. one host handle per file object at most.
 */
static NTSTATUS ensure_host(MIMEFS_FCB *fcb, PFILE_OBJECT file)
{
    if (!fcb || !fcb->Deferred || __atomic_load_n(&fcb->HostHandle, __ATOMIC_ACQUIRE))
        return STATUS_SUCCESS;
    ULONG64 host = open_deferred(fcb, file, FALSE);
    if (!host)
        host = open_deferred(fcb, file, TRUE);
    if (!host)
        return STATUS_FILE_DELETED;
    ULONG64 expected = 0;
    if (!__atomic_compare_exchange_n(&fcb->HostHandle, &expected, host, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
        return STATUS_SUCCESS;
    }
    fcb->OpenInfoWatched = FALSE;
    if (!fcb->Directory && !fcb->Link)
        FsWbOpen(&fcb->Wb, fcb->Volume, fcb->FileId, host, &file->FileName);
    return STATUS_SUCCESS;
}

/* the attributes of a deferred open, from its open while the name is unchanged, then by its name. */
static BOOLEAN query_deferred(MIMEFS_FCB *fcb, MimeFsInfo *info)
{
    PFILE_OBJECT file = fcb->OpenFile;
    if (fcb->OpenInfoWatched) {
        if ((LONGLONG)KeQueryInterruptTime() - fcb->OpenInfoTime <= OPEN_INFO_LIFE && !share_writers(fcb->Volume, fcb->FileId) &&
            FsAttrUnchanged(fcb->Volume, &file->FileName, fcb->OpenInfoToken)) {
            *info = fcb->OpenInfo;
            return TRUE;
        }
        fcb->OpenInfoWatched = FALSE;
    }
    /* buffered writes of other handles count, as they do for a query with a handle. */
    FsWbSyncPath(fcb->Volume, &file->FileName, fcb->Directory);
    BOOLEAN missing;
    if (FsAttrLookup(fcb->Volume, &file->FileName, &missing, nullptr, info, nullptr, nullptr))
        return !missing && info->file_id == fcb->FileId;
    ULONG chars = file->FileName.Length / sizeof(WCHAR);
    return stat_name(fcb->Volume, file->FileName.Buffer, chars, info) && info->file_id == fcb->FileId &&
           !(info->attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

static NTSTATUS query(MIMEFS_FCB *fcb, MimeFsInfo *info)
{
    if (fcb->Rom) {
        rom_info(fcb->Rom, info);
        return STATUS_SUCCESS;
    }
    if (fcb->EspNode) {
        esp_info(fcb->EspNode, info);
        return STATUS_SUCCESS;
    }
    if (fcb->StatOnly) {
        *info = fcb->OpenInfo;
        return STATUS_SUCCESS;
    }
    if (fcb->Deferred && !__atomic_load_n(&fcb->HostHandle, __ATOMIC_ACQUIRE)) {
        if (query_deferred(fcb, info))
            return STATUS_SUCCESS;
        NTSTATUS status = ensure_host(fcb, fcb->OpenFile);
        if (!NT_SUCCESS(status))
            return status;
    }
    /*
     * a handle that only reads, of a file nobody writes, in a watched directory, is answered from its open for a
     * while: every change the guest or a host program makes to the name is told to the attribute cache.
     */
    if (fcb->OpenInfoWatched) {
        if ((LONGLONG)KeQueryInterruptTime() - fcb->OpenInfoTime <= OPEN_INFO_LIFE && fcb->Cache &&
            !share_writers(fcb->Volume, fcb->FileId) && FsAttrUnchanged(fcb->Volume, &fcb->OpenFile->FileName, fcb->OpenInfoToken)) {
            *info = fcb->OpenInfo;
            if ((info->attributes & FILE_ATTRIBUTE_SPARSE_FILE) && !(info->attributes & FILE_ATTRIBUTE_DIRECTORY))
                info->allocation_size = compressed_size(fcb, info);
            return STATUS_SUCCESS;
        }
        fcb->OpenInfoWatched = FALSE;
    }
    /*
     * other handles flush their buffers for the file first; this one's is counted in. what it holds is taken before
     * the host answers, as the flusher may send it meanwhile and the host's size then is the one it had before.
     */
    FsWbSyncOthers(&fcb->Wb);
    ULONG64 pending = FsWbPendingEnd(&fcb->Wb);
    NTSTATUS status = host_status(HalHypercallUnlocked(MIME_HC_FS_QUERY, fcb->HostHandle, HalPhysicalOf(info), 0, 0, 0, 0, nullptr), FALSE);
    if (NT_SUCCESS(status) && pending > info->size) {
        info->size = pending;
        if (info->allocation_size < info->size)
            info->allocation_size = (info->size + 4095) & ~4095ull;
    }
    /* what a sparse file has allocated is what its data ranges cover, as ntfs counts it, not the host's blocks. */
    if (NT_SUCCESS(status) && (info->attributes & FILE_ATTRIBUTE_SPARSE_FILE) && !(info->attributes & FILE_ATTRIBUTE_DIRECTORY))
        info->allocation_size = compressed_size(fcb, info);
    return status;
}

#define KEY_POLICY_NTFS L"\\REGISTRY\\MACHINE\\SOFTWARE\\Policies\\Microsoft\\Windows\\FileSystems\\NTFS"
#define KEY_APP_MODEL_UNLOCK L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock"

/* a class of symbolic links the system follows: the policy decides when it has a say, else the file system key. */
static BOOLEAN symlink_class_enabled(PCWSTR value, BOOLEAN fallback)
{
    static PCWSTR keys[] = {KEY_POLICY_NTFS, KEY_FILE_SYSTEM};
    for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
        ULONG type, data, length = sizeof(data);
        if (NT_SUCCESS(CmQueryValueUnlessBusy(keys[i], value, &type, &data, &length)) && type == 4 /* REG_DWORD */ &&
            length >= sizeof(data))
            return data != 0;
    }
    return fallback;
}

/* with developer mode on a program may make symbolic links without the privilege to. */
static BOOLEAN developer_mode(void)
{
    ULONG type, data, length = sizeof(data);
    return NT_SUCCESS(CmQueryValueUnlessBusy(KEY_APP_MODEL_UNLOCK, L"AllowDevelopmentWithoutDevLicense", &type, &data,
                                             &length)) &&
           type == 4 && length >= sizeof(data) && data != 0;
}

static BOOLEAN names_start(const WCHAR *name, ULONG chars, PCWSTR prefix)
{
    ULONG n = (ULONG)wcslen(prefix);
    if (chars < n)
        return FALSE;
    for (ULONG i = 0; i < n; i++)
        if (fold(name[i]) != fold(prefix[i]))
            return FALSE;
    return TRUE;
}

#define LINK_NAME_LIMIT 1000

/*
 * a link was met on the way of an open. the file system answers with the whole name the open goes on with, in the file
 * object, and the object manager starts again at the root with it. an absolute target stands for itself and the rest of
 * the path follows it. a relative target is a path from the directory of the link, with . and .. taken out, on the device
 * of the volume, and a target that begins with a backslash is a path from the root of the volume.
 */
static NTSTATUS follow_link(MIMEFS_VOLUME *vol, PFILE_OBJECT file, const MimeFsOpen *req)
{
    ULONG tag = req->reparse_tag, sub_chars = req->reparse_substitute, prefix = req->reparse_prefix;
    const WCHAR *sub = req->path;
    ULONG name_chars = file->FileName.Length / sizeof(WCHAR);
    if (!sub_chars || prefix > name_chars || !prefix)
        return STATUS_OBJECT_PATH_NOT_FOUND;
    BOOLEAN relative = tag == IO_REPARSE_TAG_SYMLINK && (req->reparse_flags & SYMLINK_FLAG_RELATIVE);
    if (tag == IO_REPARSE_TAG_SYMLINK) {
        /* a link of a drive to a network path is another class of links than one to a drive. */
        BOOLEAN remote = !relative && (names_start(sub, sub_chars, L"\\??\\UNC\\") || names_start(sub, sub_chars, L"\\Device\\Mup"));
        if (remote ? !symlink_class_enabled(L"SymlinkLocalToRemoteEvaluation", TRUE)
                   : !symlink_class_enabled(L"SymlinkLocalToLocalEvaluation", TRUE))
            return STATUS_SYMLINK_CLASS_DISABLED;
    }
    const WCHAR *rest = file->FileName.Buffer + prefix;
    ULONG rest_chars = name_chars - prefix, n = 0;
    PWCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, (LINK_NAME_LIMIT + 2) * sizeof(WCHAR), KI_TAG('N', 't', 'f', 's'));
    if (!out)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!relative) {
        if (sub_chars + rest_chars >= LINK_NAME_LIMIT)
            goto too_long;
        memcpy(out, sub, sub_chars * sizeof(WCHAR));
        n = sub_chars;
        /* the target of a link to a root ends with the backslash that the rest begins with. */
        if (n && out[n - 1] == '\\' && rest_chars && rest[0] == '\\')
            n--;
    } else {
        struct {
            const WCHAR *Text;
            ULONG Chars;
        } parts[128];
        ULONG count = 0;
        /* the directory of the link, unless the target is a path from the root. */
        if (sub[0] != '\\') {
            ULONG at = 0, end = prefix;
            while (end && file->FileName.Buffer[end - 1] == '\\')
                end--;
            while (end && file->FileName.Buffer[end - 1] != '\\')
                end--;
            while (at < end && count < RTL_NUMBER_OF(parts)) {
                while (at < end && file->FileName.Buffer[at] == '\\')
                    at++;
                ULONG start = at;
                while (at < end && file->FileName.Buffer[at] != '\\')
                    at++;
                if (at > start) {
                    parts[count].Text = file->FileName.Buffer + start;
                    parts[count++].Chars = at - start;
                }
            }
        }
        ULONG at = 0;
        while (at < sub_chars) {
            while (at < sub_chars && sub[at] == '\\')
                at++;
            ULONG start = at;
            while (at < sub_chars && sub[at] != '\\')
                at++;
            ULONG length = at - start;
            if (!length || (length == 1 && sub[start] == '.'))
                continue;
            if (length == 2 && sub[start] == '.' && sub[start + 1] == '.') {
                if (count)
                    count--;
                continue;
            }
            if (count == RTL_NUMBER_OF(parts))
                goto too_long;
            parts[count].Text = sub + start;
            parts[count++].Chars = length;
        }
        n = MimeFsVolumeDeviceName(vol->HostVolume, out, LINK_NAME_LIMIT);
        for (ULONG i = 0; i < count; i++) {
            if (n + 1 + parts[i].Chars >= LINK_NAME_LIMIT)
                goto too_long;
            out[n++] = '\\';
            memcpy(out + n, parts[i].Text, parts[i].Chars * sizeof(WCHAR));
            n += parts[i].Chars;
        }
        if (!count)
            out[n++] = '\\';
        if (n + rest_chars >= LINK_NAME_LIMIT)
            goto too_long;
        /* the root has its backslash already. */
        if (!count && rest_chars && rest[0] == '\\')
            n--;
    }
    memcpy(out + n, rest, rest_chars * sizeof(WCHAR));
    n += rest_chars;
    out[n] = 0;
    PWCHAR old = file->FileName.Buffer;
    FsWbNameLock();
    file->FileName.Buffer = out;
    file->FileName.Length = (USHORT)(n * sizeof(WCHAR));
    file->FileName.MaximumLength = (USHORT)((LINK_NAME_LIMIT + 2) * sizeof(WCHAR));
    FsWbNameUnlock();
    if (old)
        ExFreePool(old);
    return STATUS_REPARSE;
too_long:
    ExFreePool(out);
    return STATUS_NAME_TOO_LONG;
}

static NTSTATUS NTAPI mimefs_create(PDEVICE_OBJECT device, PIRP irp)
{
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    PFILE_OBJECT file = stack->FileObject;
    ULONG options = stack->Parameters.Create.Options & 0x00FFFFFF;
    ULONG disposition = stack->Parameters.Create.Options >> 24;
    PIO_SECURITY_CONTEXT security = stack->Parameters.Create.SecurityContext;
    ACCESS_MASK access = security ? security->DesiredAccess : 0;
    /* user mode programs are held to file descriptors, the kernel and drivers are not. */
    BOOLEAN check = (stack->Flags & SL_FORCE_ACCESS_CHECK) && security && SeAccessCheckRequired();

    MimeFsOpen *req = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MimeFsOpen), KI_TAG('N', 't', 'f', 's'));
    if (!req)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    ULONG chars = file->FileName.Length / sizeof(WCHAR);
    /* an open by id names the file by its 8 or 16 byte id, with or without the backslash that follows the device. */
    BOOLEAN by_id = (options & FILE_OPEN_BY_FILE_ID) != 0;
    const WCHAR *name = file->FileName.Buffer;
    if (by_id) {
        if (chars && name[0] == '\\' && (chars == 5 || chars == 9)) {
            name++;
            chars--;
        }
        if (disposition != FILE_OPEN || (chars != 4 && chars != 8)) {
            ExFreePool(req);
            return complete(irp, STATUS_INVALID_PARAMETER, 0);
        }
    }
    if (vol->Gone) {
        ExFreePool(req);
        return complete(irp, STATUS_DEVICE_NOT_READY, 0);
    }
    if (vol->Control) {
        ExFreePool(req);
        if (chars)
            return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        if (disposition != FILE_OPEN && disposition != FILE_OPEN_IF)
            return complete(irp, STATUS_OBJECT_NAME_COLLISION, 0);
        file->FsContext = nullptr;
        return complete(irp, STATUS_SUCCESS, FILE_OPENED);
    }
    /* the volume itself, opened as \\.\C:, has no name under the device: it answers the ioctls of the drive. */
    if (!chars) {
        ExFreePool(req);
        if (disposition != FILE_OPEN && disposition != FILE_OPEN_IF)
            return complete(irp, STATUS_OBJECT_NAME_COLLISION, 0);
        file->FsContext = nullptr;
        return complete(irp, STATUS_SUCCESS, FILE_OPENED);
    }
    if (vol->Esp) {
      ExFreePool(req);
      if (by_id)
        return complete(irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);
      return create_esp(irp, file, access, options, disposition, security, check);
    }
    /* the parts under a disk, \Device\Harddisk0\Partition1, and \Device\Harddisk0\DR0, are the drive too. */
    if (vol->Raw && disposition == FILE_OPEN) {
        const WCHAR *rn = name;
        ULONG rc = chars;
        if (rc && rn[0] == L'\\') {
            rn++;
            rc--;
        }
        if ((rc >= 9 && !_wcsnicmp(rn, L"Partition", 9)) ||
            (rc >= 3 && !_wcsnicmp(rn, L"DR", 2))) {
            ExFreePool(req);
            file->FsContext = nullptr;
            return complete(irp, STATUS_SUCCESS, FILE_OPENED);
        }
    }
    if (chars > RTL_NUMBER_OF(req->path)) {
        ExFreePool(req);
        return complete(irp, STATUS_NAME_TOO_LONG, 0);
    }
    /* reject wildcards and the characters ntfs refuses. */
    for (ULONG i = 0; i < chars && !by_id; i++) {
        WCHAR c = file->FileName.Buffer[i];
        if (c == '*' || c == '?' || c == '<' || c == '>' || c == '|' || c == '"' || (c == ':' && i != 1)) {
            ExFreePool(req);
            return complete(irp, STATUS_OBJECT_NAME_INVALID, 0);
        }
    }
    if (vol->HostVolume == MIME_FS_VOLUME_SYSTEM && !by_id) {
        if (is_cm_journal_path(name, chars) &&
            (irp->RequestorMode != KernelMode ||
             !__atomic_load_n(&MimeFsAllowCmJournal, __ATOMIC_ACQUIRE))) {
          ExFreePool(req);
          BOOLEAN probe =
            disposition == FILE_OPEN || (stack->Flags & SL_OPEN_STAT_ONLY) != 0;
          return complete(
            irp, probe ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_ACCESS_DENIED,
            0);
        }
        const MimeRomEntry *rom = HalRomFind(file->FileName.Buffer, chars);
        if (!rom) {
          rom = vulkan_icd_dll_alias(file->FileName.Buffer, chars, nullptr);
        }
        if (rom && rom_allows_host_override(rom)) {
          MimeFsInfo host_info;
          BOOLEAN host =
            stat_name(vol->HostVolume, name, chars, &host_info) &&
            !(host_info.attributes & FILE_ATTRIBUTE_DIRECTORY);
          BOOLEAN replaces =
            disposition == FILE_CREATE ||
            disposition == FILE_SUPERSEDE ||
            disposition == FILE_OVERWRITE_IF;
          if (!(options & FILE_DIRECTORY_FILE) && (host || replaces))
            rom = nullptr;
        }
        if (rom) {
            ExFreePool(req);
            return create_rom(irp, file, rom, access, options, disposition, security, check);
        }
    }
    memcpy(req->path, name, chars * sizeof(WCHAR));
    req->path_chars = chars;
    req->volume = vol->HostVolume;
    req->flags = by_id ? MIME_FS_OPEN_BY_ID : 0;
    if (access & (FILE_READ_DATA | GENERIC_READ | GENERIC_ALL | MAXIMUM_ALLOWED | FILE_EXECUTE | GENERIC_EXECUTE))
        req->flags |= MIME_FS_OPEN_READ;
    if (access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL))
        req->flags |= MIME_FS_OPEN_WRITE;
    if (options & FILE_DIRECTORY_FILE)
        req->flags |= MIME_FS_OPEN_DIRECTORY;
    if (options & FILE_NON_DIRECTORY_FILE)
        req->flags |= MIME_FS_OPEN_NON_DIRECTORY;
    if (options & FILE_OPEN_REPARSE_POINT)
        req->flags |= MIME_FS_OPEN_REPARSE_POINT;
    if (check)
        req->flags |= MIME_FS_OPEN_WANT_SD;
    if ((req->flags & MIME_FS_OPEN_READ) && access_time_disabled())
        req->flags |= MIME_FS_OPEN_NO_ACCESS_TIME;
    /* a query by name only needs the attributes: the host answers without making a handle. */
    BOOLEAN stat_only = (stack->Flags & SL_OPEN_STAT_ONLY) != 0 && disposition == FILE_OPEN && !by_id &&
                        !(req->flags & MIME_FS_OPEN_WRITE) && !(file->Flags & FO_DELETE_ON_CLOSE);
    if (stat_only)
        req->flags |= MIME_FS_OPEN_STAT_ONLY;
    /*
     * a handle for the attributes alone, the way stat is made, is answered without a host handle. the host is asked
     * for one only when the handle needs it, which saves its open and its close.
     */
    BOOLEAN deferred = !stat_only && disposition == FILE_OPEN && !by_id &&
                       !(access & ~(ACCESS_MASK)(FILE_READ_ATTRIBUTES | SYNCHRONIZE)) && !(options & FILE_DELETE_ON_CLOSE) &&
                       !(file->Flags & FO_DELETE_ON_CLOSE);
    if (deferred)
        req->flags |= MIME_FS_OPEN_STAT_ONLY;
    ULONG host_disposition;
    switch (disposition) {
    case FILE_SUPERSEDE: host_disposition = MIME_FS_DISP_SUPERSEDE; break;
    case FILE_CREATE: host_disposition = MIME_FS_DISP_CREATE; break;
    case FILE_OPEN_IF: host_disposition = MIME_FS_DISP_OPEN_IF; break;
    case FILE_OVERWRITE: host_disposition = MIME_FS_DISP_OVERWRITE; break;
    case FILE_OVERWRITE_IF: host_disposition = MIME_FS_DISP_OVERWRITE_IF; break;
    default: host_disposition = MIME_FS_DISP_OPEN; break;
    }
    req->disposition = host_disposition;
    /*
     * a name asked about lately is answered from io/fsattr.c. otherwise the host is asked, and the answer is kept if
     * the directory is watched for host changes.
     */
    BOOLEAN keep = FALSE, info_watched = FALSE;
    LONG keep_token = 0, info_token = 0;
    ULONG64 hs;
    ACCESS_MASK granted = access;
    BOOLEAN checked = FALSE;
    /* read before the host is asked, so a descriptor stored meanwhile outdates what is kept of the answer. */
    ULONG64 sd_epoch = MimeFsSecurityEpoch();
    /* a plain open of a name known to be missing fails the same way, and its answer is kept when it is missing. */
    if (disposition == FILE_OPEN && !by_id) {
        BOOLEAN missing, path_missing = FALSE;
        MimeFsInfo known;
        MIMEFS_STORED stored;
        if (FsAttrLookup(vol->HostVolume, &file->FileName, &missing, &path_missing, &known, &stored, req->sd_data)) {
            if (missing) {
                ExFreePool(req);
                return complete(irp, host_status(MIME_HC_STATUS_NOT_FOUND, path_missing), 0);
            }
            /* an open of the wrong kind is the host's to refuse. a checked one needs the stored descriptors known too. */
            BOOLEAN kind = (known.attributes & FILE_ATTRIBUTE_DIRECTORY) ? !(options & FILE_NON_DIRECTORY_FILE)
                                                                         : !(options & FILE_DIRECTORY_FILE);
            if ((stat_only || deferred) && kind && (!check || stored.Status == MIME_HC_STATUS_OK)) {
                req->info_out = known;
                req->handle_out = 0;
                req->action_out = FILE_OPENED;
                req->sd_status = stored.Status;
                req->sd_length = stored.Length;
                req->sd_distance = stored.Distance;
                hs = MIME_HC_STATUS_OK;
                goto opened;
            }
            /* the answer of the host with what is stored replaces the one kept without it. */
            if (check && (stat_only || deferred) && kind)
                keep = FsAttrBegin(vol->HostVolume, &file->FileName, &keep_token);
        } else {
            keep = FsAttrBegin(vol->HostVolume, &file->FileName, &keep_token);
        }
    }
    /* buffered writes for this name are flushed before the host looks at its size, time, or truncates it. */
    if (!by_id)
        FsWbSyncPath(vol->HostVolume, &file->FileName, FALSE);
    /*
     * a file with a section in use is not truncated by an open, as it is not by a size change: a view would read
     * what is gone, and when the pages are the host's that is a fault the host cannot take. the file is first looked
     * up by name, without a handle, to identify it, and its cached pages are dropped before the host truncates it,
     * not after, or a read in between would take pages gone from the window. an open that empties an existing file
     * cannot be undone, so it is checked first: the host opens the name as is with a handle, which also returns the
     * descriptor, and the real open follows once the descriptor allows it.
     */
    if (disposition == FILE_SUPERSEDE || disposition == FILE_OVERWRITE || disposition == FILE_OVERWRITE_IF) {
        ULONG saved_flags = req->flags, saved_disposition = req->disposition;
        if (check)
            req->flags &= ~(ULONG)MIME_FS_OPEN_STAT_ONLY;
        else
            req->flags = MIME_FS_OPEN_STAT_ONLY;
        req->disposition = MIME_FS_DISP_OPEN;
        ULONG64 probe = HalHypercallUnlocked(MIME_HC_FS_OPEN, HalPhysicalOf(req), 0, 0, 0, 0, 0, nullptr);
        if (probe == MIME_HC_STATUS_REPARSE) {
            /* a link on the way: the open goes on with the name it gives, and the host has replaced the path. */
            ULONG tag = req->reparse_tag;
            NTSTATUS status = follow_link(vol, file, req);
            ExFreePool(req);
            return complete(irp, status, status == STATUS_REPARSE ? tag : 0);
        }
        ULONG64 id = req->info_out.file_id;
        if (probe == MIME_HC_STATUS_OK && check) {
            MIMEFS_STORED known = {req->sd_status, req->sd_length, req->sd_distance, req->sd_data};
            NTSTATUS allowed = MimeFsCheckOpen(vol->HostVolume, req->handle_out, &file->FileName,
                                               (req->info_out.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0, access, options,
                                               disposition, FALSE, &known, &granted);
            if (req->handle_out)
                HalHypercallUnlocked(MIME_HC_FS_CLOSE, req->handle_out, 0, 0, 0, 0, 0, nullptr);
            if (!NT_SUCCESS(allowed)) {
                ExFreePool(req);
                return complete(irp, allowed, 0);
            }
            checked = TRUE;
        } else if (probe == MIME_HC_STATUS_OK && req->handle_out) {
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, req->handle_out, 0, 0, 0, 0, 0, nullptr);
        }
        req->flags = saved_flags;
        req->disposition = saved_disposition;
        req->handle_out = 0;
        if (probe == MIME_HC_STATUS_OK && !(req->info_out.attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            /*
             * like ntfs, a hidden or system file is emptied only by an open that names it hidden or system too. a
             * name with a leading dot is hidden by the host's habit and not by an attribute, and is left out.
             */
            ULONG kept = req->info_out.attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
            ULONG leaf = chars;
            while (leaf && name[leaf - 1] != '\\')
                leaf--;
            if ((kept & ~(ULONG)stack->Parameters.Create.FileAttributes) && !(leaf < chars && name[leaf] == '.')) {
                ExFreePool(req);
                return complete(irp, STATUS_ACCESS_DENIED, 0);
            }
        }
        if (probe == MIME_HC_STATUS_OK) {
            if (!(req->info_out.attributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !share_would_allow(vol->HostVolume, id, share_bits(access, stack->Parameters.Create.ShareAccess))) {
                ExFreePool(req);
                return complete(irp, STATUS_SHARING_VIOLATION, 0);
            }
            if (FsWbIsMapped(vol->HostVolume, id)) {
                ExFreePool(req);
                return complete(irp, STATUS_USER_MAPPED_FILE, 0);
            }
            FsCacheInvalidate(vol->HostVolume, id);
        }
    }
    /* taken before the host looks, so a change made meanwhile is seen. */
    info_watched = !by_id && !stat_only && !(req->flags & MIME_FS_OPEN_WRITE) &&
                   FsAttrWatched(vol->HostVolume, &file->FileName, &info_token);
reopen:
    hs = HalHypercallUnlocked(MIME_HC_FS_OPEN, HalPhysicalOf(req), 0, 0, 0, 0, 0, nullptr);
opened:
    if (keep) {
        BOOLEAN found = hs == MIME_HC_STATUS_OK && !req->handle_out;
        BOOLEAN missing = hs == MIME_HC_STATUS_NOT_FOUND && req->action_out == 0;
        MIMEFS_STORED stored = {req->sd_status, req->sd_length, req->sd_distance, req->sd_data};
        FsAttrKeep(vol->HostVolume, &file->FileName, found ? ATTR_KEEP_FILE : missing ? ATTR_KEEP_MISSING : ATTR_KEEP_NOTHING,
                   &req->info_out, keep_token, (req->flags & MIME_FS_OPEN_WANT_SD) ? &stored : nullptr, sd_epoch);
        keep = FALSE;
    }
    if (hs == MIME_HC_STATUS_REPARSE) {
        ULONG tag = req->reparse_tag;
        NTSTATUS status = follow_link(vol, file, req);
        ExFreePool(req);
        return complete(irp, status, status == STATUS_REPARSE ? tag : 0);
    }
    if (hs != MIME_HC_STATUS_OK) {
        NTSTATUS status = host_status(hs, req->action_out == 1);
        ExFreePool(req);
        return complete(irp, status, 0);
    }
    /* a link opened as itself reads its target through the handle, so it gets one at once. */
    if (deferred && (req->flags & MIME_FS_OPEN_STAT_ONLY) && (req->info_out.attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        req->flags &= ~(ULONG)MIME_FS_OPEN_STAT_ONLY;
        deferred = FALSE;
        goto reopen;
    }
    ULONG64 host = req->handle_out;
    ULONG action = req->action_out;
    ULONG req_flags = req->flags;
    MimeFsInfo opened = req->info_out;
    BOOLEAN directory = (opened.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (by_id) {
        /* the file object takes the name the host found the id at. */
        ULONG found = req->path_chars;
        PWCHAR text = ExAllocatePool2(POOL_FLAG_NON_PAGED, (found + 1) * sizeof(WCHAR), KI_TAG('I', 'o', 'F', 'n'));
        if (!text) {
            if (host)
                HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
            ExFreePool(req);
            return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        }
        memcpy(text, req->path, found * sizeof(WCHAR));
        text[found] = 0;
        ExFreePool(file->FileName.Buffer);
        file->FileName.Buffer = text;
        file->FileName.Length = (USHORT)(found * sizeof(WCHAR));
        file->FileName.MaximumLength = (USHORT)((found + 1) * sizeof(WCHAR));
        chars = found;
    }

    if (check && (!checked || action == FILE_CREATED)) {
        MIMEFS_STORED known = {req->sd_status, req->sd_length, req->sd_distance, req->sd_data};
        NTSTATUS allowed = MimeFsCheckOpen(vol->HostVolume, host, &file->FileName, directory, access, options, disposition,
                                           action == FILE_CREATED, &known, &granted);
        if (allowed == STATUS_MORE_PROCESSING_REQUIRED && !host) {
            /* a query by name that needs the parent directory: reopen with a handle so the host can be asked more. */
            req->flags &= ~(ULONG)MIME_FS_OPEN_STAT_ONLY;
            goto reopen;
        }
        if (!NT_SUCCESS(allowed)) {
            /* a file created by a refused open is not left behind. */
            if (host && action == FILE_CREATED)
                HalHypercallUnlocked(MIME_HC_FS_DELETE, host, 1, 0, 0, 0, 0, nullptr);
            if (host)
                HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
            ExFreePool(req);
            return complete(irp, allowed, 0);
        }
        checked = TRUE;
    }
    ExFreePool(req);

    MIMEFS_FCB *fcb = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MIMEFS_FCB), KI_TAG('N', 't', 'f', 'c'));
    if (!fcb) {
        if (host)
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }
    if ((file->Flags & FO_DELETE_ON_CLOSE) && action == FILE_OPENED && !directory &&
        FsWbIsImageMapped(vol->HostVolume, opened.file_id)) {
        ExFreePool(fcb);
        if (host)
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
        return complete(irp, STATUS_CANNOT_DELETE, 0);
    }
    memset(fcb, 0, sizeof(*fcb));
    fcb->Volume = vol->HostVolume;
    fcb->FileId = opened.file_id;
    /* the other opens of the file have their say once the descriptor has had its own, as on windows. */
    /* a deferred open counts as a handle too: a file with a handle open is not replaced by a rename. */
    fcb->Deferred = deferred && !host;
    if ((host && !(req_flags & MIME_FS_OPEN_STAT_ONLY)) || fcb->Deferred) {
        NTSTATUS shared = share_open(fcb, share_bits(access, stack->Parameters.Create.ShareAccess));
        if (!NT_SUCCESS(shared)) {
            ExFreePool(fcb);
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
            return complete(irp, shared, 0);
        }
    }
    fcb->HostHandle = host;
    fcb->StatOnly = (req_flags & MIME_FS_OPEN_STAT_ONLY) != 0 && !fcb->Deferred;
    if (fcb->Deferred) {
        fcb->DeferredFlags = req_flags & ~(ULONG)(MIME_FS_OPEN_STAT_ONLY | MIME_FS_OPEN_WANT_SD);
        fcb->OpenFile = file;
        fcb->OpenInfoWatched = info_watched;
        fcb->OpenInfoToken = info_token;
        fcb->OpenInfoTime = (LONGLONG)KeQueryInterruptTime();
    }
    fcb->OpenInfo = opened;
    fcb->Directory = directory;
    fcb->Link = (opened.attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && host != 0;
    fcb->Access = granted;
    fcb->NoAccessTime = (req_flags & MIME_FS_OPEN_NO_ACCESS_TIME) != 0;
    fcb->Buffered = (req_flags & MIME_FS_OPEN_WRITE) && !(options & (FILE_WRITE_THROUGH | FILE_NO_INTERMEDIATE_BUFFERING));
    if (!fcb->Directory && !fcb->StatOnly && !fcb->Deferred && !fcb->Link)
        FsWbOpen(&fcb->Wb, vol->HostVolume, opened.file_id, host, &file->FileName);
    if (!fcb->Directory && opened.links > 1)
        FsWbNoteLinked(vol->HostVolume, opened.file_id);
    if (!fcb->Directory && !fcb->StatOnly && !fcb->Deferred && !fcb->Link) {
        if (req_flags & MIME_FS_OPEN_WRITE || action != FILE_OPENED)
            FsCacheInvalidate(fcb->Volume, fcb->FileId);
        else
            fcb->Cache = FsCacheOpen(fcb->Volume, &opened);
        if (fcb->Cache && !(granted & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA)) &&
            opened.links <= 1 && !(file->Flags & FO_DELETE_ON_CLOSE)) {
            fcb->OpenInfoWatched = info_watched;
            fcb->OpenInfoToken = info_token;
            fcb->OpenInfoTime = (LONGLONG)KeQueryInterruptTime();
            fcb->OpenFile = file;
        }
    }
    fcb->IsRoot = chars == 0 || (chars == 1 && file->FileName.Buffer[0] == '\\');
    fcb->DeleteOnClose = (file->Flags & FO_DELETE_ON_CLOSE) != 0;
    if (action == FILE_CREATED) {
        NTSTATUS status = MimeFsAssignNewFile(vol->HostVolume, host, &file->FileName, fcb->Directory,
                                              security ? security->SecurityDescriptor : nullptr, KeGetPreviousMode());
        if (!NT_SUCCESS(status)) {
            /* a file the creator may not create that way is not left behind. */
            HalHypercallUnlocked(MIME_HC_FS_DELETE, host, 1, 0, 0, 0, 0, nullptr);
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, host, 0, 0, 0, 0, 0, nullptr);
            FsCacheInvalidate(fcb->Volume, fcb->FileId);
            if (fcb->Cache)
                FsCacheClose(fcb->Cache);
            share_close(fcb);
            ExFreePool(fcb);
            return complete(irp, status, 0);
        }
        /* the attributes a new file is made with, which windows keeps with the archive one. */
        ULONG made = stack->Parameters.Create.FileAttributes &
                     (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY);
        MimeFsBasic *change = made ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change), KI_TAG('N', 't', 'f', 's')) : nullptr;
        if (change) {
            memset(change, 0, sizeof(*change));
            change->attributes = made | (fcb->Directory ? 0 : FILE_ATTRIBUTE_ARCHIVE);
            change->mask = MIME_FS_BASIC_READONLY;
            HalHypercallUnlocked(MIME_HC_FS_SET_BASIC, host, HalPhysicalOf(change), 0, 0, 0, 0, nullptr);
            ExFreePool(change);
        }
    } else if ((action == FILE_OVERWRITTEN || action == FILE_SUPERSEDED) && !fcb->Directory) {
        /*
         * measured on ntfs: an overwrite keeps the attributes the file had and adds those asked and the archive one.
         */
        ULONG asked = stack->Parameters.Create.FileAttributes &
                      (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY);
        add_attributes(file, fcb, asked | FILE_ATTRIBUTE_ARCHIVE);
    }
    if (fcb->Directory)
        file->Flags |= FO_DIRECTORY_FILE;
    file->FsContext = fcb;
    if (!fcb->Directory && fcb->FileId)
        sop_attach(file, fcb, fcb->Volume, fcb->FileId);
    if (checked) {
        /* the handle gets what the descriptor granted, and the file object agrees. */
        security->GrantedAccess = granted;
        security->Checked = TRUE;
        file->ReadAccess = (granted & (FILE_READ_DATA | FILE_EXECUTE)) != 0;
        file->WriteAccess = (granted & (FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
        file->DeleteAccess = (granted & DELETE) != 0;
        if (file->ReadAccess || file->WriteAccess || file->DeleteAccess) {
            ULONG share = stack->Parameters.Create.ShareAccess;
            file->SharedRead = (share & FILE_SHARE_READ) != 0;
            file->SharedWrite = (share & FILE_SHARE_WRITE) != 0;
            file->SharedDelete = (share & FILE_SHARE_DELETE) != 0;
        }
        else {
            file->SharedRead = FALSE;
            file->SharedWrite = FALSE;
            file->SharedDelete = FALSE;
        }
    }
    if (action == FILE_CREATED) {
        FsNotifyReport(vol->HostVolume, &file->FileName, FILE_ACTION_ADDED,
                       fcb->Directory ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME);
        usn_record(vol->HostVolume, fcb->FileId, &file->FileName,
                   0x80000100u,
                   fcb->Directory ? FILE_ATTRIBUTE_DIRECTORY
                                  : FILE_ATTRIBUTE_ARCHIVE);
    }
    else if (action == FILE_OVERWRITTEN || action == FILE_SUPERSEDED) {
        FsNotifyReport(vol->HostVolume, &file->FileName, FILE_ACTION_MODIFIED,
                       FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
        usn_record(vol->HostVolume, fcb->FileId, &file->FileName,
                   0x00000005u, FILE_ATTRIBUTE_ARCHIVE);
        SeForgetSigningLevel(fcb->FileId);
        purge_file_kernel_eas(file);
    }
    return complete(irp, STATUS_SUCCESS, action);
}

static NTSTATUS NTAPI mimefs_cleanup(PDEVICE_OBJECT device, PIRP irp)
{
    PFILE_OBJECT file = IoGetCurrentIrpStackLocation(irp)->FileObject;
    MIMEFS_FCB *fcb = file->FsContext;
    if (fcb && !fcb->Rom && !fcb->EspNode && fcb->Directory)
        FsNotifyCleanup(file);
    /* the last handle is closing: flush its buffer before anything can look at the file again. */
    if (fcb && !fcb->Rom && !fcb->EspNode && !fcb->Directory)
        FsWbClose(&fcb->Wb);
    if (fcb && fcb->Modified && !fcb->Rom && !fcb->EspNode && !fcb->Directory) {
        add_attributes(file, fcb, FILE_ATTRIBUTE_ARCHIVE);
        usn_record(fcb->Volume, fcb->FileId, &file->FileName,
                   0x80000001u, FILE_ATTRIBUTE_ARCHIVE);
    }
    /* and the open no longer stands in the way of others. */
    if (fcb && !fcb->Rom && !fcb->EspNode)
        share_close(fcb);
    return complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI mimefs_close(PDEVICE_OBJECT device, PIRP irp)
{
    PFILE_OBJECT file = IoGetCurrentIrpStackLocation(irp)->FileObject;
    MIMEFS_FCB *fcb = file->FsContext;
    if (fcb && (fcb->Rom || fcb->EspNode)) {
        if (fcb->Sop) {
            file->SectionObjectPointer = nullptr;
            sop_release(fcb->Sop);
            fcb->Sop = nullptr;
        }
        if (fcb->Genuine)
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, fcb->Genuine, 0, 0, 0, 0, 0, nullptr);
        ExFreePool(fcb);
        file->FsContext = nullptr;
    } else if (fcb) {
        if (fcb->Sop) {
            file->SectionObjectPointer = nullptr;
            sop_release(fcb->Sop);
            fcb->Sop = nullptr;
        }
        share_close(fcb);
        FsWbClose(&fcb->Wb);
        if (fcb->Cache)
            FsCacheClose(fcb->Cache);
        /* like ntfs, whose MmFlushImageSection fails while an image of the file is in use, a mapped image or a
           loaded driver outlives the delete asked of it: the file stays. */
        if (fcb->DeleteOnClose && !fcb->Directory && FsWbIsImageMapped(fcb->Volume, fcb->FileId))
            fcb->DeleteOnClose = FALSE;
        if (fcb->DeleteOnClose)
            FsCacheInvalidate(fcb->Volume, fcb->FileId);
        if (fcb->DeleteOnClose) {
            ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_DELETE, fcb->HostHandle, 1, 0, 0, 0, 0, nullptr);
            if (hs == MIME_HC_STATUS_OK) {
                FsNotifyReport(fcb->Volume, &file->FileName, FILE_ACTION_REMOVED,
                               fcb->Directory ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME);
                usn_record(fcb->Volume, fcb->FileId, &file->FileName,
                           0x80000200u,
                           fcb->Directory ? FILE_ATTRIBUTE_DIRECTORY
                                          : FILE_ATTRIBUTE_ARCHIVE);
                SeForgetSigningLevel(fcb->FileId);
            }
        }
        if (fcb->HostHandle)
            HalHypercallUnlocked(MIME_HC_FS_CLOSE, fcb->HostHandle, 0, 0, 0, 0, 0, nullptr);
        if (fcb->Batch)
            MmFreeContiguousPages(fcb->Batch, DIR_BATCH * sizeof(MimeFsDirEntry));
        ExFreePool(fcb);
        file->FsContext = nullptr;
    }
    return complete(irp, STATUS_SUCCESS, 0);
}

/* a read sets the access time of the file, at most once a second for a handle. */
static void touch_access(MIMEFS_FCB *fcb)
{
    if (fcb->NoAccessTime || !fcb->HostHandle)
        return;
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    if (fcb->LastTouch && now.QuadPart - fcb->LastTouch < 10000000)
        return;
    fcb->LastTouch = now.QuadPart;
    MimeFsBasic *touch = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*touch), KI_TAG('N', 't', 'f', 's'));
    if (!touch)
        return;
    memset(touch, 0, sizeof(*touch));
    touch->mask = MIME_FS_BASIC_TOUCH;
    HalHypercallUnlocked(MIME_HC_FS_SET_BASIC, fcb->HostHandle, HalPhysicalOf(touch), 0, 0, 0, 0, nullptr);
    ExFreePool(touch);
}

/* the offset of a write that goes to the end of the file, whatever that is when it happens. */
#define MIMEFS_WRITE_TO_END (~0ull)
/* the most one append puts in a single step. */
#define MIMEFS_APPEND_MAX (1024 * 1024)

/*
 * the host puts the data at the end of the file in one step, so writers that append never write over each other, and
 * says where it went. buffers held for the file go first, as the end they would move is not known yet.
 */
static NTSTATUS mimefs_append(PIRP irp, PIO_STACK_LOCATION stack, MIMEFS_FCB *fcb, const UCHAR *user, ULONG length)
{
    FsCacheInvalidate(fcb->Volume, fcb->FileId);
    NTSTATUS status = FsWbSync(&fcb->Wb);
    if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
    ULONG64 direct_pa = 0;
    BOOLEAN direct = physmap_ram_pa(user, length, &direct_pa);
    PUCHAR bounce = nullptr;
    ULONG bounce_cap = 0;
    BOOLEAN bounce_cached = FALSE;
    ULONG64 bounce_pa = 0;
    if (!direct) {
      ULONG want = length < MIMEFS_APPEND_MAX ? length : MIMEFS_APPEND_MAX;
      if (want > MIMEFS_CHUNK) {
        ULONG64 pa = MmAllocateContiguousNoZero(BYTES_TO_PAGES(want));
        if (pa) {
          bounce = HalPhysmap(pa);
          bounce_cap = (ULONG)(BYTES_TO_PAGES(want) << PAGE_SHIFT);
          bounce_pa = pa;
        }
      }
      if (!bounce) {
        bounce = mimefs_bounce_alloc(&bounce_cap, &bounce_cached);
        if (!bounce)
          return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        bounce_pa = HalPhysicalOf(bounce);
      }
    }
    ULONG done = 0;
    ULONG64 end = 0;
    ULONG step_max = direct ? MIMEFS_APPEND_MAX : bounce_cap;
    while (done < length) {
        ULONG n = length - done < step_max ? length - done : step_max;
        ULONG64 io_pa = direct ? direct_pa + done : bounce_pa;
        if (!direct)
            memcpy(bounce, user + done, n);
        ULONG64 start = 0;
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_APPEND, fcb->HostHandle, 0, io_pa, n, 0, 0, &start);
        if (hs != MIME_HC_STATUS_OK) {
            status = host_status(hs, FALSE);
            break;
        }
        done += n;
        end = start + n;
    }
    if (bounce)
        mimefs_bounce_free(bounce, bounce_cap, bounce_cached);
    if (done) {
        PFILE_OBJECT file = stack->FileObject;
        if (file->Flags & FO_SYNCHRONOUS_IO)
            file->CurrentByteOffset.QuadPart = (LONGLONG)end;
        purge_file_kernel_eas(file);
        FsNotifyReport(fcb->Volume, &file->FileName, FILE_ACTION_MODIFIED, FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
        usn_record(fcb->Volume, fcb->FileId, &file->FileName,
                   0x00000003u, FILE_ATTRIBUTE_ARCHIVE);
    }
    return complete(irp, status, done);
}

/* -------------------------------------------------- the first sectors of the drive */

/*
 * \\.\PhysicalDrive0 reads the sector table of the reference machine's disk: a protective mbr, as a gpt disk of the
 * uefi firmware has, and its header and partition table. the table is a windows 11 layout: recovery, efi system,
 * microsoft reserved and the windows partition, which is the volume of C:. the drive has no sectors of its own, so
 * they are made at each read from the size of the volume and the uuid of the machine.
 */
#define GPT_ENTRIES 128
#define GPT_AREA (GPT_ENTRIES * 128)
#define GPT_FIRST 34ull /* the header at 1 and the table at 2..33 come before the first usable sector. */

static const UCHAR gpt_recovery[16] = {0xA4, 0xBB, 0x94, 0xDE, 0xD1, 0x06, 0x40, 0x4D,
                                       0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC};
static const UCHAR gpt_esp[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                                  0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
static const UCHAR gpt_msr[16] = {0x16, 0xE3, 0xC9, 0xE3, 0x5C, 0x0B, 0xB8, 0x4D,
                                  0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE};
static const UCHAR gpt_basic[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                                    0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};

static ULONG gpt_crc(const UCHAR *data, ULONG length)
{
    ULONG crc = 0xFFFFFFFF;
    for (ULONG i = 0; i < length; i++) {
        crc ^= data[i];
        for (ULONG bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

static ULONG64 make_volume_serial64(ULONG serial)
{
  return ((ULONG64)(serial ^ 0x5A3C9E17u) << 32) | (ULONG64)serial;
}

static void put16(UCHAR *at, USHORT value)
{
  memcpy(at, &value, sizeof(value));
}

static void put32(UCHAR *at, ULONG value)
{
    memcpy(at, &value, sizeof(value));
}

static void put64(UCHAR *at, ULONG64 value)
{
    memcpy(at, &value, sizeof(value));
}

static const MimeBootDrive *vol_drive(const MIMEFS_VOLUME *vol);

void MimeGptPartGuid(const MimeBootDrive *drive, uint32_t part_index,
                     uint8_t out[16])
{
  const MimeBootDrive *d = drive ? drive : &HalBootInfo->drive;
  if (part_index == 4 && d && d->has_part_uuid) {
    memcpy(out, d->part_uuid, 16);
    return;
  }
  ULONG64 h1 =
    0xCBF29CE484222325ull ^ ((ULONG64)part_index * 0x9E3779B97F4A7C15ull);
  ULONG64 h2 = 0x84222325CBF29CE4ull ^ HalBootInfo->install_filetime;
  h1 ^= HalBootInfo->install_filetime;
  h2 ^= HalBootInfo->install_filetime * 0x100000001B3ull;
  if (d) {
    h2 ^= d->size_bytes * 0x9E3779B97F4A7C15ull;
    if (d->has_part_uuid) {
      for (ULONG i = 0; i < 16; i++) {
        h1 = (h1 ^ d->part_uuid[i]) * 0x100000001B3ull;
        h2 = (h2 ^ d->part_uuid[15 - i]) * 0x100000001B3ull;
      }
    }
    for (ULONG i = 0; i < sizeof(d->serial) && d->serial[i]; i++)
      h1 = (h1 ^ (UCHAR)d->serial[i]) * 0x100000001B3ull;
    for (ULONG i = 0; i < sizeof(d->model) && d->model[i]; i++)
      h2 = (h2 ^ (UCHAR)d->model[i]) * 0x100000001B3ull;
  }
  memcpy(out, &h1, 8);
  memcpy(out + 8, &h2, 8);
  out[6] = (UCHAR)((out[6] & 0x0Fu) | 0x40u);
  out[8] = (UCHAR)((out[8] & 0x3Fu) | 0x80u);
}

void MimeGptDiskGuid(const MimeBootDrive *drive, uint8_t out[16])
{
  MimeGptPartGuid(drive, 0, out);
}

static void gpt_guid(const MIMEFS_VOLUME *vol, UCHAR *out, UCHAR index)
{
  MimeGptPartGuid(vol_drive(vol), index, out);
}

static void gpt_entry(const MIMEFS_VOLUME *vol, UCHAR *entry, UCHAR index,
                      const UCHAR *type, ULONG64 first, ULONG64 last,
                      ULONG64 attributes, const WCHAR *name)
{
  memcpy(entry, type, 16);
  gpt_guid(vol, entry + 16, index);
  put64(entry + 32, first);
  put64(entry + 40, last);
  put64(entry + 48, attributes);
  for (ULONG i = 0; name[i] && i < 36; i++)
    entry[56 + i * 2] = (UCHAR)name[i];
}

static ULONGLONG drive_size_bytes(MIMEFS_VOLUME *vol, const MimeBootDrive *d);
static ULONG drive_sector_size(const MimeBootDrive *d);

static NTSTATUS disk_total_bytes(MIMEFS_VOLUME *vol, ULONGLONG *bytes)
{
  const MimeBootDrive *d = vol_drive(vol);
  ULONGLONG sz = drive_size_bytes(vol, d);
  if (!sz)
    return volume_bytes(vol, bytes);
  *bytes = sz;
  return STATUS_SUCCESS;
}

static void extra_drive_guid(const MIMEFS_VOLUME *vol, UCHAR out[16])
{
  ULONG number = vol->HostVolume - MIME_FS_VOLUME_DRIVE;
  WCHAR letter = (WCHAR)(L'A' + number);
  GUID g = {};
  MountVolumeGuid(letter, &g);
  memcpy(out, &g, 16);
}

static ULONG64 ntfs_mft_lcn(ULONG64 total_clusters)
{
  ULONG64 mft_lcn = total_clusters > 0x200000ull
    ? 786432ull
    : total_clusters / 4ull;
  if (mft_lcn < 4ull) {
    mft_lcn = 4ull;
  }
  return mft_lcn;
}

static ULONG64 ntfs_mft_valid_len(ULONG64 total_clusters, ULONG bpc)
{
  ULONG64 mft_valid = 256ull * 1024ull * 1024ull;
  ULONG64 cap = (total_clusters * bpc) / 16ull;
  if (mft_valid > cap) {
    mft_valid = cap & ~4095ull;
  }
  if (mft_valid < 16384ull) {
    mft_valid = 16384ull;
  }
  return mft_valid;
}

#define NTFS_UPCASE_LCN 6ull
#define NTFS_UPCASE_END (NTFS_UPCASE_LCN + 32ull)

static ULONG64 ntfs_mft_bitmap_bytes(ULONG64 mft_valid)
{
  return (mft_valid / 1024ull + 63ull) / 64ull * 8ull;
}

/* right before the mft, or on a tiny volume in the cluster after $MFTMirr. */
static ULONG64 ntfs_mft_bitmap_lcn(ULONG64 mft_lcn, ULONG64 mft_valid)
{
  ULONG64 clusters = (ntfs_mft_bitmap_bytes(mft_valid) + 4095ull) / 4096ull;
  return mft_lcn >= NTFS_UPCASE_END + clusters ? mft_lcn - clusters : 3ull;
}

typedef struct NTFS_GEOMETRY {
  ULONG64 StartLba;
  ULONG64 PartSectors;
  ULONG64 TotalSectors;
  ULONG64 TotalClusters;
  ULONG64 MftLcn;
  ULONG64 Mft2Lcn;
  ULONG64 MftValidLen;
} NTFS_GEOMETRY;

static void ntfs_geometry_from_sectors(
  ULONG64 start_lba, ULONG64 part_sectors, NTFS_GEOMETRY *out)
{
  ULONG64 total_sec = part_sectors > 1ull ? part_sectors - 1ull : 0ull;
  ULONG64 clusters = total_sec / 8ull;
  out->StartLba = start_lba;
  out->PartSectors = part_sectors;
  out->TotalSectors = total_sec;
  out->TotalClusters = clusters;
  out->MftLcn = ntfs_mft_lcn(clusters);
  out->Mft2Lcn = 2ull;
  out->MftValidLen = ntfs_mft_valid_len(clusters, 4096u);
}

static NTSTATUS ntfs_partition_geometry(
  MIMEFS_VOLUME *vol, NTFS_GEOMETRY *out)
{
  ULONGLONG bytes = 0;
  NTSTATUS st = disk_total_bytes(vol, &bytes);
  if (!NT_SUCCESS(st)) {
    return st;
  }
  ULONG64 total = bytes / 512ull;
  ULONG64 last = total > GPT_FIRST + 1ull
    ? total - GPT_FIRST
    : GPT_FIRST + 1ull;
  ULONG64 start = vol->HostVolume >= MIME_FS_VOLUME_DRIVE ? 2048ull : 411648ull;
  ULONG64 sectors = last > start ? last - start + 1ull : 0ull;
  ntfs_geometry_from_sectors(start, sectors, out);
  return STATUS_SUCCESS;
}

static ULONG ntfs_signed_bytes(ULONG64 v)
{
  ULONG n = 1;
  while (n < 8u && (v >> (n * 8u - 1u)) != 0ull) {
    n++;
  }
  return n;
}

static ULONG ntfs_add_res_attr(
  UCHAR *rec, ULONG pos, ULONG type, USHORT attr_id, UCHAR indexed,
  const WCHAR *name, ULONG name_chars, const void *val, ULONG val_len)
{
  ULONG name_bytes = name_chars * 2u;
  ULONG val_off = 24u + name_bytes;
  ULONG total = (val_off + val_len + 7u) & ~7u;
  UCHAR *a = rec + pos;
  put32(a + 0, type);
  put32(a + 4, total);
  a[8] = 0;
  a[9] = (UCHAR)name_chars;
  put16(a + 10, 24u);
  put16(a + 12, 0u);
  put16(a + 14, attr_id);
  put32(a + 16, val_len);
  put16(a + 20, (USHORT)val_off);
  a[22] = indexed;
  a[23] = 0;
  if (name_chars) {
    memcpy(a + 24, name, name_bytes);
  }
  if (val_len) {
    memcpy(a + val_off, val, val_len);
  }
  return pos + total;
}

static ULONG ntfs_add_nonres_attr(
  UCHAR *rec, ULONG pos, ULONG type, USHORT attr_id, ULONG64 start_lcn,
  ULONG64 clusters, ULONG64 real_size)
{
  if (!clusters) {
    clusters = 1ull;
  }
  ULONG len_n = ntfs_signed_bytes(clusters);
  ULONG off_n = ntfs_signed_bytes(start_lcn);
  ULONG run_bytes = 1u + len_n + off_n + 1u;
  ULONG total = (64u + run_bytes + 7u) & ~7u;
  UCHAR *a = rec + pos;
  put32(a + 0, type);
  put32(a + 4, total);
  a[8] = 1u;
  a[9] = 0u;
  put16(a + 10, 64u);
  put16(a + 12, 0u);
  put16(a + 14, attr_id);
  put64(a + 16, 0ull);
  put64(a + 24, clusters - 1ull);
  put16(a + 32, 64u);
  put16(a + 34, 0u);
  put32(a + 36, 0u);
  put64(a + 40, clusters * 4096ull);
  put64(a + 48, real_size);
  put64(a + 56, real_size);
  UCHAR *r = a + 64;
  *r++ = (UCHAR)((off_n << 4) | len_n);
  for (ULONG i = 0; i < len_n; i++) {
    *r++ = (UCHAR)((clusters >> (i * 8u)) & 0xFFu);
  }
  for (ULONG i = 0; i < off_n; i++) {
    *r++ = (UCHAR)((start_lcn >> (i * 8u)) & 0xFFu);
  }
  *r = 0;
  return pos + total;
}

static void fill_ntfs_mft_record(
  UCHAR rec[1024], ULONG index, const MIMEFS_VOLUME *vol,
  ULONG64 total_clusters, ULONG64 mft_lcn, ULONG64 mft_valid)
{
  static const PCWSTR names[12] = {
    L"$MFT", L"$MFTMirr", L"$LogFile", L"$Volume",
    L"$AttrDef", L".", L"$Bitmap", L"$Boot",
    L"$BadClus", L"$Secure", L"$UpCase", L"$Extend",
  };
  memset(rec, 0, 1024);
  BOOLEAN is_dir = (index == 5u || index == 11u);
  USHORT seq = index == 5u || index >= 12u ? (USHORT)index : 1u;
  USHORT links = index < 12u ? 1u : 0u;
  USHORT flags = is_dir ? 0x0003u : 0x0001u;
  ULONG64 vol_time = HalBootInfo && HalBootInfo->install_filetime
    ? HalBootInfo->install_filetime
    : KeBootFiletime;

  memcpy(rec + 0, "FILE", 4);
  put16(rec + 4, 0x0030u);
  put16(rec + 6, 3u);
  put64(rec + 8, 0x0000000000100000ull + (ULONG64)index * 0x100ull);
  put16(rec + 16, seq);
  put16(rec + 18, links);
  put16(rec + 20, 0x0038u);
  put16(rec + 22, flags);
  put32(rec + 28, 1024u);
  put64(rec + 32, 0ull);
  put16(rec + 42, 0u);
  put32(rec + 44, index);

  ULONG pos = 0x38u;
  USHORT attr_id = 0;

  UCHAR si[72] = {};
  put64(si + 0, vol_time);
  put64(si + 8, vol_time);
  put64(si + 16, vol_time);
  put64(si + 24, vol_time);
  put32(si + 32, 0x0006u);
  put32(si + 52, 0x0100u);
  pos = ntfs_add_res_attr(
    rec, pos, 0x10u, attr_id++, 0, nullptr, 0, si, sizeof(si));

  ULONG64 data_lcn = 0;
  ULONG64 data_clusters = 0;
  ULONG64 real_size = 0;
  ULONG64 alloc_size = 0;
  BOOLEAN nonres = FALSE;
  ULONG64 mft_clusters = mft_valid / 4096ull;
  if (mft_clusters < 4ull) {
    mft_clusters = 4ull;
  }
  ULONG64 log_clusters = 16384ull;
  if (total_clusters > 32ull && log_clusters > total_clusters / 16ull) {
    log_clusters = total_clusters / 16ull;
  }
  if (log_clusters < 4ull) {
    log_clusters = 4ull;
  }

  switch (index) {
    case 0u:
      nonres = TRUE;
      data_lcn = mft_lcn;
      data_clusters = mft_clusters;
      real_size = mft_clusters * 4096ull;
      alloc_size = real_size;
      break;
    case 1u:
      nonres = TRUE;
      data_lcn = 2ull;
      data_clusters = 1ull;
      real_size = 4096ull;
      alloc_size = 4096ull;
      break;
    case 2u:
      nonres = TRUE;
      data_lcn = mft_lcn + mft_clusters;
      if (total_clusters > log_clusters &&
          data_lcn + log_clusters > total_clusters) {
        data_lcn = total_clusters - log_clusters;
      }
      data_clusters = log_clusters;
      real_size = log_clusters * 4096ull;
      alloc_size = real_size;
      break;
    case 4u:
      nonres = TRUE;
      data_lcn = 4ull;
      data_clusters = 1ull;
      real_size = 2560ull;
      alloc_size = 4096ull;
      break;
    case 6u: {
      nonres = TRUE;
      real_size = (total_clusters + 7ull) / 8ull;
      if (!real_size) {
        real_size = 4096ull;
      }
      data_clusters = (real_size + 4095ull) / 4096ull;
      alloc_size = data_clusters * 4096ull;
      data_lcn = mft_lcn + mft_clusters + log_clusters;
      if (total_clusters > data_clusters &&
          data_lcn + data_clusters > total_clusters) {
        data_lcn = total_clusters - data_clusters;
      }
      break;
    }
    case 7u:
      nonres = TRUE;
      data_lcn = 0ull;
      data_clusters = 2ull;
      real_size = 8192ull;
      alloc_size = 8192ull;
      break;
    case 10u:
      nonres = TRUE;
      data_lcn = NTFS_UPCASE_LCN;
      data_clusters = NTFS_UPCASE_END - NTFS_UPCASE_LCN;
      real_size = 131072ull;
      alloc_size = 131072ull;
      break;
    default:
      break;
  }

  if (index < 12u) {
    PCWSTR nm = names[index];
    ULONG nchars = (ULONG)wcslen(nm);
    UCHAR fn[96] = {};
    put64(fn + 0, (5ull << 48) | 5ull);
    put64(fn + 8, vol_time);
    put64(fn + 16, vol_time);
    put64(fn + 24, vol_time);
    put64(fn + 32, vol_time);
    put64(fn + 40, alloc_size);
    put64(fn + 48, real_size);
    put32(fn + 56, is_dir ? (0x10000000u | 0x0006u) : 0x0006u);
    fn[64] = (UCHAR)nchars;
    fn[65] = 3u;
    memcpy(fn + 66, nm, nchars * 2u);
    pos = ntfs_add_res_attr(
      rec, pos, 0x30u, attr_id++, 1u, nullptr, 0, fn, 66u + nchars * 2u);
  }

  if (index == 3u) {
    ULONG64 ser64 = vol->VolumeSerial64
      ? vol->VolumeSerial64
      : make_volume_serial64(vol->Serial);
    UCHAR oid[16] = {};
    put64(oid + 0, ser64);
    put64(oid + 8, ser64 ^ 0x4E544653564F4C33ull);
    pos = ntfs_add_res_attr(
      rec, pos, 0x40u, attr_id++, 0, nullptr, 0, oid, sizeof(oid));

    ULONG lchars = (ULONG)wcslen(vol->Label);
    if (lchars > 32u) {
      lchars = 32u;
    }
    pos = ntfs_add_res_attr(
      rec, pos, 0x60u, attr_id++, 0, nullptr, 0, vol->Label, lchars * 2u);

    UCHAR vinfo[12] = {};
    vinfo[8] = 3u;
    vinfo[9] = 1u;
    pos = ntfs_add_res_attr(
      rec, pos, 0x70u, attr_id++, 0, nullptr, 0, vinfo, sizeof(vinfo));

    pos = ntfs_add_res_attr(
      rec, pos, 0x80u, attr_id++, 0, nullptr, 0, nullptr, 0);
  }
  else if (is_dir) {
    static const WCHAR i30[4] = {L'$', L'I', L'3', L'0'};
    UCHAR ir[48] = {};
    put32(ir + 0, 0x30u);
    put32(ir + 4, 1u);
    put32(ir + 8, 4096u);
    ir[12] = 1u;
    put32(ir + 16, 16u);
    put32(ir + 20, 32u);
    put32(ir + 24, 32u);
    put16(ir + 40, 16u);
    put32(ir + 44, 2u);
    pos = ntfs_add_res_attr(
      rec, pos, 0x90u, attr_id++, 0, i30, 4u, ir, sizeof(ir));
  }
  else if (nonres) {
    pos = ntfs_add_nonres_attr(
      rec, pos, 0x80u, attr_id++, data_lcn, data_clusters, real_size);
    if (index == 0u) {
      ULONG64 bytes = ntfs_mft_bitmap_bytes(mft_valid);
      pos = ntfs_add_nonres_attr(
        rec, pos, 0xB0u, attr_id++, ntfs_mft_bitmap_lcn(mft_lcn, mft_valid),
        (bytes + 4095ull) / 4096ull, bytes);
    }
  }
  else {
    pos = ntfs_add_res_attr(
      rec, pos, 0x80u, attr_id++, 0, nullptr, 0, nullptr, 0);
  }

  put32(rec + pos, 0xFFFFFFFFu);
  put32(rec + 24, pos + 8u);
  put16(rec + 40, attr_id);

  USHORT usn = (USHORT)(1u + index);
  put16(rec + 0x30, usn);
  rec[0x32] = rec[510];
  rec[0x33] = rec[511];
  rec[0x34] = rec[1022];
  rec[0x35] = rec[1023];
  put16(rec + 510, usn);
  put16(rec + 1022, usn);
}

/* the records fill_ntfs_mft_record makes, all of them in use. */
#define NTFS_MFT_RECORDS 16u

static void overlay_ntfs_mft(
  PUCHAR out, ULONG64 disk_offset, ULONG length, ULONG64 base_off,
  ULONG rec_count, const MIMEFS_VOLUME *vol, ULONG64 total_clusters,
  ULONG64 mft_lcn, ULONG64 mft_valid)
{
  ULONG64 region_end = base_off + (ULONG64)rec_count * 1024ull;
  if (disk_offset + length <= base_off || disk_offset >= region_end) {
    return;
  }
  ULONG64 start = disk_offset > base_off ? disk_offset : base_off;
  ULONG64 end = disk_offset + length < region_end
    ? disk_offset + length
    : region_end;
  ULONG first = (ULONG)((start - base_off) / 1024ull);
  ULONG last_rec = (ULONG)((end - 1ull - base_off) / 1024ull);
  UCHAR rec[1024];
  for (ULONG idx = first; idx <= last_rec && idx < rec_count; idx++) {
    fill_ntfs_mft_record(rec, idx, vol, total_clusters, mft_lcn, mft_valid);
    ULONG64 rfrom = base_off + (ULONG64)idx * 1024ull;
    ULONG64 rto = rfrom + 1024ull;
    ULONG64 cs = start > rfrom ? start : rfrom;
    ULONG64 ce = end < rto ? end : rto;
    memcpy(out + (cs - disk_offset), rec + (cs - rfrom), (SIZE_T)(ce - cs));
  }
}

static void fill_ntfs_vbr(UCHAR vbr[512], ULONG64 part_start,
                          ULONG64 part_sectors, ULONG64 serial64)
{
  memset(vbr, 0, 512);
  vbr[0] = 0xEB;
  vbr[1] = 0x52;
  vbr[2] = 0x90;
  memcpy(vbr + 3, "NTFS    ", 8);
  put16(vbr + 0x0B, 512u);
  vbr[0x0D] = 8u;
  vbr[0x15] = 0xF8u;
  put16(vbr + 0x18, 63u);
  put16(vbr + 0x1A, 255u);
  put32(vbr + 0x1C, part_start > 0xFFFFFFFFull ? 0xFFFFFFFFu : (ULONG)part_start);
  vbr[0x24] = 0x80u;
  vbr[0x26] = 0x80u;
  NTFS_GEOMETRY geo;
  ntfs_geometry_from_sectors(part_start, part_sectors, &geo);
  put64(vbr + 0x28, geo.TotalSectors);
  put64(vbr + 0x30, geo.MftLcn);
  put64(vbr + 0x38, geo.Mft2Lcn);
  vbr[0x40] = 0xF6u;
  vbr[0x44] = 1u;
  put64(vbr + 0x48, serial64);
  vbr[510] = 0x55;
  vbr[511] = 0xAA;
}

static void fill_fat32_vbr(UCHAR vbr[512], ULONG64 part_start,
                           ULONG64 part_sectors, ULONG serial32)
{
  memset(vbr, 0, 512);
  vbr[0] = 0xEB;
  vbr[1] = 0x58;
  vbr[2] = 0x90;
  memcpy(vbr + 3, "MSDOS5.0", 8);
  put16(vbr + 0x0B, 512u);
  vbr[0x0D] = 2u;
  put16(vbr + 0x0E, 32u);
  vbr[0x10] = 2u;
  vbr[0x15] = 0xF8u;
  put16(vbr + 0x18, 63u);
  put16(vbr + 0x1A, 255u);
  put32(vbr + 0x1C, (ULONG)part_start);
  put32(vbr + 0x20, (ULONG)part_sectors);
  ULONG fat_sectors = (ULONG)(((part_sectors / 2ull) * 4ull + 511ull) / 512ull);
  put32(vbr + 0x24, fat_sectors);
  put32(vbr + 0x2C, 2u);
  put16(vbr + 0x30, 1u);
  put16(vbr + 0x32, 6u);
  vbr[0x40] = 0x80u;
  vbr[0x42] = 0x29u;
  put32(vbr + 0x43, serial32);
  memcpy(vbr + 0x47, "SYSTEM     ", 11);
  memcpy(vbr + 0x52, "FAT32   ", 8);
  vbr[510] = 0x55;
  vbr[511] = 0xAA;
}

static NTSTATUS disk_read(PIRP irp, PIO_STACK_LOCATION stack,
                          MIMEFS_VOLUME *vol, BOOLEAN volume_view)
{
  ULONG length = stack->Parameters.Read.Length;
  ULONG64 offset = (ULONG64)stack->Parameters.Read.ByteOffset.QuadPart;
  ULONGLONG bytes = 0;
  NTSTATUS status = disk_total_bytes(vol, &bytes);
  if (!NT_SUCCESS(status))
    return complete(irp, status, 0);

  ULONG64 total = bytes / 512ull;
  ULONG64 last = total > GPT_FIRST + 1ull
    ? total - GPT_FIRST
    : GPT_FIRST + 1ull;
  ULONG64 view_lba = 0;
  ULONGLONG view_bytes = bytes;
  if (volume_view) {
    if (vol->Esp) {
      view_lba = 208896ull;
      view_bytes = (395263ull - 208896ull + 1ull) * 512ull;
    }
    else if (vol->HostVolume >= MIME_FS_VOLUME_DRIVE) {
      view_lba = 2048ull;
      view_bytes = last >= 2048ull ? (last - 2048ull + 1ull) * 512ull : 0ull;
    }
    else {
      view_lba = 411648ull;
      view_bytes = last >= 411648ull ? (last - 411648ull + 1ull) * 512ull : 0ull;
    }
  }
  if (offset >= view_bytes)
    return complete(irp, STATUS_END_OF_FILE, 0);
  if (length > view_bytes - offset)
    length = (ULONG)(view_bytes - offset);
  if (!length)
    return complete(irp, STATUS_SUCCESS, 0);
  ULONG64 disk_offset = view_lba * 512ull + offset;

  ULONG area_size = 512 + 512 + 512 + 512 + 512 + GPT_AREA;
  UCHAR *area = ExAllocatePool2(POOL_FLAG_NON_PAGED, area_size,
                                KI_TAG('D', 's', 'k', 'S'));
  if (!area)
    return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
  UCHAR *mbr = area;
  UCHAR *header = area + 512;
  UCHAR *backup = area + 1024;
  UCHAR *ntfs_vbr = area + 1536;
  UCHAR *fat32_vbr = area + 2048;
  UCHAR *entries = area + 2560;
  memset(area, 0, area_size);

  /* protective mbr covers the disk with a single type 0xee partition. */
  UCHAR *entry = mbr + 446;
  entry[1] = 0x00;
  entry[2] = 0x02;
  entry[3] = 0x00;
  entry[4] = 0xEE;
  entry[5] = 0xFF;
  entry[6] = 0xFF;
  entry[7] = 0xFF;
  put32(entry + 8, 1);
  put32(entry + 12,
        total - 1 > 0xFFFFFFFFull ? 0xFFFFFFFFu : (ULONG)(total - 1));
  mbr[510] = 0x55;
  mbr[511] = 0xAA;

  ULONG64 ntfs_start = 0;
  ULONG64 ntfs_sectors = 0;
  BOOLEAN has_esp = FALSE;
  ULONG64 serial64 = vol->VolumeSerial64 ? vol->VolumeSerial64
                                         : make_volume_serial64(vol->Serial);
  if (vol->HostVolume >= MIME_FS_VOLUME_DRIVE) {
    if (last > 2048ull) {
      gpt_entry(vol, entries + 0 * 128, 1, gpt_basic, 2048ull, last, 0,
                L"Basic data partition");
      extra_drive_guid(vol, entries + 16);
      ntfs_start = 2048ull;
      ntfs_sectors = last - 2048ull + 1ull;
      fill_ntfs_vbr(ntfs_vbr, ntfs_start, ntfs_sectors, serial64);
    }
  }
  else {
    gpt_entry(vol, entries + 0 * 128, 1, gpt_recovery, 2048ull, 208895ull,
              0x8000000000000001ull, L"Recovery");
    gpt_entry(vol, entries + 1 * 128, 2, gpt_esp, 208896ull, 395263ull, 0,
              L"EFI system partition");
    gpt_entry(vol, entries + 2 * 128, 3, gpt_msr, 395264ull, 411647ull,
              0x8000000000000000ull, L"Microsoft reserved partition");
    ULONG esp_serial = vol->Esp ? vol->Serial : (vol->Serial ^ 0x45535032u);
    fill_fat32_vbr(fat32_vbr, 208896ull, 395263ull - 208896ull + 1ull,
                   esp_serial);
    has_esp = TRUE;
    if (last > 411648ull) {
      gpt_entry(vol, entries + 3 * 128, 4, gpt_basic, 411648ull, last, 0,
                L"Basic data partition");
      ntfs_start = 411648ull;
      ntfs_sectors = last - 411648ull + 1ull;
      fill_ntfs_vbr(ntfs_vbr, ntfs_start, ntfs_sectors, serial64);
    }
  }

  memcpy(header, "EFI PART", 8);
  put32(header + 8, 0x00010000);
  put32(header + 12, 92);
  put32(header + 20, 0);
  put64(header + 24, 1);
  put64(header + 32, (ULONG64)(total - 1));
  put64(header + 40, GPT_FIRST);
  put64(header + 48, last);
  gpt_guid(vol, header + 56, 0);
  put64(header + 72, 2);
  put32(header + 80, GPT_ENTRIES);
  put32(header + 84, 128);
  put32(header + 88, gpt_crc(entries, GPT_AREA));
  put32(header + 16, gpt_crc(header, 92));

  memcpy(backup, header, 512);
  put32(backup + 16, 0);
  put64(backup + 24, total - 1);
  put64(backup + 32, 1);
  put64(backup + 72, total >= 67 ? total - 33 : 2);
  put32(backup + 16, gpt_crc(backup, 92));

  static const UCHAR mft_bitmap[NTFS_MFT_RECORDS / 8u] = {0xFF, 0xFF};
  NTFS_GEOMETRY geo = {};
  ULONG64 mft_bitmap_at = 0;
  if (ntfs_sectors > 1ull) {
    ntfs_geometry_from_sectors(ntfs_start, ntfs_sectors, &geo);
    mft_bitmap_at = geo.StartLba * 512ull +
      ntfs_mft_bitmap_lcn(geo.MftLcn, geo.MftValidLen) * 4096ull;
  }

  struct {
    ULONG64 At;
    ULONG Length;
    const UCHAR *Data;
  } parts[10] = {
    {0, 512, mbr},
    {512, 512, header},
    {1024, GPT_AREA, entries},
    {has_esp ? 208896ull * 512ull : 0, has_esp ? 512u : 0u, fat32_vbr},
    {has_esp ? (208896ull + 6ull) * 512ull : 0, has_esp ? 512u : 0u, fat32_vbr},
    {ntfs_sectors ? ntfs_start * 512ull : 0, ntfs_sectors ? 512u : 0u, ntfs_vbr},
    {ntfs_sectors > 1ull ? (ntfs_start + ntfs_sectors - 1ull) * 512ull : 0,
     ntfs_sectors > 1ull ? 512u : 0u, ntfs_vbr},
    {total >= 67 ? (total - 33) * 512 : 0, total >= 67 ? GPT_AREA : 0, entries},
    {total >= 67 ? (total - 1) * 512 : 0, total >= 67 ? 512 : 0, backup},
    {mft_bitmap_at, mft_bitmap_at ? (ULONG)sizeof(mft_bitmap) : 0u, mft_bitmap},
  };
  PUCHAR out = irp->UserBuffer;
  memset(out, 0, length);
  for (ULONG i = 0; i < RTL_NUMBER_OF(parts); i++) {
    if (!parts[i].Length)
      continue;
    ULONG64 from = parts[i].At, to = parts[i].At + parts[i].Length;
    if (disk_offset + length <= from || disk_offset >= to)
      continue;
    ULONG64 start = disk_offset > from ? disk_offset : from;
    ULONG64 end = disk_offset + length < to ? disk_offset + length : to;
    memcpy(out + (start - disk_offset), parts[i].Data + (start - from),
           (SIZE_T)(end - start));
  }
  if (ntfs_sectors > 1ull) {
    ULONG64 part_off = geo.StartLba * 512ull;
    overlay_ntfs_mft(
      out, disk_offset, length, part_off + geo.MftLcn * 4096ull,
      NTFS_MFT_RECORDS, vol,
      geo.TotalClusters, geo.MftLcn, geo.MftValidLen);
    overlay_ntfs_mft(
      out, disk_offset, length, part_off + geo.Mft2Lcn * 4096ull, 4u, vol,
      geo.TotalClusters, geo.MftLcn, geo.MftValidLen);
  }
  ExFreePool(area);
  return complete(irp, STATUS_SUCCESS, length);
}

static NTSTATUS NTAPI read_write(PDEVICE_OBJECT device, PIRP irp);

/* a file with a section that copies it is read and written with what the views of the section hold, see mm/section.c. */
static NTSTATUS NTAPI mimefs_read_write(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_FCB *fcb = stack->FileObject->FsContext;
    if (!__atomic_load_n(&MmWriteBackSections, __ATOMIC_ACQUIRE) || !fcb || fcb->Rom || fcb->EspNode || fcb->Directory || fcb->Link)
        return read_write(device, irp);
    /* the request is gone once it is completed. */
    BOOLEAN write = stack->MajorFunction == IRP_MJ_WRITE;
    ULONG volume = fcb->Volume, length = stack->Parameters.Read.Length;
    ULONG64 file_id = fcb->FileId, offset = (ULONG64)stack->Parameters.Read.ByteOffset.QuadPart;
    const void *data = irp->UserBuffer;
    BOOLEAN placed = length && offset != MIMEFS_WRITE_TO_END;
    if (placed)
        MmSyncMappedFile(volume, file_id, offset, length);
    NTSTATUS status = read_write(device, irp);
    if (placed && write && status == STATUS_SUCCESS)
        MmMappedFileWritten(volume, file_id, offset, data, length);
    return status;
}

static NTSTATUS NTAPI read_write(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_FCB *fcb = stack->FileObject->FsContext;
    BOOLEAN write = stack->MajorFunction == IRP_MJ_WRITE;
    if (!fcb) {
        MIMEFS_VOLUME *raw = device->DeviceExtension;
        if (raw->Control)
            return complete(irp, STATUS_INVALID_HANDLE, 0);
        if (raw->Raw) {
            if (write)
                return complete(irp, STATUS_SUCCESS, stack->Parameters.Write.Length);
            return disk_read(irp, stack, raw, FALSE);
        }
        if (write)
            return complete(irp, STATUS_ACCESS_DENIED, 0);
        return disk_read(irp, stack, raw, TRUE);
    }
    if (fcb->Directory)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    /* the link has no data. */
    if (fcb->Link)
        return complete(irp, write ? STATUS_ACCESS_DENIED : STATUS_END_OF_FILE, 0);
    ULONG length = stack->Parameters.Read.Length;
    ULONG64 offset = (ULONG64)stack->Parameters.Read.ByteOffset.QuadPart;
    PUCHAR user = irp->UserBuffer;
    if (!length)
        return complete(irp, STATUS_SUCCESS, 0);
    if (write)
        fcb->Modified = TRUE;
    if (fcb->EspNode) {
        if (write)
            return complete(irp, STATUS_ACCESS_DENIED, 0);
        ULONG total = esp_synth_size(fcb->EspNode->Synthetic);
        if (offset >= total)
            return complete(irp, STATUS_END_OF_FILE, 0);
        ULONG n = total - (ULONG)offset < length ? total - (ULONG)offset : length;
        UCHAR *tmp = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, KI_TAG('N', 't', 'f', 's'));
        if (!tmp)
            return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        if (fcb->EspNode->Synthetic == ESP_SYNTH_BOOTSTAT)
          esp_fill_bootstat(tmp, total);
        else if (fcb->EspNode->Synthetic == ESP_SYNTH_BCD)
          esp_fill_bcd(tmp, total);
        else
          memset(tmp, 0, total);
        memcpy(user, tmp + offset, n);
        ExFreePool(tmp);
        return complete(irp, STATUS_SUCCESS, n);
    }
    if (fcb->Rom) {
        if (write)
            return complete(irp, STATUS_ACCESS_DENIED, 0);
        const char *icd_buf = nullptr;
        ULONG icd_len = 0;
        if (vulkan_icd_override(fcb->Rom->path, &icd_buf, &icd_len)) {
          if (offset >= icd_len) {
            return complete(irp, STATUS_END_OF_FILE, 0);
          }
          ULONG n = icd_len - (ULONG)offset < length
            ? icd_len - (ULONG)offset
            : length;
          memcpy(user, icd_buf + offset, n);
          return complete(irp, STATUS_SUCCESS, n);
        }
        /* a file of the manifest has no bytes but microsoft's copy, read through the host handle. */
        if (fcb->Rom->genuine) {
            ULONG64 genuine = ensure_genuine(fcb);
            if (!genuine)
                return complete(irp, STATUS_NO_SUCH_FILE, 0);
            if (offset >= fcb->GenuineSize)
                return complete(irp, STATUS_END_OF_FILE, 0);
            ULONG want = fcb->GenuineSize - offset < length ? (ULONG)(fcb->GenuineSize - offset) : length;
            ULONG64 direct_pa = 0;
            BOOLEAN direct = physmap_ram_pa(user, want, &direct_pa);
            PUCHAR bounce = nullptr;
            ULONG bounce_cap = direct ? want : MIMEFS_CHUNK;
            if (bounce_cap > 256 * 1024)
              bounce_cap = 256 * 1024;
            BOOLEAN bounce_cached = FALSE;
            ULONG64 bounce_pa = 0;
            if (!direct) {
              bounce = mimefs_bounce_alloc(&bounce_cap, &bounce_cached);
              if (!bounce)
                return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
              bounce_pa = HalPhysicalOf(bounce);
            }
            ULONG done = 0;
            NTSTATUS status = STATUS_SUCCESS;
            while (done < want) {
                ULONG n = want - done < bounce_cap ? want - done : bounce_cap;
                ULONG64 got = 0;
                ULONG64 io_pa = direct ? direct_pa + done : bounce_pa;
                ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_READ, genuine, offset + done, io_pa, n, 0, 0, &got);
                if (hs != MIME_HC_STATUS_OK) {
                    status = host_status(hs, FALSE);
                    break;
                }
                if (!direct && got)
                    memcpy(user + done, bounce, got);
                done += (ULONG)got;
                if (got < n)
                    break;
            }
            if (bounce)
                mimefs_bounce_free(bounce, bounce_cap, bounce_cached);
            if (NT_SUCCESS(status) && done == 0)
                status = STATUS_END_OF_FILE;
            return complete(irp, status, done);
        }
        if (offset >= fcb->Rom->size)
            return complete(irp, STATUS_END_OF_FILE, 0);
        ULONG n = fcb->Rom->size - offset < length ? (ULONG)(fcb->Rom->size - offset) : length;
        memcpy(user, (PUCHAR)HalPhysmap(HalRomPhysical(fcb->Rom)) + offset, n);
        return complete(irp, STATUS_SUCCESS, n);
    }
    if (write && offset == MIMEFS_WRITE_TO_END)
        return mimefs_append(irp, stack, fcb, user, length);
    if (write) {
        FsCacheInvalidate(fcb->Volume, fcb->FileId);
        NTSTATUS kept;
        if (fcb->Buffered && FsWbWrite(&fcb->Wb, offset, user, length, &kept)) {
            if (NT_SUCCESS(kept)) {
                purge_file_kernel_eas(stack->FileObject);
                FsNotifyReport(fcb->Volume, &stack->FileObject->FileName, FILE_ACTION_MODIFIED,
                               FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
                usn_record(fcb->Volume, fcb->FileId,
                           &stack->FileObject->FileName, 0x00000003u,
                           FILE_ATTRIBUTE_ARCHIVE);
            }
            return complete(irp, kept, NT_SUCCESS(kept) ? length : 0);
        }
    }
    if (!write)
        touch_access(fcb);
    /* host reads and writes stay ordered with what handles buffered for the file. */
    NTSTATUS synced = FsWbSync(&fcb->Wb);
    if (!NT_SUCCESS(synced) && write)
        return complete(irp, synced, 0);
    ULONG cached;
    if (!write && fcb->Cache && FsCacheRead(fcb->Cache, fcb->HostHandle, offset, user, length, &cached))
        return complete(irp, cached ? STATUS_SUCCESS : STATUS_END_OF_FILE, cached);
    ULONG64 direct_pa = 0;
    BOOLEAN direct = physmap_ram_pa(user, length, &direct_pa);
    PUCHAR bounce = nullptr;
    ULONG bounce_cap = direct ? length : MIMEFS_CHUNK;
    if (bounce_cap > 256 * 1024)
      bounce_cap = 256 * 1024;
    BOOLEAN bounce_cached = FALSE;
    ULONG64 bounce_pa = 0;
    if (!direct) {
      bounce = mimefs_bounce_alloc(&bounce_cap, &bounce_cached);
      if (!bounce)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
      bounce_pa = HalPhysicalOf(bounce);
    }
    ULONG done = 0;
    NTSTATUS status = STATUS_SUCCESS;
    while (done < length) {
        ULONG n = length - done < bounce_cap ? length - done : bounce_cap;
        ULONG64 io_pa = direct ? direct_pa + done : bounce_pa;
        if (write && !direct)
            memcpy(bounce, user + done, n);
        ULONG64 got = 0;
        ULONG64 hs = HalHypercallUnlocked(write ? MIME_HC_FS_WRITE : MIME_HC_FS_READ, fcb->HostHandle, offset + done, io_pa,
                                  n, 0, 0, &got);
        if (hs != MIME_HC_STATUS_OK) {
            status = host_status(hs, FALSE);
            break;
        }
        if (!write && !direct && got)
            memcpy(user + done, bounce, got);
        done += (ULONG)got;
        if (got < n)
            break;
    }
    if (bounce)
        mimefs_bounce_free(bounce, bounce_cap, bounce_cached);
    if (NT_SUCCESS(status) && !write && done == 0)
        status = STATUS_END_OF_FILE;
    if (write && done) {
        purge_file_kernel_eas(stack->FileObject);
        FsNotifyReport(fcb->Volume, &stack->FileObject->FileName, FILE_ACTION_MODIFIED,
                       FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
        usn_record(fcb->Volume, fcb->FileId, &stack->FileObject->FileName,
                   0x00000003u, FILE_ATTRIBUTE_ARCHIVE);
    }
    return complete(irp, status, done);
}

static void fill_basic(const MimeFsInfo *i, PFILE_BASIC_INFORMATION b)
{
    b->CreationTime.QuadPart = (LONGLONG)i->creation_time;
    b->LastAccessTime.QuadPart = (LONGLONG)i->access_time;
    b->LastWriteTime.QuadPart = (LONGLONG)i->write_time;
    b->ChangeTime.QuadPart = (LONGLONG)i->change_time;
    b->FileAttributes = i->attributes ? i->attributes : FILE_ATTRIBUTE_NORMAL;
}

/*
 * every name of the file on its volume: the count first, then an entry for each name with the id of its directory, the
 * way ntfs gives them. what does not fit is counted in BytesNeeded, so the caller can ask again with room for all.
 */
static NTSTATUS query_links(PFILE_OBJECT file, MIMEFS_FCB *fcb, PUCHAR out, ULONG length, PULONG written)
{
    if (length < 32)
        return STATUS_INFO_LENGTH_MISMATCH;
    PFILE_LINKS_INFORMATION header = (PFILE_LINKS_INFORMATION)out;
    header->BytesNeeded = 8;
    header->EntriesReturned = 0;
    PUCHAR raw = nullptr;
    ULONG64 need = 0;
    /* a file the rom serves has one name, and no directory of its own to give an id for. */
    UCHAR rom_name[sizeof(MimeFsLinkName) + 520 * sizeof(WCHAR)];
    ULONG64 raw_cap = 0;
    if (fcb->Rom || fcb->EspNode) {
        ULONG chars = file->FileName.Length / sizeof(WCHAR), start = chars;
        while (start && file->FileName.Buffer[start - 1] != '\\')
            start--;
        chars -= start;
        if (chars > 255)
            return STATUS_OBJECT_NAME_INVALID;
        MimeFsLinkName *record = (MimeFsLinkName *)rom_name;
        record->size = (ULONG)((sizeof(*record) + chars * sizeof(WCHAR) + 7) & ~7ull);
        record->name_chars = chars;
        record->parent_id = 0;
        memcpy(record->name, file->FileName.Buffer + start, chars * sizeof(WCHAR));
        raw = rom_name;
        need = record->size;
    } else {
        ULONG64 capacity = 2048;
        for (int attempt = 0; attempt < 3; attempt++) {
            raw = MmAllocateContiguousPages((SIZE_T)capacity);
            if (!raw)
                return STATUS_INSUFFICIENT_RESOURCES;
            raw_cap = capacity;
            ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_LINKS, fcb->HostHandle, HalPhysicalOf(raw), capacity, 0, 0, 0, &need);
            if (hs != MIME_HC_STATUS_OK) {
                MmFreeContiguousPages(raw, (SIZE_T)raw_cap);
                return host_status(hs, FALSE);
            }
            if (need <= capacity)
                break;
            MmFreeContiguousPages(raw, (SIZE_T)raw_cap);
            raw = nullptr;
            capacity = need;
        }
        if (!raw)
            return STATUS_UNSUCCESSFUL;
    }
    ULONG room = length - 8;
    PUCHAR cursor = out + 8;
    PFILE_LINK_ENTRY_INFORMATION last = nullptr;
    BOOLEAN overflow = FALSE;
    for (ULONG64 at = 0; at < need;) {
        const MimeFsLinkName *record = (const MimeFsLinkName *)(raw + at);
        ULONG size = (ULONG)((offsetof(FILE_LINK_ENTRY_INFORMATION, FileName) + record->name_chars * sizeof(WCHAR) + 7) & ~7ull);
        header->BytesNeeded += size;
        if (!overflow && room >= size) {
            PFILE_LINK_ENTRY_INFORMATION entry = (PFILE_LINK_ENTRY_INFORMATION)cursor;
            memset(entry, 0, size);
            entry->NextEntryOffset = size;
            entry->ParentFileId = (LONGLONG)record->parent_id;
            entry->FileNameLength = record->name_chars;
            memcpy(entry->FileName, record->name, record->name_chars * sizeof(WCHAR));
            last = entry;
            cursor += size;
            room -= size;
            header->EntriesReturned++;
        } else {
            overflow = TRUE;
        }
        at += record->size;
    }
    if (last)
        last->NextEntryOffset = 0;
    if (!fcb->Rom && !fcb->EspNode)
        MmFreeContiguousPages(raw, (SIZE_T)raw_cap);
    *written = (ULONG)(cursor - out);
    return overflow ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

static PWCHAR normalized_name(const MIMEFS_VOLUME *vol, const MIMEFS_FCB *fcb,
                              PFILE_OBJECT file, PULONG bytes);

static NTSTATUS NTAPI mimefs_query_info(PDEVICE_OBJECT device, PIRP irp)
{
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    if (vol->Control)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    PFILE_OBJECT file = stack->FileObject;
    MIMEFS_FCB *fcb = file->FsContext;
    if (!fcb)
        return complete(irp, STATUS_INVALID_HANDLE, 0);
    FILE_INFORMATION_CLASS klass = stack->Parameters.QueryFile.FileInformationClass;
    if (!fcb->Rom && !fcb->EspNode && fcb->Deferred &&
        (klass == FileStatInformation || klass == FileStatLxInformation || klass == FileHardLinkInformation)) {
        NTSTATUS status = ensure_host(fcb, file);
        if (!NT_SUCCESS(status))
            return complete(irp, status, 0);
    }
    MimeFsInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MimeFsInfo), KI_TAG('N', 't', 'f', 's'));
    if (!info)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    NTSTATUS qs = query(fcb, info);
    if (!NT_SUCCESS(qs)) {
        ExFreePool(info);
        return complete(irp, qs, 0);
    }
    ULONG length = stack->Parameters.QueryFile.Length;
    PUCHAR out = irp->UserBuffer;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG written = 0;
    switch (stack->Parameters.QueryFile.FileInformationClass) {
    case FileBasicInformation:
        if (length < sizeof(FILE_BASIC_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        fill_basic(info, (PFILE_BASIC_INFORMATION)out);
        written = sizeof(FILE_BASIC_INFORMATION);
        break;
    case FileStandardInformation: {
        if (length < sizeof(FILE_STANDARD_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        PFILE_STANDARD_INFORMATION s = (PFILE_STANDARD_INFORMATION)out;
        s->AllocationSize.QuadPart = (LONGLONG)info->allocation_size;
        s->EndOfFile.QuadPart = (LONGLONG)info->size;
        s->NumberOfLinks = info->links ? info->links : 1;
        s->DeletePending = fcb->DeleteOnClose;
        s->Directory = fcb->Directory;
        written = sizeof(FILE_STANDARD_INFORMATION);
        break;
    }
    case FileNetworkOpenInformation: {
        if (length < sizeof(FILE_NETWORK_OPEN_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        PFILE_NETWORK_OPEN_INFORMATION n = (PFILE_NETWORK_OPEN_INFORMATION)out;
        n->CreationTime.QuadPart = (LONGLONG)info->creation_time;
        n->LastAccessTime.QuadPart = (LONGLONG)info->access_time;
        n->LastWriteTime.QuadPart = (LONGLONG)info->write_time;
        n->ChangeTime.QuadPart = (LONGLONG)info->change_time;
        n->AllocationSize.QuadPart = (LONGLONG)info->allocation_size;
        n->EndOfFile.QuadPart = (LONGLONG)info->size;
        n->FileAttributes = info->attributes ? info->attributes : FILE_ATTRIBUTE_NORMAL;
        written = sizeof(FILE_NETWORK_OPEN_INFORMATION);
        break;
    }
    case FileInternalInformation:
        if (length < sizeof(FILE_INTERNAL_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        ((PFILE_INTERNAL_INFORMATION)out)->IndexNumber.QuadPart = (LONGLONG)info->file_id;
        written = sizeof(FILE_INTERNAL_INFORMATION);
        break;
    case FileAttributeTagInformation:
        if (length < sizeof(FILE_ATTRIBUTE_TAG_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        ((PFILE_ATTRIBUTE_TAG_INFORMATION)out)->FileAttributes = info->attributes;
        ((PFILE_ATTRIBUTE_TAG_INFORMATION)out)->ReparseTag =
            (info->attributes & FILE_ATTRIBUTE_REPARSE_POINT) ? info->reparse_tag : 0;
        written = sizeof(FILE_ATTRIBUTE_TAG_INFORMATION);
        break;
    case FileCompressionInformation:
        if (length < 16) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        memset(out, 0, 16);
        ((PLARGE_INTEGER)out)->QuadPart = (LONGLONG)(fcb->Directory ? 0 : compressed_size(fcb, info));
        written = 16;
        break;
    case FileEaInformation:
        if (length < sizeof(ULONG)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        *(PULONG)out = 0;
        written = sizeof(ULONG);
        break;
    case FileNameInformation:
    case FileNormalizedNameInformation: {
        if (length < offsetof(FILE_NAME_INFORMATION, FileName)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        PFILE_NAME_INFORMATION n = (PFILE_NAME_INFORMATION)out;
        const WCHAR *name = file->FileName.Buffer;
        ULONG name_len = file->FileName.Length;
        PWCHAR normalized = nullptr;
        if (klass == FileNormalizedNameInformation) {
          normalized = normalized_name(vol, fcb, file, &name_len);
          if (!normalized) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
          }
          name = normalized;
        }
        /* Only the volume root keeps a trailing separator. */
        while (name_len > sizeof(WCHAR) &&
          name[name_len / sizeof(WCHAR) - 1] == '\\') {
          name_len -= sizeof(WCHAR);
        }

        if (!name_len) {
            n->FileNameLength = 2;
            if (length >= offsetof(FILE_NAME_INFORMATION, FileName) + 2) {
                n->FileName[0] = '\\';
                written = offsetof(FILE_NAME_INFORMATION, FileName) + 2;
            } else {
                status = STATUS_BUFFER_OVERFLOW;
                written = offsetof(FILE_NAME_INFORMATION, FileName);
            }
            if (normalized) {
              ExFreePool(normalized);
            }
            break;
        }
        n->FileNameLength = name_len;
        ULONG room = length - (ULONG)offsetof(FILE_NAME_INFORMATION, FileName);
        ULONG copy = name_len < room ? name_len : room;
        memcpy(n->FileName, name, copy);
        written = (ULONG)offsetof(FILE_NAME_INFORMATION, FileName) + copy;
        if (copy < name_len)
            status = STATUS_BUFFER_OVERFLOW;
        if (normalized) {
          ExFreePool(normalized);
        }
        break;
    }
    case FileStandardLinkInformation: {
        if (length < sizeof(FILE_STANDARD_LINK_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        PFILE_STANDARD_LINK_INFORMATION l = (PFILE_STANDARD_LINK_INFORMATION)out;
        l->NumberOfAccessibleLinks = l->TotalNumberOfLinks = info->links ? info->links : 1;
        l->DeletePending = fcb->DeleteOnClose;
        l->Directory = fcb->Directory;
        written = sizeof(FILE_STANDARD_LINK_INFORMATION);
        break;
    }
    case FileIdInformation: {
        if (length < sizeof(FILE_ID_INFORMATION)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        PFILE_ID_INFORMATION id = (PFILE_ID_INFORMATION)out;
        MIMEFS_VOLUME *vol = device->DeviceExtension;
        memset(id, 0, sizeof(*id));
        id->VolumeSerialNumber = vol->VolumeSerial64;
        memcpy(id->FileId, &info->file_id, sizeof(info->file_id));
        written = sizeof(FILE_ID_INFORMATION);
        break;
    }
    case FileStatInformation:
    case FileStatLxInformation: {
        BOOLEAN lx = stack->Parameters.QueryFile.FileInformationClass == FileStatLxInformation;
        ULONG need = lx ? sizeof(FILE_STAT_LX_INFORMATION) : sizeof(FILE_STAT_INFORMATION);
        if (length < need) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        memset(out, 0, need);
        PFILE_STAT_INFORMATION st = (PFILE_STAT_INFORMATION)out;
        st->FileId.QuadPart = (LONGLONG)info->file_id;
        st->CreationTime.QuadPart = (LONGLONG)info->creation_time;
        st->LastAccessTime.QuadPart = (LONGLONG)info->access_time;
        st->LastWriteTime.QuadPart = (LONGLONG)info->write_time;
        st->ChangeTime.QuadPart = (LONGLONG)info->change_time;
        st->AllocationSize.QuadPart = (LONGLONG)info->allocation_size;
        st->EndOfFile.QuadPart = (LONGLONG)info->size;
        st->FileAttributes = info->attributes ? info->attributes : FILE_ATTRIBUTE_NORMAL;
        st->NumberOfLinks = info->links ? info->links : 1;
        st->ReparseTag = (info->attributes & FILE_ATTRIBUTE_REPARSE_POINT) ? info->reparse_tag : 0;
        st->EffectiveAccess = (fcb->Rom || fcb->EspNode) ? 0x1200A9 /* read and execute. */
                                       : MimeFsMaximumAccess(fcb->Volume, fcb->HostHandle, &file->FileName, fcb->Directory);
        written = need;
        break;
    }
    case FileHardLinkInformation:
        status = query_links(file, fcb, out, length, &written);
        break;
    case FileAllInformation: {
        ULONG hdr = 100u;
        if (length < hdr) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        memset(out, 0, hdr);
        fill_basic(info, (PFILE_BASIC_INFORMATION)out);
        PFILE_STANDARD_INFORMATION s = (PFILE_STANDARD_INFORMATION)(out + 40);
        s->AllocationSize.QuadPart = (LONGLONG)info->allocation_size;
        s->EndOfFile.QuadPart = (LONGLONG)info->size;
        s->NumberOfLinks = info->links ? info->links : 1;
        s->DeletePending = fcb->DeleteOnClose;
        s->Directory = fcb->Directory;
        ((PFILE_INTERNAL_INFORMATION)(out + 64))->IndexNumber.QuadPart =
          (LONGLONG)info->file_id;
        *(PULONG)(out + 72) = 0u;
        *(PULONG)(out + 76) = fcb->Access;
        *(PLONGLONG)(out + 80) = file->CurrentByteOffset.QuadPart;
        ULONG mode = 0u;
        if (file->Flags & FO_SYNCHRONOUS_IO) {
          mode |= (file->Flags & FO_ALERTABLE_IO) ? FILE_SYNCHRONOUS_IO_ALERT
                                                  : FILE_SYNCHRONOUS_IO_NONALERT;
        }
        if (file->Flags & FO_NO_INTERMEDIATE_BUFFERING)
          mode |= FILE_NO_INTERMEDIATE_BUFFERING;
        if (file->Flags & 0x10u)
          mode |= FILE_WRITE_THROUGH;
        if (file->Flags & 0x20u)
          mode |= FILE_SEQUENTIAL_ONLY;
        *(PULONG)(out + 88) = mode;
        *(PULONG)(out + 92) =
          file->DeviceObject ? file->DeviceObject->AlignmentRequirement : 0u;
        PFILE_NAME_INFORMATION fn = (PFILE_NAME_INFORMATION)(out + 96);
        ULONG name_len = file->FileName.Length;
        ULONG room = length - hdr;
        if (!name_len) {
          fn->FileNameLength = sizeof(WCHAR);
          if (room >= sizeof(WCHAR)) {
            fn->FileName[0] = L'\\';
            written = hdr + sizeof(WCHAR);
          }
          else {
            written = hdr;
            status = STATUS_BUFFER_OVERFLOW;
          }
        }
        else {
          fn->FileNameLength = name_len;
          ULONG copy = name_len < room ? name_len : room;
          memcpy(fn->FileName, file->FileName.Buffer, copy);
          written = hdr + copy;
          if (copy < name_len)
            status = STATUS_BUFFER_OVERFLOW;
        }
        break;
    }
    case FileStreamInformation: {
        static const WCHAR data[] = L"::$DATA";
        const ULONG entry = 24 + sizeof(data) - sizeof(WCHAR);
        if (fcb->Directory)
            break;
        if (length < entry) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        memset(out, 0, 24);
        *(PULONG)(out + 4) = sizeof(data) - sizeof(WCHAR);
        *(PLONGLONG)(out + 8) = (LONGLONG)info->size;
        *(PLONGLONG)(out + 16) = (LONGLONG)info->allocation_size;
        memcpy(out + 24, data, sizeof(data) - sizeof(WCHAR));
        written = entry;
        break;
    }
    case FileRemoteProtocolInformation:
        status = length < 0x74 ? STATUS_INFO_LENGTH_MISMATCH : STATUS_INVALID_PARAMETER;
        break;
    case FileCaseSensitiveInformation:
    case FileKnownFolderInformation:
        if (length < sizeof(ULONG)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        *(PULONG)out = 0;
        written = sizeof(ULONG);
        break;
    case FileStorageReserveIdInformation:
        if (length < sizeof(ULONG)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        written = length < 16 ? sizeof(ULONG) : 16;
        memset(out, 0, written);
        break;
    case FileCaseSensitiveInformationForceAccessCheck:
        status = STATUS_INVALID_PARAMETER;
        break;
    case FileStatBasicInformation: {
        if (length < 104) {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        MIMEFS_VOLUME *vol = device->DeviceExtension;
        memset(out, 0, 104);
        *(PLONGLONG)(out + 0) = (LONGLONG)info->file_id;
        *(PLONGLONG)(out + 8) = (LONGLONG)info->creation_time;
        *(PLONGLONG)(out + 16) = (LONGLONG)info->access_time;
        *(PLONGLONG)(out + 24) = (LONGLONG)info->write_time;
        *(PLONGLONG)(out + 32) = (LONGLONG)info->change_time;
        *(PLONGLONG)(out + 40) = (LONGLONG)info->allocation_size;
        *(PLONGLONG)(out + 48) = (LONGLONG)info->size;
        *(PULONG)(out + 56) = info->attributes ? info->attributes : FILE_ATTRIBUTE_NORMAL;
        *(PULONG)(out + 60) = (info->attributes & FILE_ATTRIBUTE_REPARSE_POINT) ? info->reparse_tag : 0;
        *(PULONG)(out + 64) = info->links ? info->links : 1;
        /* the volume's device type and characteristics as ntfs gives them for c: on windows 11, FILE_DEVICE_SECURE_OPEN. */
        *(PULONG)(out + 68) = device->DeviceType == FILE_DEVICE_CD_ROM ? FILE_DEVICE_CD_ROM : FILE_DEVICE_DISK;
        *(PULONG)(out + 72) = 0x100;
        *(PULONG64)(out + 80) = vol->VolumeSerial64;
        memcpy(out + 88, &info->file_id, sizeof(info->file_id));
        written = 104;
        break;
    }
    default:
        status = STATUS_INVALID_INFO_CLASS;
        break;
    }
    ExFreePool(info);
    return complete(irp, status, written);
}

static PWCHAR name_in_directory(PFILE_OBJECT file, PFILE_OBJECT dir, const WCHAR *leaf, ULONG leaf_chars, PULONG chars);

/* what the host has under a name of the volume, without opening it. */
static BOOLEAN stat_name(ULONG volume, const WCHAR *path, ULONG chars, MimeFsInfo *info)
{
    MimeFsOpen *req = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MimeFsOpen), KI_TAG('N', 't', 'f', 's'));
    if (!req || chars > RTL_NUMBER_OF(req->path)) {
        if (req)
            ExFreePool(req);
        return FALSE;
    }
    memset(req, 0, sizeof(*req));
    memcpy(req->path, path, chars * sizeof(WCHAR));
    req->path_chars = chars;
    req->volume = volume;
    req->flags = MIME_FS_OPEN_STAT_ONLY | MIME_FS_OPEN_REPARSE_POINT;
    req->disposition = MIME_FS_DISP_OPEN;
    BOOLEAN found = HalHypercallUnlocked(MIME_HC_FS_OPEN, HalPhysicalOf(req), 0, 0, 0, 0, 0, nullptr) == MIME_HC_STATUS_OK;
    if (found && req->handle_out)
        HalHypercallUnlocked(MIME_HC_FS_CLOSE, req->handle_out, 0, 0, 0, 0, 0, nullptr);
    if (found)
        *info = req->info_out;
    ExFreePool(req);
    return found;
}

static NTSTATUS target_directory_handle(PDEVICE_OBJECT device,
                                        PFILE_OBJECT dir, PULONG64 handle)
{
  /* A zero handle tells the host to use the source directory. */
  if (!dir) {
    *handle = 0;
    return STATUS_SUCCESS;
  }

  MIMEFS_FCB *fcb = dir->FsContext;
  if (!fcb || IoGetBaseFileSystemDeviceObject(dir) != device) {
    return STATUS_NOT_SAME_DEVICE;
  }
  if (fcb->Rom || fcb->EspNode || !fcb->Directory) {
    return STATUS_NOT_A_DIRECTORY;
  }

  NTSTATUS status = ensure_host(fcb, dir);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  *handle = fcb->HostHandle;
  return *handle ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

/*
 * moves the file into the directory the i/o manager opened for it. the leaf is the part of the new name after its
 * last backslash, and the file object takes its new name in the directory.
 */
static NTSTATUS rename_in_directory(PDEVICE_OBJECT device, PFILE_OBJECT file, MIMEFS_FCB *fcb, PIO_STACK_LOCATION stack,
                                    const UCHAR *in, ULONG length)
{
    PFILE_OBJECT dir = stack->Parameters.SetFile.FileObject;
    ULONG64 directory;
    NTSTATUS status = target_directory_handle(device, dir, &directory);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    const WCHAR *name = (const WCHAR *)(in + 20);
    ULONG chars = *(PULONG)(in + 16) / sizeof(WCHAR), start = chars;
    while (start && name[start - 1] != '\\')
        start--;
    ULONG leaf = chars - start;
    if (!leaf || leaf > 255)
        return STATUS_OBJECT_NAME_INVALID;
    for (ULONG i = 0; i < leaf; i++) {
        WCHAR c = name[start + i];
        if (c < ' ' || c == '*' || c == '?' || c == '<' || c == '>' || c == '|' || c == '"' || c == ':')
            return STATUS_OBJECT_NAME_INVALID;
    }
    PWCHAR text = ExAllocatePool2(POOL_FLAG_NON_PAGED, leaf * sizeof(WCHAR), KI_TAG('N', 't', 'f', 's'));
    if (!text)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(text, name + start, leaf * sizeof(WCHAR));
    /* like windows, a file that has a handle open is not replaced: STATUS_ACCESS_DENIED. */
    if (stack->Parameters.SetFile.ReplaceIfExists) {
        ULONG target_chars = 0;
        PWCHAR target = name_in_directory(file, dir, text, leaf, &target_chars);
        MimeFsInfo there;
        BOOLEAN found = target && stat_name(fcb->Volume, target, target_chars, &there);
        if (target)
            ExFreePool(target);
        if (found && there.file_id != fcb->FileId && share_handles(fcb->Volume, there.file_id)) {
            ExFreePool(text);
            return STATUS_ACCESS_DENIED;
        }
    }
    /* buffered writes for the file, or for anything below a directory, are flushed before the name changes. */
    if (fcb->Directory)
        FsWbSyncPath(fcb->Volume, &file->FileName, TRUE);
    else
        FsWbSync(&fcb->Wb);
    ULONG flags = stack->Parameters.SetFile.ReplaceIfExists
      ? MIME_FS_RENAME_REPLACE : 0;
    ULONG64 hs = HalHypercallUnlocked(
      MIME_HC_FS_RENAME, fcb->HostHandle, directory, HalPhysicalOf(text),
      leaf, flags, 0, nullptr);
    status = host_status(hs, FALSE);
    if (NT_SUCCESS(status)) {
        /* the volume relative name: the directory's, a backslash and the leaf. */
        PCUNICODE_STRING where = dir ? &dir->FileName : &file->FileName;
        ULONG base = where->Length / sizeof(WCHAR);
        while (!dir && base && where->Buffer[base - 1] != '\\')
            base--;
        while (base && where->Buffer[base - 1] == '\\')
            base--;
        PWCHAR full = ExAllocatePool2(POOL_FLAG_NON_PAGED, (base + 1 + leaf + 1) * sizeof(WCHAR), KI_TAG('I', 'o', 'F', 'n'));
        if (full) {
            memcpy(full, where->Buffer, base * sizeof(WCHAR));
            full[base] = '\\';
            memcpy(full + base + 1, text, leaf * sizeof(WCHAR));
            full[base + 1 + leaf] = 0;
            PWCHAR old = file->FileName.Buffer;
            USHORT full_len = (USHORT)((base + 1 + leaf) * sizeof(WCHAR));
            FsWbNameLock();
            file->FileName.Buffer = full;
            file->FileName.Length = full_len;
            file->FileName.MaximumLength = (USHORT)(full_len + sizeof(WCHAR));
            FsWbNameUnlock();
            if (fcb->Sop) {
                PWCHAR shared = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                full_len + sizeof(WCHAR),
                                                KI_TAG('I', 'o', 'F', 'n'));
                if (shared) {
                    memcpy(shared, full, full_len + sizeof(WCHAR));
                    ExAcquireFastMutex(&g_share_lock);
                    PWCHAR old_shared = fcb->Sop->RenamedName.Buffer;
                    fcb->Sop->RenamedName.Buffer = shared;
                    fcb->Sop->RenamedName.Length = full_len;
                    fcb->Sop->RenamedName.MaximumLength =
                      (USHORT)(full_len + sizeof(WCHAR));
                    ExReleaseFastMutex(&g_share_lock);
                    if (old_shared)
                        ExFreePool(old_shared);
                }
            }
            if (old)
                ExFreePool(old);
        }
    }
    ExFreePool(text);
    return status;
}

/* the volume relative name of a leaf in a directory, or in the directory of the file when none is given. */
static PWCHAR name_in_directory(PFILE_OBJECT file, PFILE_OBJECT dir, const WCHAR *leaf, ULONG leaf_chars, PULONG chars)
{
    PCUNICODE_STRING base = dir ? &dir->FileName : &file->FileName;
    ULONG n = base->Length / sizeof(WCHAR);
    if (!dir) {
        while (n && base->Buffer[n - 1] != '\\')
            n--;
    }
    while (n && base->Buffer[n - 1] == '\\')
        n--;
    PWCHAR full = ExAllocatePool2(POOL_FLAG_NON_PAGED, (n + 1 + leaf_chars + 1) * sizeof(WCHAR), KI_TAG('I', 'o', 'F', 'n'));
    if (!full)
        return nullptr;
    memcpy(full, base->Buffer, n * sizeof(WCHAR));
    full[n] = '\\';
    memcpy(full + n + 1, leaf, leaf_chars * sizeof(WCHAR));
    full[n + 1 + leaf_chars] = 0;
    *chars = n + 1 + leaf_chars;
    return full;
}

static BOOLEAN same_directory(PFILE_OBJECT file, PFILE_OBJECT dir)
{
    if (!dir)
        return TRUE;
    ULONG a = file->FileName.Length / sizeof(WCHAR), b = dir->FileName.Length / sizeof(WCHAR);
    while (a && file->FileName.Buffer[a - 1] != '\\')
        a--;
    while (a > 1 && file->FileName.Buffer[a - 1] == '\\')
        a--;
    while (b > 1 && dir->FileName.Buffer[b - 1] == '\\')
        b--;
    if (a != b)
        return FALSE;
    for (ULONG i = 0; i < a; i++) {
        if (fold(file->FileName.Buffer[i]) != fold(dir->FileName.Buffer[i]))
            return FALSE;
    }
    return TRUE;
}

/*
 * adds a name to the file, in the directory the i/o manager opened or in the file's own. a name that is already there
 * is an error unless it is to be replaced, and a file that is itself called that keeps its name either way. a file has
 * 1024 names at most, and it has one security descriptor, which every name shows.
 */
static NTSTATUS link_in_directory(PDEVICE_OBJECT device, PFILE_OBJECT file, MIMEFS_FCB *fcb, PIO_STACK_LOCATION stack,
                                  const UCHAR *in, ULONG length)
{
    BOOLEAN ex = stack->Parameters.SetFile.FileInformationClass == FileLinkInformationEx;
    ULONG flags = ex ? *(const ULONG *)in : (in[0] ? FILE_LINK_REPLACE_IF_EXISTS : 0);
    /* the bits that mean something to a file system that keeps storage reserves; no other is accepted. */
    if (flags & ~0x1FBu)
        return STATUS_NOT_SUPPORTED;
    if (fcb->Directory)
        return STATUS_FILE_IS_A_DIRECTORY;
    if (fcb->StatOnly)
        return STATUS_ACCESS_DENIED;
    /* the file's own descriptor has to allow writing its attributes, whatever the handle was opened for. */
    if ((stack->Flags & SL_LINK_CHECK_SOURCE) && !fcb->Rom && !fcb->EspNode) {
        NTSTATUS allowed = MimeFsCheckRight(fcb->Volume, fcb->HostHandle, &file->FileName, FALSE, FILE_WRITE_ATTRIBUTES);
        if (!NT_SUCCESS(allowed))
            return allowed;
    }
    PFILE_OBJECT dir = stack->Parameters.SetFile.FileObject;
    ULONG64 directory;
    NTSTATUS status = target_directory_handle(device, dir, &directory);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    const WCHAR *name = (const WCHAR *)(in + 20);
    ULONG chars = *(const ULONG *)(in + 16) / sizeof(WCHAR), start = chars;
    while (start && name[start - 1] != '\\')
        start--;
    ULONG leaf = chars - start;
    BOOLEAN dots = TRUE;
    if (!leaf || leaf > 255)
        return STATUS_OBJECT_NAME_INVALID;
    for (ULONG i = 0; i < leaf; i++) {
        WCHAR c = name[start + i];
        if (c < ' ' || c == '*' || c == '?' || c == '<' || c == '>' || c == '|' || c == '"' || c == ':' || c == '/')
            return STATUS_OBJECT_NAME_INVALID;
        if (c != '.')
            dots = FALSE;
    }
    if (dots && leaf <= 2)
        return STATUS_OBJECT_NAME_INVALID;
    if (fcb->DeleteOnClose)
        return STATUS_DELETE_PENDING;

    /* the file gives every name its descriptor: one that only follows the directory is written to it first. */
    if (!same_directory(file, dir)) {
        NTSTATUS pinned = MimeFsPinSecurity(fcb->Volume, fcb->HostHandle, &file->FileName);
        if (!NT_SUCCESS(pinned))
            return pinned;
    }
    PWCHAR text = ExAllocatePool2(POOL_FLAG_NON_PAGED, leaf * sizeof(WCHAR), KI_TAG('N', 't', 'f', 's'));
    if (!text)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(text, name + start, leaf * sizeof(WCHAR));
    FsWbSync(&fcb->Wb);
    ULONG64 host_flags = ((flags & FILE_LINK_REPLACE_IF_EXISTS) ? MIME_FS_LINK_REPLACE : 0) |
                         ((flags & FILE_LINK_IGNORE_READONLY_ATTRIBUTE) ? MIME_FS_LINK_IGNORE_READONLY : 0);
    ULONG64 hs = HalHypercallUnlocked(
      MIME_HC_FS_LINK, fcb->HostHandle, directory, HalPhysicalOf(text),
      leaf, host_flags, 0, nullptr);
    status = host_status(hs, FALSE);
    if (NT_SUCCESS(status)) {
        ULONG added_chars;
        PWCHAR added = name_in_directory(file, dir, text, leaf, &added_chars);
        MimeFsSecurityChanged();
        FsWbNoteLinked(fcb->Volume, fcb->FileId);
        /* the other names of the file, and the one that was linked, have a count the programs have asked about. */
        FsAttrChanged(fcb->Volume, file->FileName.Buffer, file->FileName.Length / sizeof(WCHAR), FALSE);
        if (added) {
            UNICODE_STRING path = {(USHORT)(added_chars * sizeof(WCHAR)), (USHORT)((added_chars + 1) * sizeof(WCHAR)), added};
            FsNotifyReport(fcb->Volume, &path, FILE_ACTION_ADDED, FILE_NOTIFY_CHANGE_FILE_NAME);
            ExFreePool(added);
        }
    }
    ExFreePool(text);
    return status;
}

static NTSTATUS NTAPI mimefs_set_info(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_FCB *fcb = stack->FileObject->FsContext;
    if (!fcb)
        return complete(irp, STATUS_INVALID_HANDLE, 0);
    PUCHAR in = irp->UserBuffer;
    ULONG length = stack->Parameters.SetFile.Length;
    if (fcb->Rom || fcb->EspNode)
        return complete(irp, stack->Parameters.SetFile.FileInformationClass == FileBasicInformation ? STATUS_SUCCESS
                                                                                                  : STATUS_ACCESS_DENIED,
                        0);
    switch (stack->Parameters.SetFile.FileInformationClass) {
    case FileEndOfFileInformation:
    case FileAllocationInformation: {
        if (length < sizeof(LARGE_INTEGER))
            return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        ULONG64 size = (ULONG64)((PFILE_END_OF_FILE_INFORMATION)in)->EndOfFile.QuadPart;
        BOOLEAN allocation = stack->Parameters.SetFile.FileInformationClass == FileAllocationInformation;
        /*
         * an allocation below the end of the file cuts the file there, as on ntfs: kernelbase's TRUNCATE_EXISTING is an
         * open and an allocation of 0. one at or past the end leaves the data as it is.
         */
        if (allocation || FsWbIsMapped(fcb->Volume, fcb->FileId)) {
            FsWbSync(&fcb->Wb);
            MimeFsInfo *current = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*current), KI_TAG('N', 't', 'f', 's'));
            if (!current)
                return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
            NTSTATUS known = query(fcb, current);
            BOOLEAN shorter = NT_SUCCESS(known) && size < current->size;
            ExFreePool(current);
            if (allocation && (!NT_SUCCESS(known) || !shorter)) {
                if (NT_SUCCESS(known))
                    add_attributes(stack->FileObject, fcb, FILE_ATTRIBUTE_ARCHIVE);
                return complete(irp, known, 0);
            }
            /* like windows, a file with a section in use is not truncated: a view would read what is gone, and when
               the pages are the host's that is a fault the host cannot take. */
            if (shorter && FsWbIsMapped(fcb->Volume, fcb->FileId))
                return complete(irp, STATUS_USER_MAPPED_FILE, 0);
        }
        FsCacheInvalidate(fcb->Volume, fcb->FileId);
        FsWbSync(&fcb->Wb);
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_SET_SIZE, fcb->HostHandle, size, 0, 0, 0, 0, nullptr);
        if (hs == MIME_HC_STATUS_OK) {
            /* a size that changes marks the file for archiving at once, as on ntfs. */
            purge_file_kernel_eas(stack->FileObject);
            add_attributes(stack->FileObject, fcb, FILE_ATTRIBUTE_ARCHIVE);
            FsNotifyReport(fcb->Volume, &stack->FileObject->FileName, FILE_ACTION_MODIFIED,
                           FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
            usn_record(fcb->Volume, fcb->FileId, &stack->FileObject->FileName,
                       0x00000006u, FILE_ATTRIBUTE_ARCHIVE);
        }
        return complete(irp, host_status(hs, FALSE), 0);
    }
    case FileDispositionInformation:
    case FileDispositionInformationEx: {
        BOOLEAN ex = stack->Parameters.SetFile.FileInformationClass == FileDispositionInformationEx;
        if (length < (ex ? sizeof(ULONG) : 1))
            return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        BOOLEAN remove = ex ? (*(PULONG)in & 1) != 0 : ((PFILE_DISPOSITION_INFORMATION)in)->DeleteFile;
        /* a directory with entries cannot be marked, the caller learns it now and not at the close. */
        if (remove && fcb->Directory && fcb->HostHandle &&
            HalHypercallUnlocked(MIME_HC_FS_DELETE, fcb->HostHandle, 1, 0, 0, 0, 0, nullptr) == MIME_HC_STATUS_NOT_EMPTY)
            return complete(irp, STATUS_DIRECTORY_NOT_EMPTY, 0);
        /* a file whose image is mapped, a loaded dll or a running program, stays. */
        if (remove && !fcb->Directory && FsWbIsImageMapped(fcb->Volume, fcb->FileId))
            return complete(irp, STATUS_CANNOT_DELETE, 0);
        if (!remove && fcb->Directory && fcb->HostHandle)
            HalHypercallUnlocked(MIME_HC_FS_DELETE, fcb->HostHandle, 0, 0, 0, 0, 0, nullptr);
        fcb->DeleteOnClose = remove;
        return complete(irp, STATUS_SUCCESS, 0);
    }
    case FileLinkInformation:
    case FileLinkInformationEx:
        if (length < 24)
            return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        return complete(irp, link_in_directory(device, stack->FileObject, fcb, stack, in, length), 0);
    case FileRenameInformation:
    case FileRenameInformationEx: {
        PFILE_OBJECT file = stack->FileObject;
        UNICODE_STRING from = {};
        if (file->FileName.Length && (from.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, file->FileName.Length, KI_TAG('N', 't', 'f', 's')))) {
            memcpy(from.Buffer, file->FileName.Buffer, file->FileName.Length);
            from.Length = from.MaximumLength = file->FileName.Length;
        }
        MimeFsSecurityChanged();
        NTSTATUS status = rename_in_directory(device, file, fcb, stack, in, length);
        MimeFsSecurityChanged();
        /* ntfs marks a file it renames for archiving, not a directory. */
        if (NT_SUCCESS(status) && !fcb->Directory)
            add_attributes(file, fcb, FILE_ATTRIBUTE_ARCHIVE);
        if (NT_SUCCESS(status)) {
            ULONG rattr = fcb->Directory ? FILE_ATTRIBUTE_DIRECTORY
                                         : FILE_ATTRIBUTE_ARCHIVE;
            if (from.Buffer) {
                FsNotifyRename(fcb->Volume, &from, &file->FileName, fcb->Directory);
                usn_record(fcb->Volume, fcb->FileId, &from, 0x00001000u, rattr);
            }
            usn_record(fcb->Volume, fcb->FileId, &file->FileName,
                       0x80002000u, rattr);
        }
        ExFreePool(from.Buffer);
        return complete(irp, status, 0);
    }
    case FileBasicInformation: {
        if (length < sizeof(FILE_BASIC_INFORMATION))
            return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        const FILE_BASIC_INFORMATION *basic = (const void *)in;
        /* a time below 0 is only -1, which keeps the time from updating, or -2, which lets it update again. */
        const LONGLONG given[4] = {basic->CreationTime.QuadPart, basic->LastAccessTime.QuadPart,
                                   basic->LastWriteTime.QuadPart, basic->ChangeTime.QuadPart};
        for (ULONG i = 0; i < 4; i++)
            if (given[i] < -2)
                return complete(irp, STATUS_INVALID_PARAMETER, 0);
        MimeFsBasic *change = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change), KI_TAG('N', 't', 'f', 's'));
        if (!change)
            return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        memset(change, 0, sizeof(*change));
        /* a time of 0 is left as it is. one that is set stops updating for this handle, like -1. */
        if (given[0] > 0) {
            change->creation_time = (ULONG64)given[0];
            change->mask |= MIME_FS_BASIC_CREATION;
        }
        static const struct {
            ULONG Index, Mask, Time;
        } times[3] = {{1, MIME_FS_BASIC_ACCESS, MIME_FS_TIME_ACCESS},
                      {2, MIME_FS_BASIC_WRITE, MIME_FS_TIME_WRITE},
                      {3, MIME_FS_BASIC_CHANGE, MIME_FS_TIME_CHANGE}};
        ULONG64 *values[3] = {&change->access_time, &change->write_time, &change->change_time};
        for (ULONG i = 0; i < 3; i++) {
            LONGLONG value = given[times[i].Index];
            if (value > 0) {
                *values[i] = (ULONG64)value;
                change->mask |= times[i].Mask;
                change->freeze |= times[i].Time;
            } else if (value == -1) {
                change->freeze |= times[i].Time;
            } else if (value == -2) {
                change->thaw |= times[i].Time;
            }
        }
        /* the sparse attribute is FSCTL_SET_SPARSE's: a program's attributes neither set nor clear it. */
        if (basic->FileAttributes) {
            ULONG now = 0;
            if (!fcb->StatOnly && !fcb->Directory)
                current_attributes(fcb, &now);
            change->attributes = (basic->FileAttributes & ~FILE_ATTRIBUTE_SPARSE_FILE) | (now & FILE_ATTRIBUTE_SPARSE_FILE);
            change->mask |= MIME_FS_BASIC_READONLY;
        }
        NTSTATUS status = STATUS_SUCCESS;
        if ((change->mask || change->freeze || change->thaw) && !fcb->StatOnly) {
            /* buffered writes of this file go first, or the host would stamp the file with them afterwards. */
            FsWbSyncOthers(&fcb->Wb);
            FsWbSync(&fcb->Wb);
            status = host_status(HalHypercallUnlocked(MIME_HC_FS_SET_BASIC, fcb->HostHandle, HalPhysicalOf(change), 0, 0, 0, 0,
                                                       nullptr), FALSE);
            if (NT_SUCCESS(status) && change->mask) {
                ULONG filter = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES;
                if (change->mask & MIME_FS_BASIC_ACCESS)
                    filter |= FILE_NOTIFY_CHANGE_LAST_ACCESS;
                if (change->mask & MIME_FS_BASIC_CREATION)
                    filter |= FILE_NOTIFY_CHANGE_CREATION;
                FsNotifyReport(fcb->Volume, &stack->FileObject->FileName, FILE_ACTION_MODIFIED, filter);
            }
        }
        ExFreePool(change);
        return complete(irp, status, 0);
    }
    default:
        return complete(irp, STATUS_INVALID_INFO_CLASS, 0);
    }
}

/* FsRtlIsNameInExpression semantics including the dos wildcards < > ". */
static BOOLEAN name_matches(const WCHAR *pat, ULONG plen, const WCHAR *name, ULONG nlen)
{
    ULONG p = 0, n = 0, star_p = (ULONG)-1, star_n = 0;
    while (n < nlen) {
        if (p < plen) {
            WCHAR c = pat[p];
            if (c == '*' || c == '<') {
                star_p = p++;
                star_n = n;
                continue;
            }
            if (c == '?' || c == '>' || (c == '"' && name[n] == '.') || towupper(c) == towupper(name[n])) {
                p++;
                n++;
                continue;
            }
        }
        if (star_p != (ULONG)-1) {
            p = star_p + 1;
            n = ++star_n;
            continue;
        }
        return FALSE;
    }
    while (p < plen && (pat[p] == '*' || pat[p] == '<' || pat[p] == '>' || pat[p] == '"' ||
                        (pat[p] == '.' && p + 1 < plen && (pat[p + 1] == '*' || pat[p + 1] == '<'))))
        p++;
    return p == plen;
}

static ULONG entry_size(FILE_INFORMATION_CLASS klass, ULONG name_bytes)
{
    ULONG base;
    switch (klass) {
    case FileDirectoryInformation: base = offsetof(FILE_DIRECTORY_INFORMATION, FileName); break;
    case FileFullDirectoryInformation: base = offsetof(FILE_FULL_DIR_INFORMATION, FileName); break;
    case FileIdFullDirectoryInformation: base = offsetof(FILE_ID_FULL_DIR_INFORMATION, FileName); break;
    case FileBothDirectoryInformation: base = offsetof(FILE_BOTH_DIR_INFORMATION, FileName); break;
    case FileIdBothDirectoryInformation: base = offsetof(FILE_ID_BOTH_DIR_INFORMATION, FileName); break;
    case FileNamesInformation: base = offsetof(FILE_NAMES_INFORMATION, FileName); break;
    default: return 0;
    }
    return base + name_bytes;
}

static void write_entry(PUCHAR out, FILE_INFORMATION_CLASS klass, const MimeFsInfo *info, const WCHAR *name,
                        ULONG name_bytes, ULONG index)
{
    memset(out, 0, entry_size(klass, 0));
    ULONG attrs = info->attributes ? info->attributes : FILE_ATTRIBUTE_NORMAL;
    if (klass == FileNamesInformation) {
        PFILE_NAMES_INFORMATION n = (PFILE_NAMES_INFORMATION)out;
        n->FileIndex = index;
        n->FileNameLength = name_bytes;
        memcpy(n->FileName, name, name_bytes);
        return;
    }
    PFILE_DIRECTORY_INFORMATION d = (PFILE_DIRECTORY_INFORMATION)out;
    d->FileIndex = index;
    d->CreationTime.QuadPart = (LONGLONG)info->creation_time;
    d->LastAccessTime.QuadPart = (LONGLONG)info->access_time;
    d->LastWriteTime.QuadPart = (LONGLONG)info->write_time;
    d->ChangeTime.QuadPart = (LONGLONG)info->change_time;
    d->EndOfFile.QuadPart = (LONGLONG)info->size;
    d->AllocationSize.QuadPart = (LONGLONG)info->allocation_size;
    d->FileAttributes = attrs;
    d->FileNameLength = name_bytes;
    /* the size of the extended attributes of a link is its tag, which FindFirstFile gives as dwReserved0. */
    ULONG tag = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ? info->reparse_tag : 0;
    switch (klass) {
    case FileDirectoryInformation:
        memcpy(d->FileName, name, name_bytes);
        break;
    case FileFullDirectoryInformation:
        ((PFILE_FULL_DIR_INFORMATION)out)->EaSize = tag;
        memcpy(((PFILE_FULL_DIR_INFORMATION)out)->FileName, name, name_bytes);
        break;
    case FileIdFullDirectoryInformation:
        ((PFILE_ID_FULL_DIR_INFORMATION)out)->EaSize = tag;
        ((PFILE_ID_FULL_DIR_INFORMATION)out)->FileId.QuadPart = (LONGLONG)info->file_id;
        memcpy(((PFILE_ID_FULL_DIR_INFORMATION)out)->FileName, name, name_bytes);
        break;
    case FileBothDirectoryInformation:
        ((PFILE_BOTH_DIR_INFORMATION)out)->EaSize = tag;
        memcpy(((PFILE_BOTH_DIR_INFORMATION)out)->FileName, name, name_bytes);
        break;
    case FileIdBothDirectoryInformation:
        ((PFILE_ID_BOTH_DIR_INFORMATION)out)->EaSize = tag;
        ((PFILE_ID_BOTH_DIR_INFORMATION)out)->FileId.QuadPart = (LONGLONG)info->file_id;
        memcpy(((PFILE_ID_BOTH_DIR_INFORMATION)out)->FileName, name, name_bytes);
        break;
    default:
        break;
    }
}

static BOOLEAN host_dir_entry(MIMEFS_FCB *fcb, ULONG index, MimeFsDirEntry *out)
{
    ULONG64 pat_pa = (index == 0 && fcb->Pattern.Buffer && fcb->Pattern.Length) ? HalPhysicalOf(fcb->Pattern.Buffer) : 0;
    ULONG64 pat_chars = pat_pa ? (ULONG64)(fcb->Pattern.Length / sizeof(WCHAR)) : 0;
    if (!fcb->Batch)
        fcb->Batch = MmAllocateContiguousPages(DIR_BATCH * sizeof(MimeFsDirEntry));
    if (!fcb->Batch) {
        ULONG64 more = 0;
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_READDIR, fcb->HostHandle, index, HalPhysicalOf(out), 0, pat_pa,
                                          pat_chars, &more);
        if (pat_pa)
            fcb->HostFiltered = TRUE;
        return hs == MIME_HC_STATUS_OK && more;
    }
    if (index < fcb->BatchFirst || index - fcb->BatchFirst >= fcb->BatchCount) {
        if (fcb->BatchEof && index == fcb->BatchFirst + fcb->BatchCount)
            return FALSE;
        ULONG64 got = 0;
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_READDIR, fcb->HostHandle, index, HalPhysicalOf(fcb->Batch),
                                          DIR_BATCH, pat_pa, pat_chars, &got);
        if (pat_pa)
            fcb->HostFiltered = TRUE;
        fcb->BatchCount = 0;
        fcb->BatchEof = FALSE;
        if (hs != MIME_HC_STATUS_OK || !got || got > DIR_BATCH)
            return FALSE;
        fcb->BatchFirst = index;
        fcb->BatchCount = (ULONG)got;
        fcb->BatchEof = got < DIR_BATCH;
    }
    *out = fcb->Batch[index - fcb->BatchFirst];
    return TRUE;
}

typedef struct NAME_WALK {
  MimeFsOpen Open;
  WCHAR Typed[256];
  WCHAR Pattern[256];
  MimeFsDirEntry Batch[DIR_BATCH];
} NAME_WALK;

/* writes the letters the host stores over a leaf, which keeps its length. */
static BOOLEAN stored_leaf(NAME_WALK *walk, ULONG volume, const WCHAR *dir,
                           ULONG dir_chars, PWCHAR leaf, ULONG leaf_chars)
{
  MimeFsOpen *req = &walk->Open;
  if (dir_chars > RTL_NUMBER_OF(req->path) ||
      leaf_chars > RTL_NUMBER_OF(walk->Typed)) {
    return FALSE;
  }
  memset(req, 0, sizeof(*req));
  req->volume = volume;
  req->flags = MIME_FS_OPEN_READ | MIME_FS_OPEN_DIRECTORY |
    MIME_FS_OPEN_NO_ACCESS_TIME;
  req->disposition = MIME_FS_DISP_OPEN;
  req->path_chars = dir_chars;
  memcpy(req->path, dir, dir_chars * sizeof(WCHAR));
  if (HalHypercallUnlocked(MIME_HC_FS_OPEN, HalPhysicalOf(req), 0, 0, 0, 0, 0,
                           nullptr) != MIME_HC_STATUS_OK ||
      !req->handle_out) {
    return FALSE;
  }

  ULONG bytes = leaf_chars * sizeof(WCHAR);
  memcpy(walk->Typed, leaf, bytes);
  memcpy(walk->Pattern, leaf, bytes);
#if defined(__aarch64__)
  /* a mac answers a plain name in the typed letters, a wildcard lists. */
  walk->Pattern[0] = '?';
#endif
  BOOLEAN found = FALSE, exact = FALSE;
  ULONG index = 0;
  while (!exact) {
    ULONG64 got = 0;
    ULONG64 hs = HalHypercallUnlocked(
      MIME_HC_FS_READDIR, req->handle_out, index, HalPhysicalOf(walk->Batch),
      DIR_BATCH, HalPhysicalOf(walk->Pattern), leaf_chars, &got);
    if (hs != MIME_HC_STATUS_OK || !got || got > DIR_BATCH) {
      break;
    }
    for (ULONG i = 0; i < (ULONG)got && !exact; i++) {
      const MimeFsDirEntry *de = &walk->Batch[i];
      if (de->name_chars != leaf_chars) {
        continue;
      }
      /* a linux host may hold names that differ only in case. */
      exact = !memcmp(de->name, walk->Typed, bytes);
      if (exact || (!found && name_matches(walk->Typed, leaf_chars, de->name,
                                           leaf_chars))) {
        memcpy(leaf, de->name, bytes);
        found = TRUE;
      }
    }
    index += (ULONG)got;
    if (got < DIR_BATCH) {
      break;
    }
  }
  HalHypercallUnlocked(MIME_HC_FS_CLOSE, req->handle_out, 0, 0, 0, 0, 0,
                       nullptr);
  return found;
}

/* what is missing or out of reach keeps the typed letters from there on. */
static void stored_path(ULONG volume, PWCHAR name, ULONG chars)
{
  NAME_WALK *walk = MmAllocateContiguousPages(sizeof(*walk));
  if (!walk) {
    return;
  }
  ULONG at = 0;
  for (;;) {
    ULONG dir = at;
    while (at < chars && name[at] == '\\') {
      at++;
    }
    ULONG end = at;
    while (end < chars && name[end] != '\\') {
      end++;
    }
    if (end == at || !at ||
        !stored_leaf(walk, volume, name, dir ? dir : 1u, name + at,
                     end - at)) {
      break;
    }
    at = end;
  }
  MmFreeContiguousPages(walk, sizeof(*walk));
}

static BOOLEAN rom_spelling(const MimeRomEntry *rom, PWCHAR name, ULONG chars)
{
  if (chars > sizeof(rom->path) ||
      (chars < sizeof(rom->path) && rom->path[chars])) {
    return FALSE;
  }
  for (ULONG i = 0; i < chars; i++) {
    if (fold((WCHAR)(UCHAR)rom->path[i]) != fold(name[i])) {
      return FALSE;
    }
  }
  for (ULONG i = 0; i < chars; i++) {
    name[i] = (WCHAR)(UCHAR)rom->path[i];
  }
  return TRUE;
}

/* the opened name in the letters the volume keeps, in pool. */
static PWCHAR normalized_name(const MIMEFS_VOLUME *vol, const MIMEFS_FCB *fcb,
                              PFILE_OBJECT file, PULONG bytes)
{
  FsWbNameLock();
  ULONG length = file->FileName.Length;
  PWCHAR name = ExAllocatePool2(POOL_FLAG_NON_PAGED, length + sizeof(WCHAR),
                                KI_TAG('N', 't', 'f', 's'));
  if (name) {
    memcpy(name, file->FileName.Buffer, length);
  }
  FsWbNameUnlock();
  if (!name) {
    return nullptr;
  }
  *bytes = length;

  ULONG chars = length / sizeof(WCHAR);
  while (chars > 1 && name[chars - 1] == '\\') {
    chars--;
  }
  PCWSTR spelling = nullptr;
  if (vol->Esp) {
    const ESP_NODE *node = esp_find(name, chars);
    spelling = node ? node->Path : nullptr;
  }
  else if (!fcb->Rom) {
    stored_path(fcb->Volume, name, chars);
  }
  else if (!rom_spelling(fcb->Rom, name, chars)) {
    vulkan_icd_dll_alias(name, chars, &spelling);
  }
  if (spelling) {
    memcpy(name, spelling, chars * sizeof(WCHAR));
  }
  return name;
}

static NTSTATUS NTAPI mimefs_directory(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_FCB *fcb = stack->FileObject->FsContext;
    if (stack->MinorFunction != IRP_MN_QUERY_DIRECTORY)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    if (!fcb || !fcb->Directory)
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    FILE_INFORMATION_CLASS klass = stack->Parameters.QueryDirectory.FileInformationClass;
    if (!entry_size(klass, 0))
        return complete(irp, STATUS_INVALID_INFO_CLASS, 0);

    BOOLEAN first_query = fcb->Pattern.Buffer == nullptr;
    if ((stack->Flags & SL_RESTART_SCAN) || first_query) {
        fcb->DirIndex = 0;
        fcb->BatchCount = 0; /* the host lists the directory again for index 0. */
        fcb->BatchEof = FALSE;
        fcb->HostFiltered = FALSE;
        fcb->RomIndex = 0;
        fcb->HostDone = FALSE;
        fcb->DotIndex = 0;
        fcb->DotQueried = FALSE;
        fcb->DotsDone = fcb->IsRoot;
        /* the listing's sizes come from the host: flush buffered writes for files of this directory first. */
        if (!fcb->EspNode)
            FsWbSyncPath(fcb->Volume, &stack->FileObject->FileName, TRUE);
    }
    PUNICODE_STRING pattern = stack->Parameters.QueryDirectory.FileName;
    if (pattern && pattern->Length) {
        ULONG n = pattern->Length / sizeof(WCHAR);
        if (n > RTL_NUMBER_OF(fcb->PatternBuffer))
            n = RTL_NUMBER_OF(fcb->PatternBuffer);
        if (fcb->HostFiltered &&
            (fcb->Pattern.Length != (USHORT)(n * sizeof(WCHAR)) ||
             memcmp(fcb->PatternBuffer, pattern->Buffer, n * sizeof(WCHAR)) != 0)) {
            fcb->DirIndex = 0;
            fcb->BatchCount = 0;
            fcb->BatchEof = FALSE;
            fcb->HostFiltered = FALSE;
            fcb->HostDone = FALSE;
        }
        memcpy(fcb->PatternBuffer, pattern->Buffer, n * sizeof(WCHAR));
        fcb->Pattern.Buffer = fcb->PatternBuffer;
        fcb->Pattern.Length = (USHORT)(n * sizeof(WCHAR));
    } else if (first_query) {
        fcb->PatternBuffer[0] = '*';
        fcb->Pattern.Buffer = fcb->PatternBuffer;
        fcb->Pattern.Length = sizeof(WCHAR);
    }
    ULONG plen = fcb->Pattern.Length / sizeof(WCHAR);

    MimeFsDirEntry *de = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MimeFsDirEntry), KI_TAG('N', 't', 'f', 's'));
    if (!de)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    PCUNICODE_STRING dir = &stack->FileObject->FileName;
    BOOLEAN has_rom = fcb->Volume == MIME_FS_VOLUME_SYSTEM && rom_dir_has_children(dir);
    PUCHAR out = irp->UserBuffer;
    ULONG length = stack->Parameters.QueryDirectory.Length;
    ULONG used = 0, last = (ULONG)-1, count = 0;
    BOOLEAN single = (stack->Flags & SL_RETURN_SINGLE_ENTRY) != 0;
    NTSTATUS status = STATUS_SUCCESS;

    for (;;) {
        const WCHAR *name;
        ULONG name_chars;
        static const WCHAR dot[] = L"..";
        ULONG index;
        if (!fcb->DotsDone) {
            name = dot;
            name_chars = fcb->DotIndex + 1;
            if (!name_matches(fcb->Pattern.Buffer, plen, name, name_chars)) {
                if (++fcb->DotIndex == 2)
                    fcb->DotsDone = TRUE;
                continue;
            }
            if (fcb->EspNode) {
                esp_info(fcb->EspNode, &de->info);
            }
            else if (!fcb->DotQueried) {
                HalHypercallUnlocked(MIME_HC_FS_QUERY, fcb->HostHandle, HalPhysicalOf(&de->info), 0, 0, 0, 0, nullptr);
                fcb->DotInfo = de->info;
                fcb->DotQueried = TRUE;
            } else {
                de->info = fcb->DotInfo;
            }
            index = fcb->DirIndex;
        } else if (fcb->EspNode) {
            const ESP_NODE *child = nullptr;
            while (fcb->DirIndex < RTL_NUMBER_OF(g_esp_nodes)) {
                const ESP_NODE *cand = &g_esp_nodes[fcb->DirIndex];
                if (cand->ParentId == fcb->EspNode->Id) {
                    if (!cand->RomPath || HalRomFind(cand->RomPath, (ULONG)wcslen(cand->RomPath))) {
                        child = cand;
                        break;
                    }
                }
                fcb->DirIndex++;
            }
            if (!child)
                break;
            name = child->Name;
            name_chars = (ULONG)wcslen(name);
            index = fcb->DirIndex;
            if (!name_matches(fcb->Pattern.Buffer, plen, name, name_chars)) {
                fcb->DirIndex++;
                continue;
            }
            esp_info(child, &de->info);
        } else if (!fcb->HostDone) {
            if (!host_dir_entry(fcb, fcb->DirIndex, de)) {
                fcb->HostDone = TRUE;
                continue;
            }
            name = de->name;
            name_chars = de->name_chars;
            index = fcb->DirIndex;
            if (!name_matches(fcb->Pattern.Buffer, plen, name, name_chars) ||
                (has_rom && shadowed_by_rom(dir, name, name_chars))) {
                fcb->DirIndex++;
                continue;
            }
        } else {
            if (!has_rom)
                break;
            const MimeRomEntry *rom = HalRomEntry(fcb->RomIndex);
            if (!rom)
                break;
            name_chars = rom_child(dir, rom, de->name, RTL_NUMBER_OF(de->name));
            if (!name_chars || !name_matches(fcb->Pattern.Buffer, plen, de->name, name_chars) ||
                rom_host_file_exists(fcb->Volume, rom)) {
                fcb->RomIndex++;
                continue;
            }
            rom_info(rom, &de->info);
            name = de->name;
            index = 0x80000000u | fcb->RomIndex;
        }
        ULONG size = entry_size(klass, name_chars * sizeof(WCHAR));
        ULONG aligned = (used + 7) & ~7u;
        if (aligned + size > length) {
            if (count == 0)
                status = STATUS_BUFFER_OVERFLOW;
            break;
        }
        if (last != (ULONG)-1)
            *(PULONG)(out + last) = aligned - last;
        write_entry(out + aligned, klass, &de->info, name, name_chars * sizeof(WCHAR), index);
        last = aligned;
        used = aligned + size;
        count++;
        if (!fcb->DotsDone) {
            if (++fcb->DotIndex == 2)
                fcb->DotsDone = TRUE;
        } else if (!fcb->HostDone) {
            fcb->DirIndex++;
        } else {
            fcb->RomIndex++;
        }
        if (single)
            break;
    }
    ExFreePool(de);
    if (count == 0 && status == STATUS_SUCCESS)
        status = first_query ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
    return complete(irp, status, used);
}

static NTSTATUS NTAPI mimefs_query_volume(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    PUCHAR out = irp->UserBuffer;
    ULONG length = stack->Parameters.QueryVolume.Length;
    if (vol->Control && stack->Parameters.QueryVolume.FsInformationClass != FileFsDeviceInformation)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    switch ((ULONG)stack->Parameters.QueryVolume.FsInformationClass) {
    case FileFsDeviceInformation:
        if (length < sizeof(FILE_FS_DEVICE_INFORMATION))
            return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        ((PFILE_FS_DEVICE_INFORMATION)out)->DeviceType =
            vol->Control ? device->DeviceType
                         : (device->DeviceType == FILE_DEVICE_CD_ROM ? FILE_DEVICE_CD_ROM : FILE_DEVICE_DISK);
        ((PFILE_FS_DEVICE_INFORMATION)out)->Characteristics = device->Characteristics;
        return complete(irp, STATUS_SUCCESS, sizeof(FILE_FS_DEVICE_INFORMATION));
    case FileFsAttributeInformation: {
      static const WCHAR ntfs[] = L"NTFS";
      static const WCHAR fat32[] = L"FAT32";
      const WCHAR *fs = vol->Esp ? fat32 : ntfs;
      ULONG fs_bytes = vol->Esp
        ? (ULONG)(sizeof(fat32) - sizeof(WCHAR))
        : (ULONG)(sizeof(ntfs) - sizeof(WCHAR));
      if (length < 12)
        return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
      if (vol->Esp) {
        ((PULONG)out)[0] = 0x00000002u | 0x00000004u;
      }
      else {
        ((PULONG)out)[0] = 0x03E700FFu;
        if (vol->DriveFlags & MIME_FS_DRIVE_READ_ONLY)
          ((PULONG)out)[0] |= FILE_READ_ONLY_VOLUME;
      }
      ((PULONG)out)[1] = 255;
      ((PULONG)out)[2] = fs_bytes;
      ULONG copy = length - 12 < fs_bytes ? length - 12 : fs_bytes;
      memcpy(out + 12, fs, copy);
      return complete(irp,
                      copy == fs_bytes ? STATUS_SUCCESS
                                       : STATUS_BUFFER_OVERFLOW,
                      12 + copy);
    }
    case FileFsVolumeInformation: {
      /* creation time, serial, label length, supports objects, label. */
      ULONG label_bytes = (ULONG)(wcslen(vol->Label) * sizeof(WCHAR));
      if (length < 18)
        return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
      memset(out, 0, 18);
      ULONG64 base = rom_base_filetime();
      ULONG64 delta = (vol->Esp ? 1200000000ull : 600000000ull) +
                      (ULONG64)(vol->Serial & 0xFFFFu) * 10000000ull;
      *(PULONG64)(out + 0) = base > delta ? base - delta : base;
      *(PULONG)(out + 8) = vol->Serial;
      *(PULONG)(out + 12) = label_bytes;
      out[16] = vol->Esp ? 0 : 1;
      ULONG copy = length - 18 < label_bytes ? length - 18 : label_bytes;
      memcpy(out + 18, vol->Label, copy);
      return complete(irp,
                      copy == label_bytes ? STATUS_SUCCESS
                                          : STATUS_BUFFER_OVERFLOW,
                      18 + copy);
    }
    case 8: { /* FileFsObjectIdInformation */
      if (length < 64)
        return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
      memset(out, 0, 64);
      if (vol->Esp)
        gpt_guid(vol, out, 2);
      else if (vol->HostVolume >= MIME_FS_VOLUME_DRIVE)
        extra_drive_guid(vol, out);
      else
        gpt_guid(vol, out, 4);
      return complete(irp, STATUS_SUCCESS, 64);
    }
    case 11: { /* FileFsSectorSizeInformation */
      if (length < 28)
        return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
      const MimeBootDrive *d = vol_drive(vol);
      ULONG logical = drive_sector_size(d);
      ULONG phys = d->physical_sector_size ? d->physical_sector_size : 4096u;
      if (phys < logical)
        phys = logical;
      PULONG p = (PULONG)out;
      p[0] = logical;
      p[1] = phys;
      p[2] = phys;
      p[3] = phys;
      p[4] = 0x03u;
      p[5] = 0;
      p[6] = 0;
      return complete(irp, STATUS_SUCCESS, 28);
    }
    case FileFsSizeInformation:
    case FileFsFullSizeInformation:
    case FileFsFullSizeInformationEx: {
        FS_INFORMATION_CLASS klass = stack->Parameters.QueryVolume.FsInformationClass;
        ULONG need = klass == FileFsSizeInformation ? 24 : klass == FileFsFullSizeInformation ? 32
                                                                                                : sizeof(FILE_FS_FULL_SIZE_INFORMATION_EX);
        if (length < need)
            return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        MimeFsVolumeInfo volume;
        MIMEFS_FCB *fcb = stack->FileObject ? stack->FileObject->FsContext : nullptr;
        /* the size is that of the host file system the file is on. */
        if (fcb && !fcb->Rom && !fcb->EspNode && !NT_SUCCESS(ensure_host(fcb, stack->FileObject)))
            fcb = nullptr;
        NTSTATUS status = volume_size(vol, fcb ? fcb->HostHandle : 0, &volume);
        if (!NT_SUCCESS(status))
            return complete(irp, status, 0);
        ULONG sectors = volume.bytes_per_unit / 512;
        if (klass == FileFsFullSizeInformationEx) {
            /* the units not in use are free, those the host keeps for root are the reserved ones. */
            PFILE_FS_FULL_SIZE_INFORMATION_EX ex = (PFILE_FS_FULL_SIZE_INFORMATION_EX)out;
            memset(ex, 0, sizeof(*ex));
            ex->ActualTotalAllocationUnits = ex->CallerTotalAllocationUnits = volume.total_units;
            ex->ActualAvailableAllocationUnits = ex->CallerAvailableAllocationUnits = volume.available_units;
            ex->UsedAllocationUnits = volume.total_units - volume.free_units;
            ex->TotalReservedAllocationUnits = volume.free_units - volume.available_units;
            ex->SectorsPerAllocationUnit = sectors;
            ex->BytesPerSector = 512;
            return complete(irp, STATUS_SUCCESS, need);
        }
        PLARGE_INTEGER v = (PLARGE_INTEGER)out;
        v[0].QuadPart = (LONGLONG)volume.total_units;
        if (need == 32) {
            v[1].QuadPart = (LONGLONG)volume.available_units;
            v[2].QuadPart = (LONGLONG)volume.free_units;
            ((PULONG)(out + 24))[0] = sectors;
            ((PULONG)(out + 24))[1] = 512;
        } else {
            v[1].QuadPart = (LONGLONG)volume.free_units;
            ((PULONG)(out + 16))[0] = sectors;
            ((PULONG)(out + 16))[1] = 512;
        }
        return complete(irp, STATUS_SUCCESS, need);
    }
    default:
        return complete(irp, STATUS_INVALID_INFO_CLASS, 0);
    }
}

/* a new label lasts as long as the machine runs: the host keeps no label of a volume to change. */
static NTSTATUS NTAPI mimefs_set_volume(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    PUCHAR in = irp->UserBuffer;
    ULONG length = stack->Parameters.QueryVolume.Length;
    if (stack->Parameters.QueryVolume.FsInformationClass != FileFsLabelInformation)
        return complete(irp, STATUS_INVALID_INFO_CLASS, 0);
    if (length < sizeof(ULONG))
        return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
    ULONG bytes = ((PFILE_FS_LABEL_INFORMATION)in)->VolumeLabelLength;
    if (bytes > length - FIELD_OFFSET(FILE_FS_LABEL_INFORMATION, VolumeLabel))
        return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
    ULONG chars = bytes / sizeof(WCHAR);
    if (chars >= RTL_NUMBER_OF(vol->Label))
        return complete(irp, STATUS_INVALID_VOLUME_LABEL, 0);
    memcpy(vol->Label, ((PFILE_FS_LABEL_INFORMATION)in)->VolumeLabel, chars * sizeof(WCHAR));
    vol->Label[chars] = 0;
    return complete(irp, STATUS_SUCCESS, 0);
}

/* the whole descriptor as a reference in the information, see IopGetFileSecurity. */
static NTSTATUS NTAPI mimefs_query_security(PDEVICE_OBJECT device, PIRP irp)
{
    PFILE_OBJECT file = IoGetCurrentIrpStackLocation(irp)->FileObject;
    MIMEFS_FCB *fcb = file->FsContext;
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    if (!fcb)
        return complete(irp, STATUS_INVALID_HANDLE, 0);
    SD_BLOB *sd;
    NTSTATUS status = (fcb->Rom || fcb->EspNode) ? MimeFsRomSecurity(&sd)
                               : MimeFsEffectiveSecurity(vol->HostVolume, fcb->HostHandle, &file->FileName, 0,
                                                         fcb->Directory, &sd);
    return complete(irp, status, NT_SUCCESS(status) ? (ULONG_PTR)sd : 0);
}

static NTSTATUS NTAPI mimefs_set_security(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_FCB *fcb = stack->FileObject->FsContext;
    if (!fcb)
        return complete(irp, STATUS_INVALID_HANDLE, 0);
    /* the files the machine ships are read only. */
    if (fcb->Rom || fcb->EspNode)
        return complete(irp, STATUS_ACCESS_DENIED, 0);
    return complete(irp, MimeFsStoreSecurity(fcb->HostHandle, stack->Parameters.Others.Argument1), 0);
}

/*
 * the storage ioctls a fingerprint of the machine reads: the device number, the descriptor of the nvme drive
 * the reference machine ships, its geometry and the extents of the volume. a volume has no bus of its own, so the
 * answers name the drive the way stornvme reports one.
 */
#define IOCTL_STORAGE_QUERY_PROPERTY 0x002D1400u
#define IOCTL_STORAGE_GET_DEVICE_NUMBER 0x002D1080u
#define IOCTL_STORAGE_CHECK_VERIFY 0x002D4800u
#define IOCTL_DISK_GET_DRIVE_GEOMETRY_EX 0x000700A0u
#define IOCTL_DISK_GET_DRIVE_LAYOUT_EX 0x00070050u
#define IOCTL_DISK_GET_LENGTH_INFO 0x0007405Cu
#define IOCTL_DISK_GET_PARTITION_INFO_EX 0x00070048u
#define IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS 0x00560000u
#define IOCTL_VOLUME_QUERY_VOLUME_NUMBER 0x0056001Cu
#define IOCTL_VOLUME_GET_GPT_ATTRIBUTES 0x00560038u

typedef struct MIMEFS_DEVICE_NUMBER {
    ULONG DeviceType;
    ULONG DeviceNumber;
    ULONG PartitionNumber;
} MIMEFS_DEVICE_NUMBER;

typedef struct MIMEFS_DEVICE_DESCRIPTOR {
    ULONG Version;
    ULONG Size;
    UCHAR DeviceType;
    UCHAR DeviceTypeModifier;
    BOOLEAN RemovableMedia;
    BOOLEAN CommandQueueing;
    ULONG VendorIdOffset;
    ULONG ProductIdOffset;
    ULONG ProductRevisionOffset;
    ULONG SerialNumberOffset;
    ULONG BusType;
    ULONG RawPropertiesLength;
    UCHAR RawDeviceProperties[1];
} MIMEFS_DEVICE_DESCRIPTOR;

typedef struct MIMEFS_ADAPTER_DESCRIPTOR {
    ULONG Version;
    ULONG Size;
    ULONG MaximumTransferLength;
    ULONG MaximumPhysicalPages;
    ULONG AlignmentMask;
    BOOLEAN AdapterUsesPio;
    BOOLEAN AdapterScansDown;
    BOOLEAN CommandQueueing;
    BOOLEAN AcceleratedTransfer;
    UCHAR BusType;
    USHORT BusMajorVersion;
    USHORT BusMinorVersion;
    UCHAR SrbType;
    UCHAR AddressType;
} MIMEFS_ADAPTER_DESCRIPTOR;

typedef struct MIMEFS_DISK_GEOMETRY {
    LONGLONG Cylinders;
    ULONG MediaType;
    ULONG TracksPerCylinder;
    ULONG SectorsPerTrack;
    ULONG BytesPerSector;
} MIMEFS_DISK_GEOMETRY;

/* the size of the host file system holding the file, the volume root when host is 0. */
static NTSTATUS volume_size(MIMEFS_VOLUME *vol, ULONG64 host, MimeFsVolumeInfo *out)
{
    if (vol->Esp) {
      out->bytes_per_unit = 1024u;
      out->total_units = (395263ull - 208896ull + 1ull) / 2ull;
      out->free_units = out->total_units - 10240ull;
      out->available_units = out->free_units;
      return STATUS_SUCCESS;
    }
    MimeFsVolumeInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), KI_TAG('F', 's', 'V', 'l'));
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = host_status(HalHypercallUnlocked(MIME_HC_FS_VOLUME_QUERY, vol->HostVolume, HalPhysicalOf(info), host, 0,
                                                       0, 0, nullptr), FALSE);
    if (NT_SUCCESS(status) && (!info->bytes_per_unit || info->bytes_per_unit % 512 || info->total_units > INT64_MAX ||
                               info->available_units > info->free_units || info->free_units > info->total_units))
        status = STATUS_UNSUCCESSFUL;
    if (NT_SUCCESS(status))
        *out = *info;
    ExFreePool(info);
    return status;
}

static NTSTATUS volume_bytes(MIMEFS_VOLUME *vol, ULONGLONG *bytes)
{
  if (vol->Esp) {
    *bytes = (395263ull - 208896ull + 1ull) * 512ull;
    return STATUS_SUCCESS;
  }
  MimeFsVolumeInfo info;
  NTSTATUS status = volume_size(vol, 0, &info);
  if (NT_SUCCESS(status))
    *bytes = info.total_units * info.bytes_per_unit;
  return status;
}

static const MimeBootDrive *vol_drive(const MIMEFS_VOLUME *vol)
{
  if (vol && vol->HasDrive)
    return &vol->Drive;
  if (vol && vol->HostVolume == MIME_FS_VOLUME_SYSTEM)
    return &HalBootInfo->drive;
  if (vol && vol->HostVolume >= MIME_FS_VOLUME_DRIVE)
    return &vol->Drive;
  return &HalBootInfo->drive;
}

static void drive_serial(const MimeBootDrive *d, PUCHAR out)
{
  ULONG n = (ULONG)strlen(d->serial);
  if (n > 31)
    n = 31;
  memcpy(out, d->serial, n);
  out[n] = 0;
}

static const char *drive_model(const MimeBootDrive *d)
{
  return d->model;
}

static const char *drive_firmware(const MimeBootDrive *d)
{
  return d->firmware;
}

static ULONGLONG drive_size_bytes(MIMEFS_VOLUME *vol, const MimeBootDrive *d)
{
  if (d->size_bytes)
    return d->size_bytes;
  ULONGLONG bytes = 0;
  if (vol && NT_SUCCESS(volume_bytes(vol, &bytes)))
    return bytes;
  return 0;
}

static ULONG drive_sector_size(const MimeBootDrive *d)
{
  return d->sector_size ? d->sector_size : 512u;
}

static UCHAR drive_bus_type(const MimeBootDrive *d)
{
  if (d->bus_type)
    return d->bus_type;
  return d->is_nvme ? 0x11 : 0x0B;
}

static const char *drive_vendor_id(UCHAR bus)
{
  switch (bus) {
  case 0x11:
    return "NVMe    ";
  case 0x07:
    return "USB     ";
  case 0x0D:
  case 0x0C:
    return "MMC     ";
  case 0x01:
    return "SCSI    ";
  case 0x0E:
    return "Msft    ";
  default:
    return "ATA     ";
  }
}

#define SMART_GET_VERSION 0x00074080u
#define SMART_RCV_DRIVE_DATA 0x0007C088u

#define STORAGE_DEVICE_PROPERTY 0u
#define STORAGE_ADAPTER_PROPERTY 1u
#define STORAGE_DEVICE_ID_PROPERTY 2u
#define STORAGE_DEVICE_WRITE_CACHE_PROPERTY 3u
#define STORAGE_ACCESS_ALIGNMENT_PROPERTY 6u
#define STORAGE_DEVICE_SEEK_PENALTY_PROPERTY 7u
#define STORAGE_DEVICE_TRIM_PROPERTY 8u
#define STORAGE_ADAPTER_PROTOCOL_SPECIFIC_PROPERTY 49u
#define STORAGE_DEVICE_PROTOCOL_SPECIFIC_PROPERTY 50u
#define STORAGE_ADAPTER_TEMPERATURE_PROPERTY 51u
#define STORAGE_DEVICE_TEMPERATURE_PROPERTY 52u
#define STORAGE_TEMPERATURE_NOT_REPORTED ((SHORT)0x8000)

typedef struct MIMEFS_WRITE_CACHE_PROPERTY {
  ULONG Version;
  ULONG Size;
  ULONG WriteCacheType;
  ULONG WriteCacheEnabled;
  ULONG WriteCacheChangeable;
  ULONG WriteThroughSupported;
  BOOLEAN FlushCacheSupported;
  BOOLEAN UserDefinedPowerProtection;
  BOOLEAN NVCacheEnabled;
} MIMEFS_WRITE_CACHE_PROPERTY;
MIME_STATIC_ASSERT(sizeof(MIMEFS_WRITE_CACHE_PROPERTY) == 28,
                   "STORAGE_WRITE_CACHE_PROPERTY size");

typedef struct MIMEFS_TEMPERATURE_INFO {
  USHORT Index;
  SHORT Temperature;
  SHORT OverThreshold;
  SHORT UnderThreshold;
  BOOLEAN OverThresholdChangable;
  BOOLEAN UnderThresholdChangable;
  BOOLEAN EventGenerated;
  UCHAR Reserved0;
  ULONG Reserved1;
} MIMEFS_TEMPERATURE_INFO;
MIME_STATIC_ASSERT(sizeof(MIMEFS_TEMPERATURE_INFO) == 16,
                   "MIMEFS_TEMPERATURE_INFO size");

typedef struct MIMEFS_TEMPERATURE_DESCRIPTOR {
  ULONG Version;
  ULONG Size;
  SHORT CriticalTemperature;
  SHORT WarningTemperature;
  USHORT InfoCount;
  UCHAR Reserved0[2];
  ULONG Reserved1[2];
  MIMEFS_TEMPERATURE_INFO TemperatureInfo[3];
} MIMEFS_TEMPERATURE_DESCRIPTOR;
MIME_STATIC_ASSERT(offsetof(MIMEFS_TEMPERATURE_DESCRIPTOR, TemperatureInfo) ==
                       24,
                   "MIMEFS_TEMPERATURE_DESCRIPTOR header size");

static SHORT kelvin_to_celsius(ULONG kelvin)
{
  if (!kelvin)
    return STORAGE_TEMPERATURE_NOT_REPORTED;
  return (SHORT)((LONG)kelvin - 273);
}

#define IOCTL_ATA_PASS_THROUGH 0x0004D02Cu
#define IOCTL_ATA_PASS_THROUGH_DIRECT 0x0004D030u
#define IOCTL_STORAGE_PROTOCOL_COMMAND 0x002DD3C0u
#define ATA_FLAGS_DATA_IN 0x02u
#define ATA_FLAGS_DATA_OUT 0x04u

#define ATA_CMD_IDENTIFY 0xECu
#define ATA_CMD_SMART 0xB0u
#define ATA_CMD_CHECK_POWER 0xE5u
#define ATA_SUBCMD_SMART_READ_DATA 0xD0u
#define ATA_SUBCMD_SMART_READ_THRESHOLDS 0xD1u
#define ATA_SUBCMD_SMART_RETURN_STATUS 0xDAu

#define NVME_OPCODE_GET_LOG_PAGE 0x02u
#define NVME_OPCODE_IDENTIFY 0x06u
#define NVME_CNS_NAMESPACE 0x00u
#define NVME_CNS_CONTROLLER 0x01u
#define NVME_LOG_PAGE_SMART_HEALTH 0x02u
#define NVME_PROTOCOL_TYPE 0x03u

typedef struct MIMEFS_ATA_PASS {
    USHORT Length;
    USHORT AtaFlags;
    UCHAR PathId;
    UCHAR TargetId;
    UCHAR Lun;
    UCHAR ReservedAsUchar;
    ULONG DataTransferLength;
    ULONG TimeOutValue;
    ULONG ReservedAsUlong;
    ULONG_PTR DataBufferOffset;
    UCHAR PreviousTaskFile[8];
    UCHAR CurrentTaskFile[8];
} MIMEFS_ATA_PASS;

typedef struct MIMEFS_ATA_PASS_DIRECT {
  USHORT Length;
  USHORT AtaFlags;
  UCHAR PathId;
  UCHAR TargetId;
  UCHAR Lun;
  UCHAR ReservedAsUchar;
  ULONG DataTransferLength;
  ULONG TimeOutValue;
  ULONG ReservedAsUlong;
  PVOID DataBuffer;
  UCHAR PreviousTaskFile[8];
  UCHAR CurrentTaskFile[8];
} MIMEFS_ATA_PASS_DIRECT;

typedef struct MIMEFS_ATA_PASS32 {
  USHORT Length;
  USHORT AtaFlags;
  UCHAR PathId;
  UCHAR TargetId;
  UCHAR Lun;
  UCHAR ReservedAsUchar;
  ULONG DataTransferLength;
  ULONG TimeOutValue;
  ULONG ReservedAsUlong;
  ULONG DataBufferOffset;
  UCHAR PreviousTaskFile[8];
  UCHAR CurrentTaskFile[8];
} MIMEFS_ATA_PASS32;

typedef struct MIMEFS_STORAGE_PROPERTY_QUERY {
    ULONG PropertyId;
    ULONG QueryType;
    ULONG AdditionalParameters;
} MIMEFS_STORAGE_PROPERTY_QUERY;

typedef struct MIMEFS_PROTOCOL_SPECIFIC_DATA {
    ULONG ProtocolType;
    ULONG DataType;
    ULONG RequestValue;
    ULONG RequestSubValue;
    ULONG DataOffset;
    ULONG DataLength;
    ULONG FixedReturn;
    ULONG RequestSubValue2;
    ULONG RequestSubValue3;
    ULONG RequestSubValue4;
} MIMEFS_PROTOCOL_SPECIFIC_DATA;

typedef struct MIMEFS_PROTOCOL_DESCRIPTOR {
    ULONG Version;
    ULONG Size;
    MIMEFS_PROTOCOL_SPECIFIC_DATA Data;
} MIMEFS_PROTOCOL_DESCRIPTOR;

typedef struct MIMEFS_STORAGE_PROTOCOL_CMD {
    ULONG Version;
    ULONG Length;
    ULONG ProtocolType;
    ULONG Flags;
    ULONG ReturnStatus;
    ULONG ErrorCode;
    ULONG CommandLength;
    ULONG ErrorInfoLength;
    ULONG DataToDeviceTransferLength;
    ULONG DataFromDeviceTransferLength;
    ULONG TimeOutValue;
    ULONG ErrorInfoOffset;
    ULONG DataToDeviceBufferOffset;
    ULONG DataFromDeviceBufferOffset;
    ULONG CommandSpecific;
    ULONG Reserved0;
    ULONG FixedProtocolReturnData;
    ULONG FixedProtocolReturnData2;
    ULONG Reserved1[2];
    UCHAR Command[1];
} MIMEFS_STORAGE_PROTOCOL_CMD;

static void copy_padded(PUCHAR dst, ULONG width, const char *src)
{
    memset(dst, ' ', width);
    ULONG n = (ULONG)strlen(src);
    if (n > width)
        n = width;
    memcpy(dst, src, n);
}

static void copy_ata_string(PUCHAR dst, ULONG width, const char *src)
{
    copy_padded(dst, width, src);
    for (ULONG i = 0; i + 1 < width; i += 2) {
        UCHAR tmp = dst[i];
        dst[i] = dst[i + 1];
        dst[i + 1] = tmp;
    }
}

/* standard ATA IDENTIFY DEVICE 512-byte response with word-swapped strings and valid checksum. */
static void drive_identify(MIMEFS_VOLUME *vol, const MimeBootDrive *d,
                           PUCHAR out)
{
  char serial[32];
  drive_serial(d, (PUCHAR)serial);
  memset(out, 0, 512);
  *(USHORT *)(out + 0) = 0x0040;
  copy_ata_string(out + 20, 20, serial);
  copy_ata_string(out + 46, 8, drive_firmware(d));
  copy_ata_string(out + 54, 40, drive_model(d));
  *(USHORT *)(out + 98) = 0x0300;
  ULONGLONG sectors = drive_size_bytes(vol, d) / 512ull;
  *(ULONG *)(out + 120) =
      sectors > 0x0FFFFFFFull ? 0x0FFFFFFFu : (ULONG)sectors;
  *(USHORT *)(out + 160) = 0x07FE;
  *(USHORT *)(out + 164) = 0x0001;
  *(USHORT *)(out + 166) = 0x4400;
  *(USHORT *)(out + 170) = 0x0001;
  *(USHORT *)(out + 172) = 0x0400;
  *(ULONGLONG *)(out + 200) = sectors;
  *(USHORT *)(out + 212) = 0x4000;
  if (!d->rotational)
    *(USHORT *)(out + 434) = 0x0001;
  out[510] = 0xA5;
  UCHAR sum = 0;
  for (ULONG i = 0; i < 511; i++)
    sum += out[i];
  out[511] = (UCHAR)(0 - sum);
}

static void smart_baseline(const MIMEFS_VOLUME *vol, const MimeBootDrive *d,
                           ULONGLONG *hours, ULONGLONG *cycles, UCHAR *pct)
{
  ULONG h = vol ? vol->Serial : 0x5A3C9E17u;
  if (d) {
    for (ULONG i = 0; i < sizeof(d->serial) && d->serial[i]; i++)
      h = h * 33u ^ (UCHAR)d->serial[i];
  }
  if (!h)
    h = 0x3F2189A5u;
  ULONGLONG base_cycles = 140ull + (h % 520u);
  ULONGLONG base_hours = 960ull + ((h >> 9) % 4200u);
  ULONGLONG uptime = (ULONGLONG)(KeQueryInterruptTime() / 36000000000ull);
  *cycles = base_cycles;
  *hours = base_hours + uptime;
  ULONGLONG used = 1ull + (*hours / 2400ull);
  *pct = (UCHAR)(used > 35ull ? 35ull : used);
}

static void drive_smart(const MIMEFS_VOLUME *vol, const MimeBootDrive *d,
                        PUCHAR out)
{
  memset(out, 0, 512);
  *(USHORT *)out = 0x0010;
  UCHAR temp_c = d->temp_kelvin > 273 ? (UCHAR)(d->temp_kelvin - 273) : 34u;
  ULONGLONG hours = 0, cycles = 0;
  UCHAR pct = 0;
  smart_baseline(vol, d, &hours, &cycles, &pct);
  if (d->smart_valid) {
    if (d->smart_power_on_hours)
      hours = d->smart_power_on_hours;
    if (d->smart_power_cycles)
      cycles = d->smart_power_cycles;
  }
  struct {
    UCHAR Id, Flags;
    UCHAR Value, Worst;
    UCHAR Raw[6];
  } attributes[] = {
    {0x01, 0x2F, 100, 100, {0}},
    {0x05, 0x33, 100, 100, {0}},
    {0x09, 0x32, 99, 99,
     {(UCHAR)hours, (UCHAR)(hours >> 8), (UCHAR)(hours >> 16),
      (UCHAR)(hours >> 24), 0, 0}},
    {0x0C, 0x32, 99, 99,
     {(UCHAR)cycles, (UCHAR)(cycles >> 8), (UCHAR)(cycles >> 16),
      (UCHAR)(cycles >> 24), 0, 0}},
    {0xC2, 0x22, temp_c && temp_c < 100 ? (UCHAR)(100 - temp_c) : 100,
     temp_c && temp_c < 100 ? (UCHAR)(100 - temp_c) : 100,
     {temp_c, 0, 0, 0, 0, 0}},
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(attributes); i++) {
    UCHAR *a = out + 2 + i * 12;
    a[0] = attributes[i].Id;
    *(USHORT *)(a + 1) = attributes[i].Flags;
    a[3] = attributes[i].Value;
    a[4] = attributes[i].Worst;
    memcpy(a + 5, attributes[i].Raw, 6);
  }
  *(USHORT *)(out + 370) = 0x0003;
  out[372] = 1;
  UCHAR sum = 0;
  for (ULONG i = 0; i < 511; i++)
    sum += out[i];
  out[511] = (UCHAR)(0 - sum);
}

static void drive_smart_thresholds(PUCHAR out)
{
    memset(out, 0, 512);
    *(USHORT *)out = 0x0010;
    static const struct {
        UCHAR Id;
        UCHAR Threshold;
    } thresholds[] = {{0x01, 0}, {0x05, 10}, {0x09, 0}, {0x0C, 0}, {0xC2, 0}};
    for (ULONG i = 0; i < RTL_NUMBER_OF(thresholds); i++) {
        UCHAR *a = out + 2 + i * 12;
        a[0] = thresholds[i].Id;
        a[1] = thresholds[i].Threshold;
    }
    UCHAR sum = 0;
    for (ULONG i = 0; i < 511; i++)
        sum += out[i];
    out[511] = (UCHAR)(0 - sum);
}

static void nvme_identify_controller(MIMEFS_VOLUME *vol,
                                     const MimeBootDrive *d, PUCHAR out)
{
  char serial[32];
  drive_serial(d, (PUCHAR)serial);
  memset(out, 0, 4096);
  *(USHORT *)out = d->vendor_id;
  *(USHORT *)(out + 2) = d->subsystem_vendor_id;
  copy_padded(out + 4, 20, serial);
  copy_padded(out + 24, 40, drive_model(d));
  copy_padded(out + 64, 8, drive_firmware(d));
  out[72] = 6u;
  if (d->has_eui) {
    out[73] = d->eui[2];
    out[74] = d->eui[1];
    out[75] = d->eui[0];
  }
  out[77] = 8u;
  *(USHORT *)(out + 78) = d->cntlid;
  *(ULONG *)(out + 80) = 0x00010400u;
  *(USHORT *)(out + 256) = 0x0006u;
  out[258] = 3u;
  out[259] = 3u;
  out[260] = 0x14u;
  out[261] = 0x0Eu;
  out[262] = 63u;
  out[263] = 0u;
  *(USHORT *)(out + 266) = (USHORT)d->wctemp_kelvin;
  *(USHORT *)(out + 268) = (USHORT)d->cctemp_kelvin;
  *(ULONGLONG *)(out + 280) = drive_size_bytes(vol, d);
  out[512] = 0x66u;
  out[513] = 0x44u;
  *(ULONG *)(out + 516) = 1u;
  *(USHORT *)(out + 520) = (USHORT)((d->trim_supported ? 0x0004u : 0u) | 0x10u);
  out[524] = 0x04u;
  out[525] = 0x01u;
  if (d->subsysnqn[0]) {
    ULONG n = (ULONG)strlen(d->subsysnqn);
    if (n > 255)
      n = 255;
    memcpy(out + 768, d->subsysnqn, n);
  }
}

static void nvme_identify_namespace(MIMEFS_VOLUME *vol,
                                    const MimeBootDrive *d, PUCHAR out)
{
  ULONG sector = drive_sector_size(d);
  ULONGLONG cap = drive_size_bytes(vol, d);
  ULONGLONG blocks = cap / sector;
  ULONG lbads = 9;
  while ((1u << lbads) < sector && lbads < 16)
    lbads++;
  memset(out, 0, 4096);
  *(ULONGLONG *)out = blocks;
  *(ULONGLONG *)(out + 8) = blocks;
  *(ULONGLONG *)(out + 16) = d->nuse_blocks ? d->nuse_blocks : blocks;
  *(ULONGLONG *)(out + 48) = cap;
  if (d->has_eui)
    memcpy(out + 120, d->eui, 8);
  *(ULONG *)(out + 128) = lbads << 16;
}

static void nvme_smart_log(MIMEFS_VOLUME *vol, const MimeBootDrive *d,
                           PUCHAR out)
{
  memset(out, 0, 512);
  ULONG64 reads = 0, read_bytes = 0, writes = 0, write_bytes = 0;
  if (vol) {
    for (ULONG i = 0; i < MIMEFS_MAX_CPUS; i++) {
      reads += vol->Counters[i].Reads;
      read_bytes += vol->Counters[i].ReadBytes;
      writes += vol->Counters[i].Writes;
      write_bytes += vol->Counters[i].WriteBytes;
    }
  }
  ULONGLONG uptime_hrs = (ULONGLONG)(KeQueryInterruptTime() / 36000000000ull);
  if (d->smart_valid) {
    out[0] = d->smart_critical_warning;
    *(USHORT *)(out + 1) = d->smart_temp_kelvin ? d->smart_temp_kelvin :
      (USHORT)d->temp_kelvin;
    out[3] = d->smart_avail_spare;
    out[4] = d->smart_avail_spare_thresh;
    out[5] = d->smart_percentage_used;
    *(ULONGLONG *)(out + 32) =
      d->smart_data_units_read + read_bytes / 512000ull;
    *(ULONGLONG *)(out + 48) =
      d->smart_data_units_written + write_bytes / 512000ull;
    *(ULONGLONG *)(out + 64) = d->smart_host_reads + reads;
    *(ULONGLONG *)(out + 80) = d->smart_host_writes + writes;
    *(ULONGLONG *)(out + 112) = d->smart_power_cycles;
    *(ULONGLONG *)(out + 128) = d->smart_power_on_hours + uptime_hrs;
    *(ULONGLONG *)(out + 144) = d->smart_unsafe_shutdowns;
    *(ULONGLONG *)(out + 160) = d->smart_media_errors;
    *(ULONGLONG *)(out + 176) = d->smart_err_log_entries;
    for (ULONG i = 0; i < 8; i++)
      *(USHORT *)(out + 200 + i * 2) = d->smart_temp_sensors[i];
    if (!*(USHORT *)(out + 200))
      *(USHORT *)(out + 200) = (USHORT)d->temp_sensor1_kelvin;
    if (!*(USHORT *)(out + 202))
      *(USHORT *)(out + 202) = (USHORT)d->temp_sensor2_kelvin;
    return;
  }
  if (d->temp_alarm)
    out[0] |= 0x02;
  ULONGLONG base_hours = 0, base_cycles = 0;
  UCHAR base_pct = 1u;
  smart_baseline(vol, d, &base_hours, &base_cycles, &base_pct);
  USHORT temp_k = d->temp_kelvin ? (USHORT)d->temp_kelvin : 311u;
  *(USHORT *)(out + 1) = temp_k;
  out[3] = 100u;
  out[4] = 10u;
  out[5] = base_pct;
  ULONGLONG base_units = base_hours * 4200ull;
  *(ULONGLONG *)(out + 32) =
    base_units + (read_bytes + 511999ull) / 512000ull;
  *(ULONGLONG *)(out + 48) =
    (base_units / 2ull) + (write_bytes + 511999ull) / 512000ull;
  *(ULONGLONG *)(out + 64) = base_hours * 18000ull + reads;
  *(ULONGLONG *)(out + 80) = base_hours * 9000ull + writes;
  *(ULONGLONG *)(out + 112) = base_cycles;
  *(ULONGLONG *)(out + 128) = base_hours;
  *(USHORT *)(out + 200) =
    d->temp_sensor1_kelvin ? (USHORT)d->temp_sensor1_kelvin : temp_k;
  *(USHORT *)(out + 202) = (USHORT)d->temp_sensor2_kelvin;
}

static NTSTATUS finish_descriptor(PIRP irp, const void *src, ULONG need, ULONG out_len)
{
    if (out_len < 8)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
    ULONG copy = out_len < need ? out_len : need;
    memcpy(irp->AssociatedIrp.SystemBuffer, src, copy);
    return complete(irp, STATUS_SUCCESS, copy);
}

static NTSTATUS nvme_protocol_query(PIRP irp, PIO_STACK_LOCATION stack,
                                    MIMEFS_VOLUME *vol, const MimeBootDrive *d,
                                    ULONG out_len, BOOLEAN compat_version)
{
  if (!d->is_nvme)
    return complete(irp, STATUS_NOT_SUPPORTED, 0);
  ULONG in = stack->Parameters.DeviceIoControl.InputBufferLength;
  PUCHAR raw = (PUCHAR)irp->AssociatedIrp.SystemBuffer;
  ULONG proto_off = 0;
  if (in >= 8 + sizeof(MIMEFS_PROTOCOL_SPECIFIC_DATA) &&
      *(ULONG *)(raw + 8) == NVME_PROTOCOL_TYPE)
    proto_off = 8;
  else if (in >= 12 + sizeof(MIMEFS_PROTOCOL_SPECIFIC_DATA) &&
           *(ULONG *)(raw + 12) == NVME_PROTOCOL_TYPE)
    proto_off = 12;
  else
    return complete(irp, STATUS_NOT_SUPPORTED, 0);

  MIMEFS_PROTOCOL_SPECIFIC_DATA command;
  memcpy(&command, raw + proto_off, sizeof(command));

  ULONG length = command.DataLength;
  UCHAR page[4096];
  if (command.DataType == 1) {
    length = 4096;
    if (command.RequestValue == NVME_CNS_CONTROLLER ||
        (command.RequestValue == NVME_OPCODE_IDENTIFY &&
         command.RequestSubValue == NVME_CNS_CONTROLLER))
      nvme_identify_controller(vol, d, page);
    else if (command.RequestValue == NVME_CNS_NAMESPACE ||
             (command.RequestValue == NVME_OPCODE_IDENTIFY &&
              command.RequestSubValue == NVME_CNS_NAMESPACE))
      nvme_identify_namespace(vol, d, page);
    else if (command.RequestValue == 2u ||
             (command.RequestValue == NVME_OPCODE_IDENTIFY &&
              command.RequestSubValue == 2u)) {
      memset(page, 0, sizeof(page));
      *(ULONG *)page = 1u;
    }
    else
      memset(page, 0, sizeof(page));
  }
  else if (command.DataType == 2) {
    length = 512;
    if (command.RequestValue == NVME_LOG_PAGE_SMART_HEALTH &&
        (command.RequestSubValue == 0 || command.RequestSubValue == 1u ||
         command.RequestSubValue == 0xFFFFFFFFu ||
         command.RequestSubValue == NVME_LOG_PAGE_SMART_HEALTH))
      nvme_smart_log(vol, d, page);
    else
      memset(page, 0, sizeof(page));
  }
  else if (command.DataType == 3) {
    length = 4;
    memset(page, 0, length);
  }
  else {
    length = length && length <= sizeof(page) ? length : 512;
    memset(page, 0, length);
  }

    ULONG need = sizeof(MIMEFS_PROTOCOL_DESCRIPTOR) + length;
    if (out_len < sizeof(MIMEFS_PROTOCOL_DESCRIPTOR))
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
    ULONG copy_data = out_len - sizeof(MIMEFS_PROTOCOL_DESCRIPTOR);
    if (copy_data > length)
        copy_data = length;
    if (compat_version && out_len < need)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);

    MIMEFS_PROTOCOL_DESCRIPTOR *descriptor = (MIMEFS_PROTOCOL_DESCRIPTOR *)irp->AssociatedIrp.SystemBuffer;
    memset(descriptor, 0, sizeof(*descriptor) + copy_data);
    descriptor->Version = compat_version ? 1u : (ULONG)sizeof(*descriptor);
    descriptor->Size = (ULONG)(sizeof(*descriptor) + copy_data);
    descriptor->Data = command;
    descriptor->Data.DataOffset = sizeof(MIMEFS_PROTOCOL_SPECIFIC_DATA);
    descriptor->Data.DataLength = copy_data;
    if (copy_data)
        memcpy((PUCHAR)descriptor + sizeof(*descriptor), page, copy_data);
    return complete(irp, STATUS_SUCCESS, sizeof(*descriptor) + copy_data);
}

static NTSTATUS storage_query(PIRP irp, PIO_STACK_LOCATION stack,
                              MIMEFS_VOLUME *vol, ULONG length)
{
  if (stack->Parameters.DeviceIoControl.InputBufferLength < 8)
    return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
  const ULONG *query = irp->AssociatedIrp.SystemBuffer;
  ULONG prop = query[0];
  ULONG qtype = query[1];
  const MimeBootDrive *d = vol_drive(vol);

  if (qtype == 1) {
    switch (prop) {
    case STORAGE_DEVICE_PROPERTY:
    case STORAGE_ADAPTER_PROPERTY:
    case STORAGE_DEVICE_ID_PROPERTY:
    case STORAGE_DEVICE_WRITE_CACHE_PROPERTY:
    case STORAGE_ACCESS_ALIGNMENT_PROPERTY:
    case STORAGE_DEVICE_SEEK_PENALTY_PROPERTY:
    case STORAGE_DEVICE_TRIM_PROPERTY:
    case STORAGE_ADAPTER_TEMPERATURE_PROPERTY:
    case STORAGE_DEVICE_TEMPERATURE_PROPERTY:
      return complete(irp, STATUS_SUCCESS, 0);
    case STORAGE_ADAPTER_PROTOCOL_SPECIFIC_PROPERTY:
    case STORAGE_DEVICE_PROTOCOL_SPECIFIC_PROPERTY:
      return complete(irp, d->is_nvme ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED,
                      0);
    default:
      return complete(irp, STATUS_NOT_SUPPORTED, 0);
    }
  }
  if (qtype != 0)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);

  if (prop == STORAGE_ADAPTER_PROPERTY) {
    MIMEFS_ADAPTER_DESCRIPTOR adapter = {};
    adapter.Version = sizeof(adapter);
    adapter.Size = sizeof(adapter);
    adapter.MaximumTransferLength = 0x100000;
    adapter.MaximumPhysicalPages = 0x100000 / 4096;
    adapter.AlignmentMask = 3;
    adapter.AdapterScansDown = FALSE;
    adapter.CommandQueueing = TRUE;
    adapter.AcceleratedTransfer = TRUE;
    adapter.BusType = drive_bus_type(d);
    adapter.SrbType = 1;
    return finish_descriptor(irp, &adapter, sizeof(adapter), length);
  }
  if (prop == STORAGE_DEVICE_ID_PROPERTY) {
    UCHAR buf[128] = {};
    char serial[32];
    drive_serial(d, (PUCHAR)serial);
    ULONG slen = (ULONG)strlen(serial);
    ULONG count = 0, at = 12;
    if (d->has_eui) {
      ULONG rec = 28;
      *(ULONG *)(buf + at + 0) = 1;
      *(ULONG *)(buf + at + 4) = 2;
      *(USHORT *)(buf + at + 8) = 8;
      *(USHORT *)(buf + at + 10) = (USHORT)rec;
      *(ULONG *)(buf + at + 12) = 0;
      memcpy(buf + at + 16, d->eui, 8);
      at += rec;
      count++;
    }
    if (slen && at + 16 + slen + 4 <= sizeof(buf)) {
      ULONG rec = (16 + slen + 3) & ~3u;
      *(ULONG *)(buf + at + 0) = 2;
      *(ULONG *)(buf + at + 4) = 1;
      *(USHORT *)(buf + at + 8) = (USHORT)slen;
      *(USHORT *)(buf + at + 10) = (USHORT)rec;
      *(ULONG *)(buf + at + 12) = 0;
      memcpy(buf + at + 16, serial, slen);
      at += rec;
      count++;
    }
    *(ULONG *)(buf + 0) = 12;
    *(ULONG *)(buf + 4) = at;
    *(ULONG *)(buf + 8) = count;
    return finish_descriptor(irp, buf, at, length);
  }
  if (prop == STORAGE_DEVICE_WRITE_CACHE_PROPERTY) {
    MIMEFS_WRITE_CACHE_PROPERTY wc = {
      .Version = sizeof(wc),
      .Size = sizeof(wc),
      .WriteCacheType = 2,
      .WriteCacheEnabled = 1,
      .WriteCacheChangeable = 1,
      .WriteThroughSupported = 1,
      .FlushCacheSupported = TRUE,
    };
    return finish_descriptor(irp, &wc, sizeof(wc), length);
  }
  if (prop == STORAGE_ACCESS_ALIGNMENT_PROPERTY) {
    ULONG logical = drive_sector_size(d);
    ULONG physical = d->physical_sector_size ? d->physical_sector_size
                                             : logical;
    ULONG align[7] = {28, 28, 0, 0, logical, physical, 0};
    return finish_descriptor(irp, align, sizeof(align), length);
  }
  if (prop == STORAGE_DEVICE_SEEK_PENALTY_PROPERTY) {
    struct {
      ULONG Version, Size;
      BOOLEAN IncursSeekPenalty;
      UCHAR Pad[3];
    } sp = {12, 12, d->rotational ? TRUE : FALSE, {0}};
    return finish_descriptor(irp, &sp, sizeof(sp), length);
  }
  if (prop == STORAGE_DEVICE_TRIM_PROPERTY) {
    struct {
      ULONG Version, Size;
      BOOLEAN TrimEnabled;
      UCHAR Pad[3];
    } tr = {12, 12, d->trim_supported ? TRUE : FALSE, {0}};
    return finish_descriptor(irp, &tr, sizeof(tr), length);
  }
  if (prop == STORAGE_ADAPTER_PROTOCOL_SPECIFIC_PROPERTY ||
      prop == STORAGE_DEVICE_PROTOCOL_SPECIFIC_PROPERTY)
    return nvme_protocol_query(irp, stack, vol, d, length, FALSE);
  if (prop == STORAGE_ADAPTER_TEMPERATURE_PROPERTY ||
      prop == STORAGE_DEVICE_TEMPERATURE_PROPERTY) {
    MIMEFS_TEMPERATURE_DESCRIPTOR td = {};
    ULONG count = d->temp_sensor2_kelvin   ? 3u
                  : d->temp_sensor1_kelvin ? 2u
                                           : 1u;
    td.Version = 40u;
    td.Size = 24u + count * 16u;
    td.CriticalTemperature = kelvin_to_celsius(d->cctemp_kelvin);
    td.WarningTemperature = kelvin_to_celsius(d->wctemp_kelvin);
    td.InfoCount = (USHORT)count;
    ULONG temps[3] = {
      d->temp_kelvin,
      d->temp_sensor1_kelvin,
      d->temp_sensor2_kelvin,
    };
    for (ULONG i = 0; i < count; i++) {
      td.TemperatureInfo[i].Index = (USHORT)i;
      td.TemperatureInfo[i].Temperature = kelvin_to_celsius(temps[i]);
      td.TemperatureInfo[i].OverThreshold =
          i == 0 ? kelvin_to_celsius(d->wctemp_kelvin)
                 : STORAGE_TEMPERATURE_NOT_REPORTED;
      td.TemperatureInfo[i].UnderThreshold = STORAGE_TEMPERATURE_NOT_REPORTED;
      td.TemperatureInfo[i].EventGenerated =
          (i == 0 && d->temp_alarm) ? TRUE : FALSE;
    }
    return finish_descriptor(irp, &td, td.Size, length);
  }
  if (prop != STORAGE_DEVICE_PROPERTY)
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);

  UCHAR bus = drive_bus_type(d);
  BOOLEAN is_nvme = d->is_nvme != 0 || bus == 17u;
  const char *vendor = is_nvme ? "" : drive_vendor_id(bus);
  const char *product = drive_model(d);
  const char *revision = drive_firmware(d);
  char serial[32];
  drive_serial(d, (PUCHAR)serial);
  ULONG vlen = is_nvme ? 0u : (ULONG)strlen(vendor) + 1;
  ULONG plen = (ULONG)strlen(product) + 1;
  ULONG rlen = (ULONG)strlen(revision) + 1;
  ULONG slen = (ULONG)strlen(serial) + 1;
  ULONG need = sizeof(MIMEFS_DEVICE_DESCRIPTOR) + vlen + plen + rlen + slen;

  UCHAR buf[512] = {};
  if (need > sizeof(buf))
    return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
  MIMEFS_DEVICE_DESCRIPTOR *desc = (MIMEFS_DEVICE_DESCRIPTOR *)buf;
  desc->Version = sizeof(*desc);
  desc->Size = need;
  desc->DeviceType = (vol->DriveFlags & MIME_FS_DRIVE_CDROM) ? 0x05 : 0x00;
  desc->RemovableMedia =
      (vol->DriveFlags & (MIME_FS_DRIVE_REMOVABLE | MIME_FS_DRIVE_CDROM)) != 0;
  desc->CommandQueueing = TRUE;
  desc->BusType = bus;
  desc->RawPropertiesLength =
      need - (ULONG)offsetof(MIMEFS_DEVICE_DESCRIPTOR, RawDeviceProperties);
  ULONG at = sizeof(*desc);
  if (vlen) {
    desc->VendorIdOffset = at;
    memcpy(buf + at, vendor, vlen);
    at += vlen;
  }
  else {
    desc->VendorIdOffset = 0;
  }
  desc->ProductIdOffset = at;
  memcpy(buf + at, product, plen);
  at += plen;
  desc->ProductRevisionOffset = at;
  memcpy(buf + at, revision, rlen);
  at += rlen;
  desc->SerialNumberOffset = at;
  memcpy(buf + at, serial, slen);
  return finish_descriptor(irp, buf, need, length);
}

static NTSTATUS smart_rcv_drive_data(PIRP irp, PIO_STACK_LOCATION stack,
                                     MIMEFS_VOLUME *vol, ULONG out_len)
{
  const MimeBootDrive *d = vol_drive(vol);
  if (d->is_nvme)
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  ULONG in = stack->Parameters.DeviceIoControl.InputBufferLength;
  if (in < 32)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  PUCHAR raw = (PUCHAR)irp->AssociatedIrp.SystemBuffer;
  UCHAR features = raw[4];
  UCHAR command = raw[10];
  UCHAR page[512];
  ULONG payload = 0;

  if (command == ATA_CMD_IDENTIFY) {
    drive_identify(vol, d, page);
    payload = 512;
  }
  else if (command == ATA_CMD_SMART &&
           features == ATA_SUBCMD_SMART_READ_DATA) {
    drive_smart(vol, d, page);
    payload = 512;
  }
  else if (command == ATA_CMD_SMART &&
           features == ATA_SUBCMD_SMART_READ_THRESHOLDS) {
    drive_smart_thresholds(page);
    payload = 512;
  }
  else if (command == ATA_CMD_SMART &&
           features == ATA_SUBCMD_SMART_RETURN_STATUS) {
    memset(page, 0, 8);
    page[3] = 0x4F;
    page[4] = 0xC2;
    payload = 8;
  }
  else {
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  ULONG need = 16 + payload;
  if (out_len < need)
    return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
  memset(raw, 0, need);
  *(ULONG *)raw = payload;
  memcpy(raw + 16, page, payload);
  return complete(irp, STATUS_SUCCESS, need);
}

/* the buffer a pass through carries its data in: inside the request when buffered, an mdl when direct. */
static PUCHAR ata_data_buffer(PIRP irp, ULONG offset, ULONG length, BOOLEAN direct)
{
    if (direct) {
        if (!irp->MdlAddress || !length)
            return nullptr;
        return (PUCHAR)MmMapLockedPagesSpecifyCache(irp->MdlAddress, KernelMode, MmCached, nullptr, TRUE, 16);
    }
    ULONG room = IoGetCurrentIrpStackLocation(irp)->Parameters.DeviceIoControl.OutputBufferLength;
    if (offset > room || length > room - offset)
        return nullptr;
    return (PUCHAR)irp->AssociatedIrp.SystemBuffer + offset;
}

static NTSTATUS ata_write_data(PIRP irp, PUCHAR data, PVOID direct_buf, BOOLEAN direct, const UCHAR *src, ULONG len)
{
    if (!len)
        return STATUS_SUCCESS;
    if (data) {
        memcpy(data, src, len);
        return STATUS_SUCCESS;
    }
    if (direct && direct_buf) {
        if (KeGetPreviousMode() == UserMode)
            return KiCopyToUser(direct_buf, src, len);
        memcpy(direct_buf, src, len);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

#ifndef STATUS_REVISION_MISMATCH
#define STATUS_REVISION_MISMATCH ((NTSTATUS)0xC0000059L)
#endif

BOOLEAN NTAPI IoIs32bitProcess(PIRP irp);

static NTSTATUS ata_pass_through(PIRP irp, PIO_STACK_LOCATION stack,
                                 MIMEFS_VOLUME *vol, BOOLEAN direct)
{
  const MimeBootDrive *d = vol_drive(vol);
  if (d->is_nvme)
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  ULONG in = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out = stack->Parameters.DeviceIoControl.OutputBufferLength;
  BOOLEAN wow64 = IoIs32bitProcess(irp);
  ULONG need = wow64 ? sizeof(MIMEFS_ATA_PASS32) : sizeof(MIMEFS_ATA_PASS);
  if (in < need)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  if (out < need)
    return complete(irp, STATUS_BUFFER_TOO_SMALL, need);

  PUCHAR raw = (PUCHAR)irp->AssociatedIrp.SystemBuffer;
  MIMEFS_ATA_PASS pass = {};
  PVOID direct_buf = nullptr;
  if (wow64) {
    MIMEFS_ATA_PASS32 *p32 = (MIMEFS_ATA_PASS32 *)raw;
    pass.Length = p32->Length;
    pass.AtaFlags = p32->AtaFlags;
    pass.PathId = p32->PathId;
    pass.TargetId = p32->TargetId;
    pass.Lun = p32->Lun;
    pass.ReservedAsUchar = p32->ReservedAsUchar;
    pass.DataTransferLength = p32->DataTransferLength;
    pass.TimeOutValue = p32->TimeOutValue;
    pass.ReservedAsUlong = p32->ReservedAsUlong;
    pass.DataBufferOffset = (ULONG_PTR)p32->DataBufferOffset;
    memcpy(pass.PreviousTaskFile, p32->PreviousTaskFile, 8);
    memcpy(pass.CurrentTaskFile, p32->CurrentTaskFile, 8);
    if (direct)
      direct_buf = (PVOID)(ULONG_PTR)p32->DataBufferOffset;
  }
  else {
    memcpy(&pass, raw, sizeof(pass));
    if (direct)
      direct_buf = ((MIMEFS_ATA_PASS_DIRECT *)raw)->DataBuffer;
  }

  if (pass.Length != need)
    return complete(irp, STATUS_REVISION_MISMATCH, 0);
  if ((pass.AtaFlags & (ATA_FLAGS_DATA_IN | ATA_FLAGS_DATA_OUT)) &&
      !pass.DataTransferLength)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  if (!pass.TimeOutValue || pass.TimeOutValue > 108000u)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);

  if (!direct && pass.DataTransferLength) {
    if (pass.DataBufferOffset < need)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
    if (pass.DataBufferOffset > 0xFFFFFFFFull)
      return complete(irp, STATUS_INTEGER_OVERFLOW, 0);
    ULONG off = (ULONG)pass.DataBufferOffset;
    ULONG end = off + pass.DataTransferLength;
    if (end < off)
      return complete(irp, STATUS_INTEGER_OVERFLOW, 0);
    if ((pass.AtaFlags & ATA_FLAGS_DATA_OUT) && end > in)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
    if ((pass.AtaFlags & ATA_FLAGS_DATA_IN) && end > out)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
    if (end > out)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  PUCHAR data = ata_data_buffer(
      irp, direct ? 0 : (ULONG)pass.DataBufferOffset, pass.DataTransferLength,
      direct);
  if (pass.DataTransferLength && !data && !(direct && direct_buf))
    return complete(irp, STATUS_INVALID_PARAMETER, 0);

  UCHAR command = pass.CurrentTaskFile[6];
  UCHAR subcommand = pass.CurrentTaskFile[0];
  UCHAR page[512];
  ULONG copy_len =
      pass.DataTransferLength < 512 ? pass.DataTransferLength : 512;
  NTSTATUS status = STATUS_SUCCESS;

  if (command == ATA_CMD_SMART && subcommand == ATA_SUBCMD_SMART_READ_DATA) {
    drive_smart(vol, d, page);
    status = ata_write_data(irp, data, direct_buf, direct, page, copy_len);
  }
  else if (command == ATA_CMD_SMART &&
           subcommand == ATA_SUBCMD_SMART_READ_THRESHOLDS) {
    drive_smart_thresholds(page);
    status = ata_write_data(irp, data, direct_buf, direct, page, copy_len);
  }
  else if (command == ATA_CMD_SMART &&
           subcommand == ATA_SUBCMD_SMART_RETURN_STATUS) {
    pass.CurrentTaskFile[3] = 0x4F;
    pass.CurrentTaskFile[4] = 0xC2;
  }
  else if (command == ATA_CMD_IDENTIFY) {
    drive_identify(vol, d, page);
    status = ata_write_data(irp, data, direct_buf, direct, page, copy_len);
  }
  else if (command == ATA_CMD_CHECK_POWER) {
    pass.CurrentTaskFile[1] = 0xFF;
  }
  else if (copy_len) {
    memset(page, 0, copy_len);
    status = ata_write_data(irp, data, direct_buf, direct, page, copy_len);
  }

  if (NT_SUCCESS(status)) {
    pass.CurrentTaskFile[0] = 0x00;
    pass.CurrentTaskFile[6] = 0x50;
    if (wow64) {
      MIMEFS_ATA_PASS32 *p32 = (MIMEFS_ATA_PASS32 *)raw;
      memcpy(p32->CurrentTaskFile, pass.CurrentTaskFile, 8);
    }
    else {
      MIMEFS_ATA_PASS *p64 = (MIMEFS_ATA_PASS *)raw;
      memcpy(p64->CurrentTaskFile, pass.CurrentTaskFile, 8);
    }
  }

  ULONG info = need;
  if (!direct && pass.DataTransferLength) {
    ULONG end = (ULONG)pass.DataBufferOffset + pass.DataTransferLength;
    if (end > info)
      info = end;
  }
  return complete(irp, status, NT_SUCCESS(status) ? info : 0);
}

#define IOCTL_SCSI_PASS_THROUGH 0x0004D004u
#define IOCTL_SCSI_MINIPORT 0x0004D008u
#define IOCTL_SCSI_PASS_THROUGH_DIRECT 0x0004D014u
#define IOCTL_SCSI_MINIPORT_IDENTIFY 0x001B0501u
#define IOCTL_SCSI_MINIPORT_READ_SMART_ATTRIBS 0x001B0502u
#define IOCTL_SCSI_MINIPORT_READ_SMART_THRESHOLDS 0x001B0503u
#define IOCTL_SCSI_MINIPORT_ENABLE_SMART 0x001B0504u
#define IOCTL_SCSI_MINIPORT_DISABLE_SMART 0x001B0505u
#define IOCTL_SCSI_MINIPORT_RETURN_STATUS 0x001B0506u
#define IOCTL_SCSI_MINIPORT_ENABLE_DISABLE_AUTOSAVE 0x001B0507u
#define IOCTL_SCSI_MINIPORT_SAVE_ATTRIBUTE_VALUES 0x001B0508u
#define IOCTL_SCSI_MINIPORT_EXECUTE_OFFLINE_DIAGS 0x001B0509u
#define IOCTL_SCSI_MINIPORT_ENABLE_DISABLE_AUTO_OFFLINE 0x001B050Au
#define IOCTL_SCSI_MINIPORT_READ_SMART_LOG 0x001B050Bu
#define NVME_PASS_THROUGH_SRB_IO_CODE 0xE0002000u

typedef struct MIMEFS_SRB_IO_CONTROL {
  ULONG HeaderLength;
  UCHAR Signature[8];
  ULONG Timeout;
  ULONG ControlCode;
  ULONG ReturnCode;
  ULONG Length;
} MIMEFS_SRB_IO_CONTROL;
#define IOCTL_SCSI_GET_INQUIRY_DATA 0x0004100Cu
#define IOCTL_SCSI_GET_CAPABILITIES 0x00041010u
#define IOCTL_SCSI_GET_ADDRESS 0x00041018u

static void scsi_fill_inquiry(const MimeBootDrive *d, const UCHAR *cdb,
                              UCHAR *out, ULONG *len)
{
  UCHAR evpd = cdb[1] & 1u;
  UCHAR page = cdb[2];
  memset(out, 0, 96);
  if (!evpd) {
    out[0] = 0x00;
    out[2] = 0x05;
    out[3] = 0x02;
    out[4] = 31;
    const char *ven = drive_vendor_id(drive_bus_type(d));
    const char *mod = drive_model(d);
    const char *rev = drive_firmware(d);
    memset(out + 8, ' ', 28);
    ULONG vn = (ULONG)strlen(ven);
    memcpy(out + 8, ven, vn < 8 ? vn : 8);
    ULONG mn = (ULONG)strlen(mod);
    memcpy(out + 16, mod, mn < 16 ? mn : 16);
    ULONG rn = (ULONG)strlen(rev);
    memcpy(out + 32, rev, rn < 4 ? rn : 4);
    *len = 36;
    return;
  }
  if (page == 0x00) {
    out[3] = 3;
    out[4] = 0x00;
    out[5] = 0x80;
    out[6] = 0x83;
    *len = 7;
    return;
  }
  if (page == 0x80) {
    UCHAR serial[32] = {};
    drive_serial(d, serial);
    ULONG slen = (ULONG)strlen((const char *)serial);
    if (slen > 20)
      slen = 20;
    out[1] = 0x80;
    out[3] = (UCHAR)slen;
    memcpy(out + 4, serial, slen);
    *len = 4 + slen;
    return;
  }
  if (page == 0x83) {
    out[1] = 0x83;
    if (d->has_eui) {
      out[3] = 12;
      out[4] = 0x01;
      out[5] = 0x02;
      out[7] = 8;
      memcpy(out + 8, d->eui, 8);
      *len = 16;
      return;
    }
    UCHAR serial[32] = {};
    drive_serial(d, serial);
    ULONG slen = (ULONG)strlen((const char *)serial);
    if (slen > 20)
      slen = 20;
    out[3] = (UCHAR)(4 + slen);
    out[4] = 0x02;
    out[5] = 0x01;
    out[7] = (UCHAR)slen;
    memcpy(out + 8, serial, slen);
    *len = 8 + slen;
    return;
  }
  *len = 0;
}

static NTSTATUS scsi_pass_through(PIRP irp, PIO_STACK_LOCATION stack,
                                  MIMEFS_VOLUME *vol, BOOLEAN direct)
{
  const MimeBootDrive *d = vol_drive(vol);
  ULONG in = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  BOOLEAN wow64 = IoIs32bitProcess(irp);
  ULONG hdr = wow64 ? 44u : 56u;
  if (in < hdr)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  if (out_len < hdr)
    return complete(irp, STATUS_BUFFER_TOO_SMALL, hdr);

  PUCHAR raw = (PUCHAR)irp->AssociatedIrp.SystemBuffer;
  USHORT req_len = 0;
  memcpy(&req_len, raw, 2);
  if (req_len < hdr)
    return complete(irp, STATUS_REVISION_MISMATCH, 0);
  ULONG xfer = 0;
  memcpy(&xfer, raw + 12, 4);
  UCHAR sense_len = raw[7];
  ULONG sense_off = 0;
  ULONG_PTR data_ref = 0;
  UCHAR cdb[16] = {};
  if (wow64) {
    ULONG ref32 = 0;
    memcpy(&ref32, raw + 20, 4);
    data_ref = ref32;
    memcpy(&sense_off, raw + 24, 4);
    memcpy(cdb, raw + 28, 16);
  }
  else {
    memcpy(&data_ref, raw + 24, 8);
    memcpy(&sense_off, raw + 32, 4);
    memcpy(cdb, raw + 36, 16);
  }

  PUCHAR data = nullptr;
  PVOID direct_buf = direct ? (PVOID)data_ref : nullptr;
  if (!direct && xfer) {
    if (data_ref < hdr || data_ref > out_len || xfer > out_len - data_ref)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
    data = raw + data_ref;
  }
  else if (direct && xfer) {
    data = ata_data_buffer(irp, 0, xfer, TRUE);
  }

  UCHAR reply[512] = {};
  ULONG produced = 0;
  BOOLEAN emit_ata_sense = FALSE;
  UCHAR sense_desc[22] = {};
  UCHAR scsi_status = 0;
  UCHAR op = cdb[0];
  if (op == 0x12u) {
    scsi_fill_inquiry(d, cdb, reply, &produced);
  }
  else if (op == 0x25u) {
    ULONGLONG bytes = 0;
    disk_total_bytes(vol, &bytes);
    ULONG bps = drive_sector_size(d);
    ULONGLONG last_lba = bytes / bps ? bytes / bps - 1ull : 0;
    ULONG lba32 = last_lba > 0xFFFFFFFFull ? 0xFFFFFFFFu : (ULONG)last_lba;
    reply[0] = (UCHAR)(lba32 >> 24);
    reply[1] = (UCHAR)(lba32 >> 16);
    reply[2] = (UCHAR)(lba32 >> 8);
    reply[3] = (UCHAR)lba32;
    reply[4] = (UCHAR)(bps >> 24);
    reply[5] = (UCHAR)(bps >> 16);
    reply[6] = (UCHAR)(bps >> 8);
    reply[7] = (UCHAR)bps;
    produced = 8;
  }
  else if (op == 0x9Eu && (cdb[1] & 0x1Fu) == 0x10u) {
    ULONGLONG bytes = 0;
    disk_total_bytes(vol, &bytes);
    ULONG bps = drive_sector_size(d);
    ULONGLONG last_lba = bytes / bps ? bytes / bps - 1ull : 0;
    for (ULONG i = 0; i < 8; i++)
      reply[i] = (UCHAR)(last_lba >> ((7 - i) * 8));
    reply[8] = (UCHAR)(bps >> 24);
    reply[9] = (UCHAR)(bps >> 16);
    reply[10] = (UCHAR)(bps >> 8);
    reply[11] = (UCHAR)bps;
    produced = 32;
  }
  else if (op == 0xA0u) {
    reply[3] = 8u;
    produced = 16;
  }
  else if (op == 0x1Au) {
    UCHAR pc = cdb[2] & 0x3Fu;
    if (pc == 0x08u || pc == 0x3Fu) {
      reply[0] = 23u;
      reply[4] = 0x08u;
      reply[5] = 0x12u;
      reply[6] = 0x04u;
      produced = 24;
    }
    else {
      reply[0] = 3u;
      produced = 4;
    }
  }
  else if (op == 0x5Au) {
    UCHAR pc = cdb[2] & 0x3Fu;
    if (pc == 0x08u || pc == 0x3Fu) {
      reply[1] = 26u;
      reply[8] = 0x08u;
      reply[9] = 0x12u;
      reply[10] = 0x04u;
      produced = 28;
    }
    else {
      reply[1] = 6u;
      produced = 8;
    }
  }
  else if (op == 0x85u || op == 0xA1u) {
    if (d->is_nvme) {
      return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
    UCHAR features = op == 0x85u ? cdb[4] : cdb[3];
    UCHAR cmd = op == 0x85u ? cdb[14] : cdb[9];
    BOOLEAN ck_cond = (cdb[2] & 0x20u) != 0;
    if (cmd == ATA_CMD_IDENTIFY) {
      drive_identify(vol, d, reply);
      produced = 512;
    }
    else if (cmd == ATA_CMD_SMART &&
             features == ATA_SUBCMD_SMART_READ_DATA) {
      drive_smart(vol, d, reply);
      produced = 512;
    }
    else if (cmd == ATA_CMD_SMART &&
             features == ATA_SUBCMD_SMART_READ_THRESHOLDS) {
      drive_smart_thresholds(reply);
      produced = 512;
    }
    else if (cmd == ATA_CMD_SMART &&
             features == ATA_SUBCMD_SMART_RETURN_STATUS) {
      produced = 0;
      emit_ata_sense = TRUE;
      sense_desc[0] = 0x72u;
      sense_desc[1] = ck_cond ? 0x01u : 0x00u;
      sense_desc[2] = 0x00u;
      sense_desc[3] = 0x1Du;
      sense_desc[7] = 14u;
      sense_desc[8] = 0x09u;
      sense_desc[9] = 0x0Cu;
      sense_desc[17] = 0x4Fu;
      sense_desc[19] = 0xC2u;
      sense_desc[21] = 0x50u;
      if (ck_cond) {
        scsi_status = 0x02u;
      }
    }
    else if (ck_cond) {
      emit_ata_sense = TRUE;
      sense_desc[0] = 0x72u;
      sense_desc[1] = 0x01u;
      sense_desc[2] = 0x00u;
      sense_desc[3] = 0x1Du;
      sense_desc[7] = 14u;
      sense_desc[8] = 0x09u;
      sense_desc[9] = 0x0Cu;
      sense_desc[21] = 0x50u;
      scsi_status = 0x02u;
    }
  }
  else if (op != 0x00u) {
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  }

  ULONG copy = produced < xfer ? produced : xfer;
  NTSTATUS st = STATUS_SUCCESS;
  if (copy)
    st = ata_write_data(irp, data, direct_buf, direct, reply, copy);
  raw[2] = scsi_status;
  memcpy(raw + 12, &copy, 4);
  ULONG info = hdr;
  if (emit_ata_sense && sense_len && sense_off >= hdr &&
      sense_off <= out_len && sense_len <= out_len - sense_off) {
    ULONG scopy = sizeof(sense_desc) < sense_len ? sizeof(sense_desc)
                                                 : sense_len;
    memset(raw + sense_off, 0, sense_len);
    memcpy(raw + sense_off, sense_desc, scopy);
    ULONG send = sense_off + scopy;
    if (send > info) {
      info = send;
    }
  }
  if (!direct && copy) {
    ULONG end = (ULONG)data_ref + copy;
    if (end > info)
      info = end;
  }
  return complete(irp, st, NT_SUCCESS(st) ? info : 0);
}

static NTSTATUS scsi_miniport(PIRP irp, PIO_STACK_LOCATION stack,
                              MIMEFS_VOLUME *vol)
{
  const MimeBootDrive *d = vol_drive(vol);
  ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PUCHAR raw = (PUCHAR)irp->AssociatedIrp.SystemBuffer;
  if (!raw || in_len < sizeof(MIMEFS_SRB_IO_CONTROL) ||
      out_len < sizeof(MIMEFS_SRB_IO_CONTROL)) {
    return complete(irp, STATUS_BUFFER_TOO_SMALL,
                    sizeof(MIMEFS_SRB_IO_CONTROL));
  }
  MIMEFS_SRB_IO_CONTROL *srb = (MIMEFS_SRB_IO_CONTROL *)raw;
  if (srb->HeaderLength < sizeof(MIMEFS_SRB_IO_CONTROL)) {
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }
  ULONG code = srb->ControlCode;
  if (code == NVME_PASS_THROUGH_SRB_IO_CODE) {
    if (!d->is_nvme || memcmp(srb->Signature, "NvmeMini", 8) != 0) {
      srb->ReturnCode = 1u;
      return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
    const ULONG nvme_hdr = 0x98u;
    if (in_len < nvme_hdr || out_len < nvme_hdr) {
      return complete(irp, STATUS_BUFFER_TOO_SMALL, nvme_hdr);
    }
    ULONG *nvme_cmd = (ULONG *)(raw + 0x34);
    ULONG *cpl = (ULONG *)(raw + 0x74);
    ULONG data_buf_len = 0;
    memcpy(&data_buf_len, raw + 0x8C, 4);
    ULONG avail = out_len - nvme_hdr;
    if (data_buf_len && data_buf_len < avail) {
      avail = data_buf_len;
    }
    UCHAR opcode = (UCHAR)(nvme_cmd[0] & 0xFFu);
    ULONG cdw10 = nvme_cmd[10];
    UCHAR page[4096];
    ULONG payload = 0;
    if (opcode == NVME_OPCODE_IDENTIFY) {
      payload = 4096;
      if ((cdw10 & 0xFFu) == NVME_CNS_CONTROLLER) {
        nvme_identify_controller(vol, d, page);
      }
      else if ((cdw10 & 0xFFu) == NVME_CNS_NAMESPACE) {
        nvme_identify_namespace(vol, d, page);
      }
      else {
        memset(page, 0, sizeof(page));
      }
    }
    else if (opcode == NVME_OPCODE_GET_LOG_PAGE) {
      payload = 512;
      if ((cdw10 & 0xFFu) == NVME_LOG_PAGE_SMART_HEALTH) {
        nvme_smart_log(vol, d, page);
      }
      else {
        memset(page, 0, sizeof(page));
      }
    }
    else {
      payload = avail <= sizeof(page) ? avail : 512;
      memset(page, 0, payload);
    }
    ULONG copy = avail < payload ? avail : payload;
    memset(cpl, 0, 16);
    if (copy) {
      memcpy(raw + nvme_hdr, page, copy);
    }
    ULONG total = nvme_hdr + copy;
    memcpy(raw + 0x94, &total, 4);
    srb->ReturnCode = 0;
    return complete(irp, STATUS_SUCCESS, total);
  }

  if (code >= IOCTL_SCSI_MINIPORT_IDENTIFY &&
      code <= IOCTL_SCSI_MINIPORT_READ_SMART_LOG) {
    if (d->is_nvme || memcmp(srb->Signature, "SCSIDISK", 8) != 0) {
      srb->ReturnCode = 1u;
      return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
    ULONG hdr = sizeof(MIMEFS_SRB_IO_CONTROL);
    UCHAR page[512] = {};
    ULONG payload = 0;
    if (code == IOCTL_SCSI_MINIPORT_IDENTIFY) {
      drive_identify(vol, d, page);
      payload = 512;
    }
    else if (code == IOCTL_SCSI_MINIPORT_READ_SMART_ATTRIBS) {
      drive_smart(vol, d, page);
      payload = 512;
    }
    else if (code == IOCTL_SCSI_MINIPORT_READ_SMART_THRESHOLDS) {
      drive_smart_thresholds(page);
      payload = 512;
    }
    else if (code == IOCTL_SCSI_MINIPORT_RETURN_STATUS) {
      page[3] = 0x4Fu;
      page[4] = 0xC2u;
      payload = 8;
    }
    else if (code == IOCTL_SCSI_MINIPORT_READ_SMART_LOG) {
      payload = 512;
    }
    ULONG need = hdr + 16 + payload;
    if (out_len < need) {
      return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
    }
    PUCHAR outp = raw + hdr;
    memset(outp, 0, 16 + payload);
    *(ULONG *)outp = payload;
    if (payload) {
      memcpy(outp + 16, page, payload);
    }
    srb->ReturnCode = 0;
    return complete(irp, STATUS_SUCCESS, need);
  }

  srb->ReturnCode = 1u;
  return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static ULONG scsi_port_for_volume(const MIMEFS_VOLUME *v);

static NTSTATUS storage_protocol_command(PIRP irp, PIO_STACK_LOCATION stack,
                                         MIMEFS_VOLUME *vol)
{
  const MimeBootDrive *d = vol_drive(vol);
  if (!d->is_nvme)
    return complete(irp, STATUS_NOT_SUPPORTED, 0);
  ULONG in = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PUCHAR raw = (PUCHAR)irp->AssociatedIrp.SystemBuffer;
  if (in < 0x54u || out < 0x54u) {
    if (raw && in >= 0x14u && out >= 0x14u)
      *(ULONG *)(raw + 16) = 3u;
    return complete(irp, STATUS_INFO_LENGTH_MISMATCH, 0);
  }

  MIMEFS_STORAGE_PROTOCOL_CMD *cmd = (MIMEFS_STORAGE_PROTOCOL_CMD *)raw;
  if (cmd->Version != 1u || cmd->Length != 84u ||
      cmd->ProtocolType != NVME_PROTOCOL_TYPE || cmd->CommandLength != 64u ||
      in < 0x90u) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  ULONG err_len = cmd->ErrorInfoLength;
  ULONG err_off = cmd->ErrorInfoOffset;
  if (err_len && (err_off < 0x90u || (err_off & 7u) ||
                  err_off > out || err_len > out - err_off)) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  ULONG to_len = cmd->DataToDeviceTransferLength;
  ULONG to_off = cmd->DataToDeviceBufferOffset;
  if (to_len && (to_off < 0x90u || (to_off & 7u) ||
                 to_off > in || to_len > in - to_off)) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  ULONG from_len = cmd->DataFromDeviceTransferLength;
  ULONG from_off = cmd->DataFromDeviceBufferOffset;
  if (from_len && (from_off < 0x90u || (from_off & 7u) ||
                   from_off > out || from_len > out - from_off)) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  if (to_len && err_len && (ULONGLONG)to_off < (ULONGLONG)err_off + err_len) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }
  if (from_len && err_len &&
      (ULONGLONG)from_off < (ULONGLONG)err_off + err_len) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }
  if (from_len && to_len && (ULONGLONG)from_off < (ULONGLONG)to_off + to_len) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  if (cmd->CommandSpecific != 1u && cmd->CommandSpecific != 2u) {
    cmd->ReturnStatus = 3u;
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }

  UCHAR opcode = cmd->Command[0];
  ULONG cdw10 = *(ULONG *)(cmd->Command + 40);
  UCHAR page[4096];
  ULONG payload = 0;
  if (cmd->CommandSpecific == 1u && opcode == NVME_OPCODE_IDENTIFY) {
    payload = 4096;
    if ((cdw10 & 0xFFu) == NVME_CNS_CONTROLLER)
      nvme_identify_controller(vol, d, page);
    else if ((cdw10 & 0xFFu) == NVME_CNS_NAMESPACE)
      nvme_identify_namespace(vol, d, page);
    else
      memset(page, 0, sizeof(page));
  }
  else if (cmd->CommandSpecific == 1u && opcode == NVME_OPCODE_GET_LOG_PAGE) {
    payload = 512;
    if ((cdw10 & 0xFFu) == NVME_LOG_PAGE_SMART_HEALTH)
      nvme_smart_log(vol, d, page);
    else
      memset(page, 0, sizeof(page));
  }
  else {
    payload = from_len <= sizeof(page) ? from_len : 512;
    memset(page, 0, payload);
  }

  ULONG xfer = from_len > payload ? payload : from_len;
  cmd->ReturnStatus = 1u;
  cmd->ErrorCode = 0;
  if (xfer)
    memcpy(raw + from_off, page, xfer);
  ULONG info = xfer ? from_off + xfer : (out < 0x90u ? out : 0x90u);
  return complete(irp, STATUS_SUCCESS, info);
}

static NTSTATUS NTAPI mimefs_device_control(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    ULONG length = stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    /*
     * a handle of a file or directory is no volume: ntfs refuses the volume's own queries there. a request built in
     * the kernel comes with no file object and is the volume's.
     */
    BOOLEAN of_file = stack->FileObject && stack->FileObject->FileName.Length;
    if (of_file && (code == 0x4D0008 || code == 0x4D0000 || code == 0x2D0C14))
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    switch (code) {
    case 0x2D0C14: { /* IOCTL_STORAGE_GET_HOTPLUG_INFO: a fixed disk, nothing removable or hot plugged. */
        if (length < 8)
            return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
        PUCHAR out = irp->AssociatedIrp.SystemBuffer;
        BOOLEAN removable = (vol->DriveFlags & (MIME_FS_DRIVE_REMOVABLE | MIME_FS_DRIVE_CDROM)) != 0;
        *(PULONG)out = 8;
        out[4] = removable;
        out[5] = removable;
        out[6] = 0;
        out[7] = 0;
        return complete(irp, STATUS_SUCCESS, 8);
    }
    case 0x4D0008: {
      WCHAR name[40];
      ULONG chars = 0;
      if (vol->Esp) {
        static const WCHAR esp[] = L"\\Device\\HarddiskVolume2";
        chars = RTL_NUMBER_OF(esp) - 1;
        memcpy(name, esp, sizeof(esp));
      }
      else if (!vol->Raw) {
        chars = MimeFsVolumeDeviceName(vol->HostVolume, name,
                                       RTL_NUMBER_OF(name));
      }
      if (!chars)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
      if (length < sizeof(USHORT))
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
      PUCHAR out = irp->AssociatedIrp.SystemBuffer;
      *(PUSHORT)out = (USHORT)(chars * sizeof(WCHAR));
      if (length < sizeof(USHORT) + chars * sizeof(WCHAR))
        return complete(irp, STATUS_BUFFER_OVERFLOW, sizeof(USHORT));
      memcpy(out + sizeof(USHORT), name, chars * sizeof(WCHAR));
      return complete(irp, STATUS_SUCCESS,
                      sizeof(USHORT) + chars * sizeof(WCHAR));
    }
    case 0x4D0000: {
      if (vol->Raw || vol->HostVolume == MIME_FS_VOLUME_HOST)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
      if (length < sizeof(USHORT))
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
      UCHAR id[24];
      ULONG bytes;
      if (vol->Esp) {
        memcpy(id, "DMIO:ID:", 8);
        gpt_guid(vol, id + 8, 2);
        bytes = 24;
      }
      else {
        ULONG number = vol->HostVolume == MIME_FS_VOLUME_SYSTEM
          ? 1
          : vol->HostVolume - MIME_FS_VOLUME_DRIVE;
        WCHAR letter = number == 1 ? L'C' : (WCHAR)(L'A' + number);
        bytes = MountVolumeUniqueId(letter, id);
      }
      PUCHAR out = irp->AssociatedIrp.SystemBuffer;
      *(PUSHORT)out = (USHORT)bytes;
      if (length < sizeof(USHORT) + bytes)
        return complete(irp, STATUS_BUFFER_OVERFLOW, sizeof(USHORT));
      memcpy(out + sizeof(USHORT), id, bytes);
      return complete(irp, STATUS_SUCCESS, sizeof(USHORT) + bytes);
    }
    case IOCTL_STORAGE_QUERY_PROPERTY:
      return storage_query(irp, stack, vol, length);
    case IOCTL_STORAGE_GET_DEVICE_NUMBER: {
      if (length < sizeof(MIMEFS_DEVICE_NUMBER))
        return complete(irp, STATUS_BUFFER_TOO_SMALL,
                        sizeof(MIMEFS_DEVICE_NUMBER));
      MIMEFS_DEVICE_NUMBER *number =
        (MIMEFS_DEVICE_NUMBER *)irp->AssociatedIrp.SystemBuffer;
      number->DeviceType = FILE_DEVICE_DISK;
      BOOLEAN drive = vol->HostVolume >= MIME_FS_VOLUME_DRIVE;
      number->DeviceNumber = vol->Esp ? 0 :
        drive ? vol->HostVolume - MIME_FS_VOLUME_DRIVE : vol->HostVolume;
      number->PartitionNumber = vol->Raw ? 0 : vol->Esp ? 2 :
        drive ? 1 : 4;
      return complete(irp, STATUS_SUCCESS, sizeof(*number));
    }
    case IOCTL_STORAGE_CHECK_VERIFY:
        return complete(irp, STATUS_SUCCESS, 0);
    case IOCTL_DISK_GET_LENGTH_INFO: {
      ULONGLONG bytes = 0;
      NTSTATUS status = STATUS_SUCCESS;
      if (vol->Raw) {
        status = disk_total_bytes(vol, &bytes);
      }
      else if (vol->Esp) {
        bytes = (395263ull - 208896ull + 1ull) * 512ull;
      }
      else {
        ULONGLONG disk = 0;
        status = disk_total_bytes(vol, &disk);
        if (NT_SUCCESS(status)) {
          ULONG64 total = disk / 512ull;
          ULONG64 last =
            total > GPT_FIRST + 1 ? total - GPT_FIRST : GPT_FIRST + 1;
          ULONG64 start_lba =
            vol->HostVolume >= MIME_FS_VOLUME_DRIVE ? 2048ull : 411648ull;
          bytes = last > start_lba ? (last - start_lba + 1ull) * 512ull : disk;
        }
      }
      if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
      if (length < sizeof(bytes))
        return complete(irp, STATUS_BUFFER_TOO_SMALL, sizeof(bytes));
      *(ULONGLONG *)irp->AssociatedIrp.SystemBuffer = bytes;
      return complete(irp, STATUS_SUCCESS, sizeof(bytes));
    }
    case IOCTL_DISK_GET_PARTITION_INFO_EX: {
      ULONG need = 32 + 2 * sizeof(GUID) + sizeof(ULONGLONG) +
        36 * sizeof(WCHAR);
      if (length < need)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      memset(out, 0, need);
      *(ULONG *)out = 1;
      UCHAR *gpt = out + 32;
      if (vol->Esp) {
        *(LONGLONG *)(out + 8) = (LONGLONG)(208896ull * 512ull);
        *(LONGLONG *)(out + 16) =
          (LONGLONG)((395263ull - 208896ull + 1ull) * 512ull);
        *(ULONG *)(out + 24) = 2;
        memcpy(gpt, gpt_esp, sizeof(gpt_esp));
        gpt_guid(vol, gpt + sizeof(GUID), 2);
        static const WCHAR esp_name[] = L"EFI system partition";
        memcpy(gpt + 2 * sizeof(GUID) + sizeof(ULONGLONG), esp_name,
               sizeof(esp_name) - sizeof(WCHAR));
        return complete(irp, STATUS_SUCCESS, need);
      }
      ULONGLONG bytes = 0;
      NTSTATUS status = disk_total_bytes(vol, &bytes);
      if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
      BOOLEAN extra = vol->HostVolume >= MIME_FS_VOLUME_DRIVE;
      ULONG64 total = bytes / 512ull;
      ULONG64 last = total > GPT_FIRST + 1 ? total - GPT_FIRST : GPT_FIRST + 1;
      ULONG64 first = extra ? 2048ull : 411648ull;
      ULONG64 plen = last > first ? (last - first + 1ull) * 512ull : bytes;
      *(LONGLONG *)(out + 8) = (LONGLONG)(first * 512ull);
      *(LONGLONG *)(out + 16) = (LONGLONG)plen;
      *(ULONG *)(out + 24) = extra ? 1u : 4u;
      memcpy(gpt, gpt_basic, sizeof(gpt_basic));
      if (extra)
        extra_drive_guid(vol, gpt + sizeof(GUID));
      else
        gpt_guid(vol, gpt + sizeof(GUID), 4);
      static const WCHAR name[] = L"Basic data partition";
      memcpy(gpt + 2 * sizeof(GUID) + sizeof(ULONGLONG), name,
             sizeof(name) - sizeof(WCHAR));
      return complete(irp, STATUS_SUCCESS, need);
    }
    case IOCTL_DISK_GET_DRIVE_LAYOUT_EX: {
      ULONGLONG bytes = 0;
      NTSTATUS status = disk_total_bytes(vol, &bytes);
      if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
      BOOLEAN extra = vol->HostVolume >= MIME_FS_VOLUME_DRIVE;
      ULONG64 total = bytes / 512ull;
      ULONG64 last = total > GPT_FIRST + 1 ? total - GPT_FIRST : GPT_FIRST + 1;
      ULONG count = extra ? (last > 2048ull ? 1u : 0u)
                          : (last > 411648ull ? 4u : 3u);
      ULONG part_size =
        32 + 2 * sizeof(GUID) + sizeof(ULONGLONG) + 36 * sizeof(WCHAR);
      ULONG need = 48u + count * part_size;
      if (length < need)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      memset(out, 0, need);
      *(ULONG *)out = 1;
      *(ULONG *)(out + 4) = count;
      gpt_guid(vol, out + 8, 0);
      *(LONGLONG *)(out + 24) = (LONGLONG)((ULONG64)GPT_FIRST * 512ull);
      *(LONGLONG *)(out + 32) =
        (LONGLONG)((last >= GPT_FIRST ? (last - GPT_FIRST + 1) : 0) * 512ull);
      *(ULONG *)(out + 40) = 128;
      if (extra) {
        if (count) {
          UCHAR *entry = out + 48u;
          *(ULONG *)entry = 1;
          *(LONGLONG *)(entry + 8) = (LONGLONG)(2048ull * 512ull);
          *(LONGLONG *)(entry + 16) =
            (LONGLONG)((last - 2048ull + 1ull) * 512ull);
          *(ULONG *)(entry + 24) = 1u;
          UCHAR *gpt = entry + 32;
          memcpy(gpt, gpt_basic, sizeof(GUID));
          extra_drive_guid(vol, gpt + sizeof(GUID));
          static const WCHAR bname[] = L"Basic data partition";
          memcpy(gpt + 2 * sizeof(GUID) + sizeof(ULONGLONG), bname,
                 sizeof(bname) - sizeof(WCHAR));
        }
        return complete(irp, STATUS_SUCCESS, need);
      }
      struct {
        UCHAR index;
        const UCHAR *type;
        ULONG64 first;
        ULONG64 last;
        ULONG64 attrs;
        const WCHAR *name;
      } parts[4] = {
        {1, gpt_recovery, 2048ull, 208895ull, 0x8000000000000001ull,
         L"Recovery"},
        {2, gpt_esp, 208896ull, 395263ull, 0, L"EFI system partition"},
        {3, gpt_msr, 395264ull, 411647ull, 0x8000000000000000ull,
         L"Microsoft reserved partition"},
        {4, gpt_basic, 411648ull, last, 0, L"Basic data partition"},
      };
      for (ULONG i = 0; i < count; i++) {
        UCHAR *entry = out + 48u + i * part_size;
        *(ULONG *)entry = 1;
        *(LONGLONG *)(entry + 8) = (LONGLONG)(parts[i].first * 512ull);
        *(LONGLONG *)(entry + 16) =
          (LONGLONG)((parts[i].last - parts[i].first + 1) * 512ull);
        *(ULONG *)(entry + 24) = parts[i].index;
        UCHAR *gpt = entry + 32;
        memcpy(gpt, parts[i].type, sizeof(GUID));
        gpt_guid(vol, gpt + sizeof(GUID), parts[i].index);
        *(ULONGLONG *)(gpt + 2 * sizeof(GUID)) = parts[i].attrs;
        ULONG nlen = (ULONG)wcslen(parts[i].name);
        if (nlen > 35)
          nlen = 35;
        memcpy(gpt + 2 * sizeof(GUID) + sizeof(ULONGLONG), parts[i].name,
               nlen * sizeof(WCHAR));
      }
      return complete(irp, STATUS_SUCCESS, need);
    }
    case 0x70000:
    case IOCTL_DISK_GET_DRIVE_GEOMETRY_EX: {
      ULONGLONG bytes = 0;
      NTSTATUS status = disk_total_bytes(vol, &bytes);
      if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
      BOOLEAN ex = code == IOCTL_DISK_GET_DRIVE_GEOMETRY_EX;
      ULONG need = sizeof(MIMEFS_DISK_GEOMETRY) + (ex ? sizeof(LONGLONG) : 0);
      if (length < need)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      MIMEFS_DISK_GEOMETRY *geometry =
        (MIMEFS_DISK_GEOMETRY *)irp->AssociatedIrp.SystemBuffer;
      memset(geometry, 0, need);
      const MimeBootDrive *d = vol_drive(vol);
      ULONG bps = drive_sector_size(d);
      geometry->MediaType =
        (vol->DriveFlags & (MIME_FS_DRIVE_REMOVABLE | MIME_FS_DRIVE_CDROM))
          ? 11
          : 12;
      geometry->TracksPerCylinder = 255;
      geometry->SectorsPerTrack = 63;
      geometry->BytesPerSector = bps;
      ULONGLONG sectors = bytes / bps;
      geometry->Cylinders = (LONGLONG)(sectors / (255ull * 63ull));
      if (ex)
        *(ULONGLONG *)((PUCHAR)geometry + sizeof(*geometry)) = bytes;
      return complete(irp, STATUS_SUCCESS, need);
    }
    case IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS: {
      ULONG need = 4 * sizeof(LONGLONG);
      if (length < need)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      LONGLONG *extent = (LONGLONG *)irp->AssociatedIrp.SystemBuffer;
      BOOLEAN extra = vol->HostVolume >= MIME_FS_VOLUME_DRIVE;
      extent[0] = 1;
      extent[1] = vol->Esp ? 0 :
        extra ? vol->HostVolume - MIME_FS_VOLUME_DRIVE : vol->HostVolume;
      if (vol->Esp) {
        extent[2] = (LONGLONG)(208896ull * 512ull);
        extent[3] = (LONGLONG)((395263ull - 208896ull + 1ull) * 512ull);
        return complete(irp, STATUS_SUCCESS, need);
      }
      ULONGLONG disk = 0;
      NTSTATUS status = disk_total_bytes(vol, &disk);
      if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
      ULONG64 total = disk / 512ull;
      ULONG64 last = total > GPT_FIRST + 1 ? total - GPT_FIRST : GPT_FIRST + 1;
      ULONG64 start_lba = vol->Raw ? 0 : (extra ? 2048ull : 411648ull);
      ULONGLONG ext_len =
        vol->Raw ? disk
                 : (last > start_lba ? (last - start_lba + 1ull) * 512ull
                                     : disk);
      extent[2] = (LONGLONG)(start_lba * 512ull);
      extent[3] = (LONGLONG)ext_len;
      return complete(irp, STATUS_SUCCESS, need);
    }
    case IOCTL_VOLUME_QUERY_VOLUME_NUMBER: {
      ULONG need = sizeof(ULONG) + 8 * sizeof(WCHAR);
      if (length < need)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      BOOLEAN drive = vol->HostVolume >= MIME_FS_VOLUME_DRIVE;
      *(ULONG *)out = vol->Esp ? 1u :
        drive ? vol->HostVolume - MIME_FS_VOLUME_DRIVE : vol->HostVolume;
      static const WCHAR mgr[8] = {L'V', L'O', L'L', L'M', L'G', L'R', L' ',
                                   L' '};
      memcpy(out + sizeof(ULONG), mgr, sizeof(mgr));
      return complete(irp, STATUS_SUCCESS, need);
    }
    case IOCTL_VOLUME_GET_GPT_ATTRIBUTES: {
        if (length < sizeof(ULONGLONG))
            return complete(irp, STATUS_BUFFER_TOO_SMALL, sizeof(ULONGLONG));
        *(ULONGLONG *)irp->AssociatedIrp.SystemBuffer = 0;
        return complete(irp, STATUS_SUCCESS, sizeof(ULONGLONG));
    }
    case SMART_GET_VERSION: {
      if (vol_drive(vol)->is_nvme)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
      if (length < 24)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, 24);
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      memset(out, 0, 24);
      out[0] = 1;
      out[1] = 1;
      out[3] = 1;
      *(ULONG *)(out + 4) = 0x07u;
      return complete(irp, STATUS_SUCCESS, 24);
    }
    case SMART_RCV_DRIVE_DATA:
      return smart_rcv_drive_data(irp, stack, vol, length);
    case IOCTL_ATA_PASS_THROUGH:
      return ata_pass_through(irp, stack, vol, FALSE);
    case IOCTL_ATA_PASS_THROUGH_DIRECT:
      return ata_pass_through(irp, stack, vol, TRUE);
    case IOCTL_SCSI_PASS_THROUGH:
      return scsi_pass_through(irp, stack, vol, FALSE);
    case IOCTL_SCSI_MINIPORT:
      return scsi_miniport(irp, stack, vol);
    case IOCTL_SCSI_PASS_THROUGH_DIRECT:
      return scsi_pass_through(irp, stack, vol, TRUE);
    case IOCTL_SCSI_GET_INQUIRY_DATA: {
      if (vol->Esp || vol->Control) {
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
      }
      const ULONG need = 60u;
      if (length < need) {
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      }
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      memset(out, 0, need);
      out[0] = 1u;
      out[4] = 1u;
      out[5] = 255u;
      *(ULONG *)(out + 8) = 12u;
      UCHAR *inq_entry = out + 12;
      inq_entry[0] = 0u;
      inq_entry[1] = 0u;
      inq_entry[2] = 0u;
      inq_entry[3] = 1u;
      UCHAR cdb[6] = {0x12u, 0u, 0u, 0u, 36u, 0u};
      UCHAR inq_buf[96];
      ULONG inq_len = 0;
      scsi_fill_inquiry(vol_drive(vol), cdb, inq_buf, &inq_len);
      if (inq_len > 36u) {
        inq_len = 36u;
      }
      *(ULONG *)(inq_entry + 4) = inq_len;
      *(ULONG *)(inq_entry + 8) = 0u;
      memcpy(inq_entry + 12, inq_buf, inq_len);
      return complete(irp, STATUS_SUCCESS, 24u + inq_len);
    }
    case IOCTL_SCSI_GET_CAPABILITIES: {
      if (vol->Esp || vol->Control) {
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
      }
      const ULONG need = 24u;
      if (length < need) {
        return complete(irp, STATUS_BUFFER_TOO_SMALL, need);
      }
      const MimeBootDrive *d = vol_drive(vol);
      ULONG max_xfer = d->is_nvme ? 0x00080000u : 0x00020000u;
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      memset(out, 0, need);
      *(ULONG *)(out + 0) = need;
      *(ULONG *)(out + 4) = max_xfer;
      *(ULONG *)(out + 8) = (max_xfer / 4096u) + 1u;
      *(ULONG *)(out + 12) = 0u;
      *(ULONG *)(out + 16) = d->is_nvme ? 3u : 1u;
      out[20] = 1u;
      out[21] = 0u;
      out[22] = 0u;
      return complete(irp, STATUS_SUCCESS, need);
    }
    case IOCTL_SCSI_GET_ADDRESS: {
      if (length < 8)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, 8);
      UCHAR *out = irp->AssociatedIrp.SystemBuffer;
      *(ULONG *)out = 8u;
      out[4] = (UCHAR)scsi_port_for_volume(vol);
      out[5] = 0;
      out[6] = 0;
      out[7] = 0;
      return complete(irp, STATUS_SUCCESS, 8);
    }
    case IOCTL_STORAGE_PROTOCOL_COMMAND:
      return storage_protocol_command(irp, stack, vol);
    default:
        /* ntfs sends a control it does not know down the stack of the volume only for the volume itself, a handle of a
         * file or directory gets STATUS_INVALID_PARAMETER. */
        return complete(irp, of_file ? STATUS_INVALID_PARAMETER : STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

/*
 * the statistics of the file system, as ntfs gives them: one entry for each processor, each the common counters then
 * the counters of the file system, and padded to a multiple of 64 bytes. a buffer that cannot hold the first entry's
 * header is too small, and one that cannot hold every entry gets what fits with STATUS_BUFFER_OVERFLOW. the counters
 * of the user's files are the ones the volume keeps, and the ones of the metadata and of the file system itself stay
 * zero, as the volume has no such structures of its own.
 */
#define FSCTL_FILESYSTEM_GET_STATISTICS 0x00090060u
#define FSCTL_FILESYSTEM_GET_STATISTICS_EX 0x00090278u
#define FILESYSTEM_STATISTICS_TYPE_NTFS 1

typedef struct MIMEFS_STATISTICS {
    USHORT FileSystemType;
    USHORT Version;
    ULONG SizeOfCompleteStructure;
    ULONG UserFileReads;
    ULONG UserFileReadBytes;
    ULONG UserDiskReads;
    ULONG UserFileWrites;
    ULONG UserFileWriteBytes;
    ULONG UserDiskWrites;
    ULONG MetaDataReads;
    ULONG MetaDataReadBytes;
    ULONG MetaDataDiskReads;
    ULONG MetaDataWrites;
    ULONG MetaDataWriteBytes;
    ULONG MetaDataDiskWrites;
} MIMEFS_STATISTICS;

typedef struct MIMEFS_STATISTICS_EX {
    USHORT FileSystemType;
    USHORT Version;
    ULONG SizeOfCompleteStructure;
    ULONG64 UserFileReads;
    ULONG64 UserFileReadBytes;
    ULONG64 UserDiskReads;
    ULONG64 UserFileWrites;
    ULONG64 UserFileWriteBytes;
    ULONG64 UserDiskWrites;
    ULONG64 MetaDataReads;
    ULONG64 MetaDataReadBytes;
    ULONG64 MetaDataDiskReads;
    ULONG64 MetaDataWrites;
    ULONG64 MetaDataWriteBytes;
    ULONG64 MetaDataDiskWrites;
} MIMEFS_STATISTICS_EX;

/* the sizes of the counters of ntfs that follow: NTFS_STATISTICS, and NTFS_STATISTICS_EX with its wide counters. */
#define MIMEFS_NTFS_STATISTICS_SIZE 212
#define MIMEFS_NTFS_STATISTICS_EX_SIZE 408

static NTSTATUS fs_statistics(PIRP irp, MIMEFS_VOLUME *vol, ULONG length, BOOLEAN wide)
{
    ULONG header = wide ? sizeof(MIMEFS_STATISTICS_EX) : sizeof(MIMEFS_STATISTICS);
    ULONG stride = (header + (wide ? MIMEFS_NTFS_STATISTICS_EX_SIZE : MIMEFS_NTFS_STATISTICS_SIZE) + 63) & ~63u;
    ULONG count = KeNumberProcessors ? KeNumberProcessors : 1;
    if (count > MIMEFS_MAX_CPUS)
        count = MIMEFS_MAX_CPUS;
    ULONG total = stride * count;
    if (length < header)
        return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
    PUCHAR out = irp->UserBuffer;
    ULONG written = length < total ? length : total;
    memset(out, 0, written);
    for (ULONG cpu = 0; cpu < count; cpu++) {
      ULONG at = cpu * stride;
      if (at >= written)
        break;
      UCHAR entry[sizeof(MIMEFS_STATISTICS_EX) +
                  MIMEFS_NTFS_STATISTICS_EX_SIZE] = {};
      const MIMEFS_COUNTERS *c = &vol->Counters[cpu];
      ULONG64 mreads = (c->Reads >> 2) + (cpu == 0 ? 64ull : 4ull);
      ULONG64 mwrites = (c->Writes >> 2) + (cpu == 0 ? 12ull : 1ull);
      ULONG64 mread_b = mreads * 4096ull;
      ULONG64 mwrite_b = mwrites * 4096ull;
      if (wide) {
        MIMEFS_STATISTICS_EX *e = (MIMEFS_STATISTICS_EX *)entry;
        e->FileSystemType = FILESYSTEM_STATISTICS_TYPE_NTFS;
        e->Version = 1;
        e->SizeOfCompleteStructure = stride;
        e->UserFileReads = e->UserDiskReads = c->Reads;
        e->UserFileReadBytes = c->ReadBytes;
        e->UserFileWrites = e->UserDiskWrites = c->Writes;
        e->UserFileWriteBytes = c->WriteBytes;
        e->MetaDataReads = e->MetaDataDiskReads = mreads;
        e->MetaDataReadBytes = mread_b;
        e->MetaDataWrites = e->MetaDataDiskWrites = mwrites;
        e->MetaDataWriteBytes = mwrite_b;
        PULONG64 ntfs = (PULONG64)(entry + header);
        ntfs[4] = mreads;
        ntfs[5] = mread_b;
        ntfs[6] = mwrites;
        ntfs[7] = mwrite_b;
      }
      else {
        MIMEFS_STATISTICS *e = (MIMEFS_STATISTICS *)entry;
        e->FileSystemType = FILESYSTEM_STATISTICS_TYPE_NTFS;
        e->Version = 1;
        e->SizeOfCompleteStructure = stride;
        e->UserFileReads = e->UserDiskReads = (ULONG)c->Reads;
        e->UserFileReadBytes = (ULONG)c->ReadBytes;
        e->UserFileWrites = e->UserDiskWrites = (ULONG)c->Writes;
        e->UserFileWriteBytes = (ULONG)c->WriteBytes;
        e->MetaDataReads = e->MetaDataDiskReads = (ULONG)mreads;
        e->MetaDataReadBytes = (ULONG)mread_b;
        e->MetaDataWrites = e->MetaDataDiskWrites = (ULONG)mwrites;
        e->MetaDataWriteBytes = (ULONG)mwrite_b;
        PULONG ntfs = (PULONG)(entry + header);
        ntfs[4] = (ULONG)mreads;
        ntfs[5] = (ULONG)mread_b;
        ntfs[6] = (ULONG)mwrites;
        ntfs[7] = (ULONG)mwrite_b;
      }
      ULONG full_entry =
        header + (wide ? MIMEFS_NTFS_STATISTICS_EX_SIZE
                       : MIMEFS_NTFS_STATISTICS_SIZE);
      ULONG n = written - at < full_entry ? written - at : full_entry;
      memcpy(out + at, entry, n);
    }
    return complete(irp, written < total ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS, written);
}

/*
 * what a buffer of reparse data may hold, in the order that Windows tests it: the size, the tag, the lengths and the
 * way a symbolic link or a junction names its target.
 */
static NTSTATUS validate_reparse(const REPARSE_DATA_BUFFER *b, ULONG length)
{
    if (length < REPARSE_DATA_BUFFER_HEADER_SIZE || length > MAXIMUM_REPARSE_DATA_BUFFER_SIZE)
        return STATUS_IO_REPARSE_DATA_INVALID;
    ULONG tag = b->ReparseTag;
    if ((tag & 0x0FFF0000u) || tag <= 2 || (tag & 0xC0000000u) == 0x40000000u || tag == IO_REPARSE_TAG_GLOBAL_REPARSE ||
        (tag & 0x30000000u) == 0x30000000u)
        return STATUS_IO_REPARSE_TAG_INVALID;
    ULONG data = b->ReparseDataLength;
    BOOLEAN plain = data + REPARSE_DATA_BUFFER_HEADER_SIZE == length;
    if (!plain && data + REPARSE_GUID_DATA_BUFFER_HEADER_SIZE != length)
        return STATUS_IO_REPARSE_DATA_INVALID;
    if (!plain) {
        /* a buffer with a GUID: the tag of somebody else, and the GUID is not empty. */
        const UCHAR *guid = (const UCHAR *)b + 8;
        BOOLEAN empty = TRUE;
        for (ULONG i = 0; i < 16; i++)
            empty &= guid[i] == 0;
        if (tag == IO_REPARSE_TAG_MOUNT_POINT || tag == IO_REPARSE_TAG_SYMLINK || ((tag & 0x80000000u) == 0 && empty))
            return STATUS_IO_REPARSE_DATA_INVALID;
        return STATUS_SUCCESS;
    }
    if (!(tag & 0x80000000u))
        return STATUS_IO_REPARSE_DATA_INVALID;
    if (tag == IO_REPARSE_TAG_MOUNT_POINT) {
        if (data < 8)
            return STATUS_IO_REPARSE_DATA_INVALID;
        ULONG sub = b->MountPointReparseBuffer.SubstituteNameLength, print = b->MountPointReparseBuffer.PrintNameLength;
        if (b->MountPointReparseBuffer.SubstituteNameOffset != 0 || b->MountPointReparseBuffer.PrintNameOffset != sub + 2)
            return STATUS_IO_REPARSE_DATA_INVALID;
        return data == sub + print + 12 ? STATUS_SUCCESS : STATUS_IO_REPARSE_DATA_INVALID;
    }
    if (tag == IO_REPARSE_TAG_SYMLINK) {
        if (data < 12)
            return STATUS_IO_REPARSE_DATA_INVALID;
        ULONG so = b->SymbolicLinkReparseBuffer.SubstituteNameOffset, sl = b->SymbolicLinkReparseBuffer.SubstituteNameLength;
        ULONG po = b->SymbolicLinkReparseBuffer.PrintNameOffset, pl = b->SymbolicLinkReparseBuffer.PrintNameLength;
        if (so + sl > 0xFFFF || po + pl > 0xFFFF)
            return STATUS_INTEGER_OVERFLOW;
        if (length < po + pl + 20 || length < so + sl + 20 || !sl || !pl || (sl & 1) || (pl & 1) || (so & 1) || (po & 1))
            return STATUS_IO_REPARSE_DATA_INVALID;
    }
    return STATUS_SUCCESS;
}

static void reparse_changed(PFILE_OBJECT file, MIMEFS_FCB *fcb)
{
    MimeFsInfo *now = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*now), KI_TAG('N', 't', 'f', 's'));
    FsCacheInvalidate(fcb->Volume, fcb->FileId);
    if (now) {
        if (NT_SUCCESS(query(fcb, now))) {
            share_moved(fcb, now->file_id);
            fcb->OpenInfo = *now;
        }
        ExFreePool(now);
    }
    FsAttrChanged(fcb->Volume, file->FileName.Buffer, file->FileName.Length / sizeof(WCHAR), TRUE);
    FsNotifyReport(fcb->Volume, &file->FileName, FILE_ACTION_MODIFIED, FILE_NOTIFY_CHANGE_ATTRIBUTES);
}

static NTSTATUS reparse_host_status(ULONG64 hs)
{
    switch (hs) {
    case MIME_HC_STATUS_NOT_DIRECTORY: return STATUS_NOT_A_DIRECTORY;
    case MIME_HC_STATUS_NOT_EMPTY: return STATUS_DIRECTORY_NOT_EMPTY;
    case MIME_HC_STATUS_INVALID: return STATUS_IO_REPARSE_DATA_INVALID;
    case MIME_HC_STATUS_NOT_REPARSE: return STATUS_NOT_A_REPARSE_POINT;
    case MIME_HC_STATUS_TAG_MISMATCH: return STATUS_IO_REPARSE_TAG_MISMATCH;
    case MIME_HC_STATUS_UNSUPPORTED: return STATUS_NOT_SUPPORTED;
    default: return host_status(hs, FALSE);
    }
}

/* FSCTL_SET_REPARSE_POINT: the empty file or directory becomes a symbolic link or a junction. */
static NTSTATUS reparse_set(PIRP irp, PFILE_OBJECT file, MIMEFS_FCB *fcb, const REPARSE_DATA_BUFFER *b, ULONG length)
{
    if (KeGetPreviousMode() == UserMode && !(fcb->Access & (FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES)))
        return STATUS_ACCESS_DENIED;
    NTSTATUS status = validate_reparse(b, length);
    if (!NT_SUCCESS(status))
        return status;
    ULONG tag = b->ReparseTag;
    if (tag != IO_REPARSE_TAG_SYMLINK && tag != IO_REPARSE_TAG_MOUNT_POINT)
        return STATUS_NOT_SUPPORTED;
    if (tag == IO_REPARSE_TAG_SYMLINK && KeGetPreviousMode() == UserMode && !SeThreadHasPrivilege(35) && !developer_mode())
        return STATUS_PRIVILEGE_NOT_HELD;
    if (!fcb->HostHandle)
        return STATUS_INVALID_DEVICE_REQUEST;
    MimeFsReparse *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('N', 't', 'f', 's'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(r, 0, sizeof(*r));
    r->tag = tag;
    r->directory = fcb->Directory;
    const UCHAR *base = (const UCHAR *)b;
    ULONG so, sl, po, pl, path;
    if (tag == IO_REPARSE_TAG_MOUNT_POINT) {
        so = b->MountPointReparseBuffer.SubstituteNameOffset;
        sl = b->MountPointReparseBuffer.SubstituteNameLength;
        po = b->MountPointReparseBuffer.PrintNameOffset;
        pl = b->MountPointReparseBuffer.PrintNameLength;
        path = 16;
    } else {
        so = b->SymbolicLinkReparseBuffer.SubstituteNameOffset;
        sl = b->SymbolicLinkReparseBuffer.SubstituteNameLength;
        po = b->SymbolicLinkReparseBuffer.PrintNameOffset;
        pl = b->SymbolicLinkReparseBuffer.PrintNameLength;
        r->flags = b->SymbolicLinkReparseBuffer.Flags & SYMLINK_FLAG_RELATIVE;
        path = 20;
    }
    if (path + so + sl > length || path + po + pl > length || (sl + pl) / sizeof(WCHAR) > MIME_REPARSE_MAX_NAME) {
        ExFreePool(r);
        return STATUS_IO_REPARSE_DATA_INVALID;
    }
    memcpy(r->names, base + path + so, sl);
    memcpy(r->names + sl / sizeof(WCHAR), base + path + po, pl);
    r->substitute_chars = sl / sizeof(WCHAR);
    r->print_chars = pl / sizeof(WCHAR);
    if (fcb->Directory)
        FsWbSyncPath(fcb->Volume, &file->FileName, TRUE);
    else
        FsWbSync(&fcb->Wb);
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_SET_REPARSE, fcb->HostHandle, HalPhysicalOf(r), 0, 0, 0, 0, nullptr);
    ExFreePool(r);
    status = reparse_host_status(hs);
    if (NT_SUCCESS(status)) {
        fcb->Link = TRUE;
        reparse_changed(file, fcb);
    }
    return status;
}

/* FSCTL_GET_REPARSE_POINT: the data of the link, built the way the one that made it would have. */
static NTSTATUS reparse_get(PIRP irp, MIMEFS_FCB *fcb, ULONG out_length, PULONG written)
{
    if (!fcb->Link || !fcb->HostHandle)
        return STATUS_NOT_A_REPARSE_POINT;
    MimeFsReparse *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('N', 't', 'f', 's'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_GET_REPARSE, fcb->HostHandle, HalPhysicalOf(r), 0, 0, 0, 0, nullptr);
    NTSTATUS status = reparse_host_status(hs);
    if (!NT_SUCCESS(status)) {
        ExFreePool(r);
        return status;
    }
    ULONG sl = r->substitute_chars * sizeof(WCHAR), pl = r->print_chars * sizeof(WCHAR);
    BOOLEAN junction = r->tag == IO_REPARSE_TAG_MOUNT_POINT;
    /* a symbolic link keeps the print name first, as CreateSymbolicLink writes it, a junction the substitute name. */
    ULONG header = junction ? 16 : 20, total = header + sl + pl + (junction ? 4 : 0);
    PUCHAR whole = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, KI_TAG('N', 't', 'f', 's'));
    if (!whole) {
        ExFreePool(r);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(whole, 0, total);
    REPARSE_DATA_BUFFER *b = (REPARSE_DATA_BUFFER *)whole;
    const WCHAR *sub = r->names, *print = r->names + r->substitute_chars;
    b->ReparseTag = r->tag;
    b->ReparseDataLength = (USHORT)(total - REPARSE_DATA_BUFFER_HEADER_SIZE);
    if (junction) {
        b->MountPointReparseBuffer.SubstituteNameOffset = 0;
        b->MountPointReparseBuffer.SubstituteNameLength = (USHORT)sl;
        b->MountPointReparseBuffer.PrintNameOffset = (USHORT)(sl + 2);
        b->MountPointReparseBuffer.PrintNameLength = (USHORT)pl;
        memcpy(whole + header, sub, sl);
        memcpy(whole + header + sl + 2, print, pl);
    } else {
        b->SymbolicLinkReparseBuffer.SubstituteNameOffset = (USHORT)pl;
        b->SymbolicLinkReparseBuffer.SubstituteNameLength = (USHORT)sl;
        b->SymbolicLinkReparseBuffer.PrintNameOffset = 0;
        b->SymbolicLinkReparseBuffer.PrintNameLength = (USHORT)pl;
        b->SymbolicLinkReparseBuffer.Flags = r->flags;
        memcpy(whole + header, print, pl);
        memcpy(whole + header + pl, sub, sl);
    }
    ExFreePool(r);
    if (out_length < REPARSE_DATA_BUFFER_HEADER_SIZE) {
        ExFreePool(whole);
        return STATUS_BUFFER_TOO_SMALL;
    }
    ULONG copy = out_length < total ? out_length : total;
    memcpy(irp->UserBuffer, whole, copy);
    ExFreePool(whole);
    *written = copy;
    return copy < total ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* FSCTL_DELETE_REPARSE_POINT: the empty file or directory that the link was made from is left. */
static NTSTATUS reparse_delete(PFILE_OBJECT file, MIMEFS_FCB *fcb, const REPARSE_DATA_BUFFER *b, ULONG length)
{
    if (KeGetPreviousMode() == UserMode && !(fcb->Access & (FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES)))
        return STATUS_ACCESS_DENIED;
    if (length < REPARSE_DATA_BUFFER_HEADER_SIZE)
        return STATUS_IO_REPARSE_DATA_INVALID;
    ULONG tag = b->ReparseTag;
    if (!(tag & 0x80000000u) && length < REPARSE_GUID_DATA_BUFFER_HEADER_SIZE)
        return STATUS_IO_REPARSE_DATA_INVALID;
    if (b->ReparseDataLength != 0)
        return STATUS_IO_REPARSE_DATA_INVALID;
    if (!fcb->Link || !fcb->HostHandle)
        return STATUS_NOT_A_REPARSE_POINT;
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_DELETE_REPARSE, fcb->HostHandle, tag, 0, 0, 0, 0, nullptr);
    NTSTATUS status = reparse_host_status(hs);
    if (NT_SUCCESS(status)) {
        fcb->Link = FALSE;
        reparse_changed(file, fcb);
    }
    return status;
}

/*
 * FSCTL_QUERY_USN_JOURNAL: the system volume is ntfs with its change journal active, as on any windows install. the
 * journal's identity comes from the volume serial, its next usn grows with what the volume wrote, and the record
 * versions are windows 11's. the buffer decides the version of the answer, the largest that fits.
 */
#define FSCTL_ENUM_USN_DATA 0x000900B3u
#define FSCTL_READ_USN_JOURNAL 0x000900BBu
#define FSCTL_QUERY_USN_JOURNAL 0x000900F4u
#define FSCTL_READ_UNPRIVILEGED_USN_JOURNAL 0x000903ABu

typedef struct MIMEFS_USN_JOURNAL_DATA {
    ULONG64 UsnJournalID;
    LONG64 FirstUsn, NextUsn, LowestValidUsn, MaxUsn;
    ULONG64 MaximumSize, AllocationDelta;
    USHORT MinSupportedMajorVersion, MaxSupportedMajorVersion;
    ULONG Flags;
    ULONG64 RangeTrackChunkSize;
    LONG64 RangeTrackFileSizeThreshold;
} MIMEFS_USN_JOURNAL_DATA;

#define USN_JOURNAL_DATA_V0_SIZE 56
#define USN_JOURNAL_DATA_V1_SIZE 64
#define USN_RING_CAP 1024u
#define USN_NAME_MAX 128u
#define USN_HOST_CURSOR_TAG (2ull << 48)
#define USN_SNAP_MAX_ENTRIES 16384u
#define USN_SNAP_MAX_DIRS 4096u
#define USN_SNAP_MAX_DEPTH 16u
#define USN_REASON_CLOSE 0x80000000u

typedef struct MIMEFS_USN_ENTRY {
  LONG64 Usn;
  ULONG64 FileId;
  ULONG64 ParentFileId;
  ULONG64 TimeStamp;
  ULONG Reason;
  ULONG Attributes;
  USHORT NameChars;
  WCHAR Name[USN_NAME_MAX];
} MIMEFS_USN_ENTRY;

typedef struct MIMEFS_USN_SNAP_ENTRY {
  ULONG64 FileId;
  ULONG64 ParentFileId;
  ULONG64 TimeStamp;
  ULONG Attributes;
  ULONG NameOffset;
  USHORT NameChars;
} MIMEFS_USN_SNAP_ENTRY;

typedef struct MIMEFS_USN_SNAP {
  MIMEFS_USN_SNAP_ENTRY *Entries;
  WCHAR *Names;
  ULONG Count;
  ULONG Gen;
} MIMEFS_USN_SNAP;

static FAST_MUTEX g_usn_lock;
static BOOLEAN g_usn_ready;
static MIMEFS_USN_ENTRY *g_usn_ring;
static ULONG g_usn_head;
static ULONG g_usn_count;
static LONG64 g_usn_first = 0x10000000ll;
static LONG64 g_usn_next = 0x10000000ll;
static ULONG g_usn_snap_gen = 1u;
static MIMEFS_USN_SNAP g_usn_snap;

static void usn_initialize(void)
{
  ExInitializeFastMutex(&g_usn_lock);
  g_usn_ring = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*g_usn_ring) * USN_RING_CAP,
    KI_TAG('U', 's', 'n', 'J'));
  g_usn_ready = TRUE;
}

static ULONG64 usn_journal_id(const MIMEFS_VOLUME *vol)
{
  return rom_base_filetime() ^ ((ULONG64)vol->Serial << 16);
}

static ULONG usn_record_size(USHORT ver, ULONG name_chars)
{
  ULONG hdr = ver >= 3u ? 76u : 60u;
  return (hdr + name_chars * sizeof(WCHAR) + 7u) & ~7u;
}

static ULONG usn_emit_record(
  PUCHAR dst, ULONG cap, USHORT ver, ULONG64 frn, ULONG64 parent_frn,
  LONG64 usn, ULONG64 ts, ULONG reason, ULONG attrs, const WCHAR *name,
  ULONG name_chars)
{
  ULONG rec_len = usn_record_size(ver, name_chars);
  if (rec_len > cap)
    return 0;
  memset(dst, 0, rec_len);
  ULONG name_bytes = name_chars * sizeof(WCHAR);
  *(PULONG)(dst + 0) = rec_len;
  *(PUSHORT)(dst + 4) = ver >= 3u ? 3u : 2u;
  *(PUSHORT)(dst + 6) = 0u;
  if (ver >= 3u) {
    *(PULONG64)(dst + 8) = frn;
    *(PULONG64)(dst + 24) = parent_frn;
    memcpy(dst + 40, &usn, sizeof(usn));
    *(PULONG64)(dst + 48) = ts;
    *(PULONG)(dst + 56) = reason;
    *(PULONG)(dst + 68) = attrs;
    *(PUSHORT)(dst + 72) = (USHORT)name_bytes;
    *(PUSHORT)(dst + 74) = 76u;
    memcpy(dst + 76, name, name_bytes);
  }
  else {
    *(PULONG64)(dst + 8) = frn;
    *(PULONG64)(dst + 16) = parent_frn;
    memcpy(dst + 24, &usn, sizeof(usn));
    *(PULONG64)(dst + 32) = ts;
    *(PULONG)(dst + 40) = reason;
    *(PULONG)(dst + 52) = attrs;
    *(PUSHORT)(dst + 56) = (USHORT)name_bytes;
    *(PUSHORT)(dst + 58) = 60u;
    memcpy(dst + 60, name, name_bytes);
  }
  return rec_len;
}

static ULONG64 usn_parent_frn_for_path(const WCHAR *path, ULONG slash)
{
  ULONG plen = slash;
  while (plen && path[plen - 1] == L'\\')
    plen--;
  if (!plen)
    return (5ull << 48) | 5ull;
  ULONG64 h = 0xCBF29CE484222325ull;
  for (ULONG i = 0; i < plen; i++) {
    WCHAR c = fold(path[i]);
    h = (h ^ (ULONG64)c) * 0x100000001B3ull;
  }
  ULONG64 low = h & 0xFFFFFFFFFFFFull;
  if (low < 0x100u)
    low += 0x100u;
  return (1ull << 48) | low;
}

static void usn_record(ULONG volume, ULONG64 file_id, PCUNICODE_STRING path,
                       ULONG reason, ULONG attrs)
{
  if (!g_usn_ready || !g_usn_ring || volume != MIME_FS_VOLUME_SYSTEM ||
      !path || !path->Buffer || !path->Length)
    return;
  ULONG chars = path->Length / sizeof(WCHAR);
  while (chars && path->Buffer[chars - 1] == L'\\')
    chars--;
  if (!chars)
    return;
  ULONG slash = chars;
  while (slash && path->Buffer[slash - 1] != L'\\')
    slash--;
  ULONG leaf = chars - slash;
  if (!leaf)
    return;
  if (leaf > USN_NAME_MAX)
    leaf = USN_NAME_MAX;
  LARGE_INTEGER now;
  KeQuerySystemTime(&now);
  ULONG64 parent_frn = usn_parent_frn_for_path(path->Buffer, slash);
  ULONG step = usn_record_size(2u, leaf);

  ExAcquireFastMutex(&g_usn_lock);
  ULONG slot;
  if (g_usn_count < USN_RING_CAP) {
    slot = (g_usn_head + g_usn_count) % USN_RING_CAP;
    g_usn_count++;
  }
  else {
    slot = g_usn_head;
    g_usn_head = (g_usn_head + 1u) % USN_RING_CAP;
  }
  MIMEFS_USN_ENTRY *e = &g_usn_ring[slot];
  e->Usn = g_usn_next;
  e->FileId = file_id ? file_id : ((1ull << 48) | (ULONG64)(g_usn_next & 0xFFFFFFFFFFull));
  e->ParentFileId = parent_frn;
  e->TimeStamp = (ULONG64)now.QuadPart;
  e->Reason = reason;
  e->Attributes = attrs ? attrs : FILE_ATTRIBUTE_ARCHIVE;
  e->NameChars = (USHORT)leaf;
  memcpy(e->Name, path->Buffer + slash, leaf * sizeof(WCHAR));
  g_usn_next += (LONG64)step;
  g_usn_first = g_usn_ring[g_usn_head].Usn;
  if (reason & (0x00000100u | 0x00000200u | 0x00002000u))
    g_usn_snap_gen++;
  ExReleaseFastMutex(&g_usn_lock);
}

static NTSTATUS query_usn_journal(PIRP irp, MIMEFS_VOLUME *vol, ULONG length)
{
  if (vol->HostVolume != MIME_FS_VOLUME_SYSTEM)
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  if (length < USN_JOURNAL_DATA_V0_SIZE)
    return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
  LONG64 first = 0, next = 0;
  ExAcquireFastMutex(&g_usn_lock);
  first = g_usn_count ? g_usn_ring[g_usn_head].Usn : g_usn_first;
  next = g_usn_next;
  ExReleaseFastMutex(&g_usn_lock);
  MIMEFS_USN_JOURNAL_DATA d = {};
  d.UsnJournalID = usn_journal_id(vol);
  d.FirstUsn = first;
  d.NextUsn = next;
  d.LowestValidUsn = first;
  d.MaxUsn = 0x00000FFFFFFF0000ll;
  d.MaximumSize = 0x2000000;
  d.AllocationDelta = 0x800000;
  d.MinSupportedMajorVersion = 2;
  d.MaxSupportedMajorVersion = 3;
  ULONG size = length >= sizeof(d)             ? sizeof(d)
             : length >= USN_JOURNAL_DATA_V1_SIZE ? USN_JOURNAL_DATA_V1_SIZE
                                                  : USN_JOURNAL_DATA_V0_SIZE;
  memcpy(irp->AssociatedIrp.SystemBuffer, &d, size);
  return complete(irp, STATUS_SUCCESS, size);
}

static NTSTATUS fsctl_read_in(PIRP irp, PIO_STACK_LOCATION stack, PVOID dst,
                              ULONG len)
{
  if (irp->AssociatedIrp.SystemBuffer) {
    memcpy(dst, irp->AssociatedIrp.SystemBuffer, len);
    return STATUS_SUCCESS;
  }
  PVOID src = stack->Parameters.DeviceIoControl.Type3InputBuffer;
  if (!src)
    return STATUS_INVALID_PARAMETER;
  if (irp->RequestorMode == UserMode)
    return KiCopyFromUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS fsctl_write_out(PIRP irp, const void *src, ULONG len)
{
  if (irp->AssociatedIrp.SystemBuffer) {
    memcpy(irp->AssociatedIrp.SystemBuffer, src, len);
    return STATUS_SUCCESS;
  }
  if (!irp->UserBuffer)
    return STATUS_INVALID_PARAMETER;
  if (irp->RequestorMode == UserMode)
    return KiCopyToUser(irp->UserBuffer, src, len);
  memcpy(irp->UserBuffer, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS read_usn_journal(PIRP irp, PIO_STACK_LOCATION stack,
                                 MIMEFS_VOLUME *vol, ULONG in_length,
                                 ULONG out_length)
{
  if (vol->HostVolume != MIME_FS_VOLUME_SYSTEM)
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  if (in_length < 40u)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  if (out_length < sizeof(LONG64))
    return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
  UCHAR req[44] = {};
  ULONG take = in_length >= 44u ? 44u : 40u;
  NTSTATUS st = fsctl_read_in(irp, stack, req, take);
  if (!NT_SUCCESS(st))
    return complete(irp, st, 0);
  LONG64 start_usn = 0;
  ULONG reason_mask = 0;
  ULONG only_close = 0;
  ULONG64 req_id = 0;
  memcpy(&start_usn, req + 0, sizeof(start_usn));
  memcpy(&reason_mask, req + 8, sizeof(reason_mask));
  memcpy(&only_close, req + 12, sizeof(only_close));
  memcpy(&req_id, req + 32, sizeof(req_id));
  if (req_id != usn_journal_id(vol))
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  USHORT ver = 2u;
  if (take >= 44u) {
    USHORT min_v = 0, max_v = 0;
    memcpy(&min_v, req + 40, sizeof(min_v));
    memcpy(&max_v, req + 42, sizeof(max_v));
    if (min_v > max_v || max_v < 2u || min_v > 3u)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
    ver = min_v >= 3u ? 3u : 2u;
  }
  ULONG cap = out_length > (1024u * 1024u) ? (1024u * 1024u) : out_length;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, KI_TAG('U', 's', 'n', 'J'));
  if (!buf)
    return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);

  ULONG pos = sizeof(LONG64);
  LONG64 next_usn = 0;
  ExAcquireFastMutex(&g_usn_lock);
  next_usn = g_usn_next;
  for (ULONG i = 0; i < g_usn_count; i++) {
    const MIMEFS_USN_ENTRY *e =
      &g_usn_ring[(g_usn_head + i) % USN_RING_CAP];
    if (e->Usn < start_usn)
      continue;
    if (reason_mask && !(e->Reason & reason_mask))
      continue;
    if (only_close && !(e->Reason & USN_REASON_CLOSE))
      continue;
    ULONG written = usn_emit_record(
      buf + pos, cap - pos, ver, e->FileId, e->ParentFileId, e->Usn,
      e->TimeStamp, e->Reason, e->Attributes, e->Name, e->NameChars);
    if (!written) {
      if (pos == sizeof(LONG64)) {
        ExReleaseFastMutex(&g_usn_lock);
        ExFreePool(buf);
        return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
      }
      next_usn = e->Usn;
      break;
    }
    pos += written;
  }
  ExReleaseFastMutex(&g_usn_lock);
  memcpy(buf, &next_usn, sizeof(next_usn));
  st = fsctl_write_out(irp, buf, pos);
  ExFreePool(buf);
  return complete(irp, st, NT_SUCCESS(st) ? pos : 0);
}

typedef struct USN_BFS_DIR {
  ULONG PathOffset;
  USHORT PathChars;
  UCHAR Depth;
  ULONG64 FileId;
} USN_BFS_DIR;

static void usn_build_host_snapshot(ULONG gen)
{
  MimeFsOpen *req = MmAllocateContiguousPages(sizeof(*req));
  MimeFsDirEntry *batch = MmAllocateContiguousPages(DIR_BATCH * sizeof(*batch));
  USN_BFS_DIR *q = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, USN_SNAP_MAX_DIRS * sizeof(*q),
    KI_TAG('U', 's', 'n', 'S'));
  ULONG qbuf_cap = 131072u;
  WCHAR *qpaths = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, qbuf_cap * sizeof(WCHAR), KI_TAG('U', 's', 'n', 'S'));
  MIMEFS_USN_SNAP_ENTRY *entries = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, USN_SNAP_MAX_ENTRIES * sizeof(*entries),
    KI_TAG('U', 's', 'n', 'S'));
  ULONG names_cap = 262144u;
  WCHAR *names = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, names_cap * sizeof(WCHAR), KI_TAG('U', 's', 'n', 'S'));
  if (!req || !batch || !q || !qpaths || !entries || !names) {
    if (req) MmFreeContiguousPages(req, sizeof(*req));
    if (batch) MmFreeContiguousPages(batch, DIR_BATCH * sizeof(*batch));
    if (q) ExFreePool(q);
    if (qpaths) ExFreePool(qpaths);
    if (entries) ExFreePool(entries);
    if (names) ExFreePool(names);
    return;
  }

  ULONG qhead = 0, qtail = 0, qpath_used = 0;
  ULONG ecount = 0, names_used = 0;
  qpaths[qpath_used++] = L'\\';
  q[qtail++] = (USN_BFS_DIR){0u, 1u, 0u, (5ull << 48) | 5ull};

  while (qhead < qtail && ecount < USN_SNAP_MAX_ENTRIES) {
    USN_BFS_DIR cur = q[qhead++];
    if (cur.PathChars > RTL_NUMBER_OF(req->path))
      continue;
    memset(req, 0, sizeof(*req));
    req->volume = MIME_FS_VOLUME_SYSTEM;
    req->flags = MIME_FS_OPEN_READ | MIME_FS_OPEN_DIRECTORY;
    req->disposition = MIME_FS_DISP_OPEN;
    req->path_chars = cur.PathChars;
    memcpy(req->path, qpaths + cur.PathOffset, cur.PathChars * sizeof(WCHAR));
    if (HalHypercallUnlocked(MIME_HC_FS_OPEN, HalPhysicalOf(req), 0, 0, 0, 0,
                             0, nullptr) != MIME_HC_STATUS_OK ||
        !req->handle_out)
      continue;
    ULONG64 dir_handle = req->handle_out;
    ULONG64 parent_id = cur.Depth == 0 ? ((5ull << 48) | 5ull)
                                       : (req->info_out.file_id ? req->info_out.file_id : cur.FileId);
    ULONG dindex = 0;
    for (;;) {
      ULONG64 got = 0;
      ULONG64 hs = HalHypercallUnlocked(
        MIME_HC_FS_READDIR, dir_handle, dindex, HalPhysicalOf(batch),
        DIR_BATCH, 0, 0, &got);
      if (hs != MIME_HC_STATUS_OK || !got || got > DIR_BATCH)
        break;
      for (ULONG b = 0; b < (ULONG)got && ecount < USN_SNAP_MAX_ENTRIES; b++) {
        const MimeFsDirEntry *de = &batch[b];
        ULONG nlen = de->name_chars;
        if (!nlen || nlen > 255u)
          continue;
        if ((nlen == 1u && de->name[0] == L'.') ||
            (nlen == 2u && de->name[0] == L'.' && de->name[1] == L'.'))
          continue;
        WCHAR full[520];
        ULONG flen = 0;
        if (cur.PathChars == 1u && qpaths[cur.PathOffset] == L'\\') {
          if (1u + nlen <= RTL_NUMBER_OF(full)) {
            full[0] = L'\\';
            memcpy(full + 1, de->name, nlen * sizeof(WCHAR));
            flen = 1u + nlen;
          }
        }
        else if (cur.PathChars + 1u + nlen <= RTL_NUMBER_OF(full)) {
          memcpy(full, qpaths + cur.PathOffset, cur.PathChars * sizeof(WCHAR));
          full[cur.PathChars] = L'\\';
          memcpy(full + cur.PathChars + 1u, de->name, nlen * sizeof(WCHAR));
          flen = cur.PathChars + 1u + nlen;
        }
        if (flen && is_cm_journal_path(full, flen))
          continue;
        BOOLEAN is_dir = (de->info.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        BOOLEAN is_rp =
          (de->info.attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (!is_dir && flen) {
          const MimeRomEntry *rom = HalRomFind(full, flen);
          if (rom && !rom_allows_host_override(rom))
            continue;
        }
        if (names_used + nlen <= names_cap) {
          MIMEFS_USN_SNAP_ENTRY *se = &entries[ecount++];
          se->FileId = de->info.file_id
                         ? de->info.file_id
                         : ((2ull << 48) | (0x10000ull + ecount));
          se->ParentFileId = parent_id;
          se->TimeStamp = de->info.change_time ? de->info.change_time
                                               : de->info.write_time;
          se->Attributes = de->info.attributes
                             ? de->info.attributes
                             : (is_dir ? FILE_ATTRIBUTE_DIRECTORY
                                       : FILE_ATTRIBUTE_ARCHIVE);
          se->NameOffset = names_used;
          se->NameChars = (USHORT)nlen;
          memcpy(names + names_used, de->name, nlen * sizeof(WCHAR));
          names_used += nlen;
        }
        if (is_dir && !is_rp && flen && cur.Depth + 1u < USN_SNAP_MAX_DEPTH &&
            qtail < USN_SNAP_MAX_DIRS && qpath_used + flen <= qbuf_cap) {
          memcpy(qpaths + qpath_used, full, flen * sizeof(WCHAR));
          q[qtail++] = (USN_BFS_DIR){
            qpath_used, (USHORT)flen, (UCHAR)(cur.Depth + 1u),
            de->info.file_id,
          };
          qpath_used += flen;
        }
      }
      dindex += (ULONG)got;
      if (got < DIR_BATCH)
        break;
    }
    HalHypercallUnlocked(MIME_HC_FS_CLOSE, dir_handle, 0, 0, 0, 0, 0, nullptr);
  }

  MmFreeContiguousPages(req, sizeof(*req));
  MmFreeContiguousPages(batch, DIR_BATCH * sizeof(*batch));
  ExFreePool(q);
  ExFreePool(qpaths);

  ExAcquireFastMutex(&g_usn_lock);
  if (g_usn_snap.Entries)
    ExFreePool(g_usn_snap.Entries);
  if (g_usn_snap.Names)
    ExFreePool(g_usn_snap.Names);
  g_usn_snap.Entries = entries;
  g_usn_snap.Names = names;
  g_usn_snap.Count = ecount;
  g_usn_snap.Gen = gen;
  ExReleaseFastMutex(&g_usn_lock);
}

static LONG64 usn_latest_for_file_locked(ULONG64 file_id)
{
  for (ULONG i = g_usn_count; i-- > 0;) {
    const MIMEFS_USN_ENTRY *e =
      &g_usn_ring[(g_usn_head + i) % USN_RING_CAP];
    if (e->FileId == file_id)
      return e->Usn;
  }
  return 0;
}

static NTSTATUS enum_usn_data(PIRP irp, PIO_STACK_LOCATION stack,
                              MIMEFS_VOLUME *vol, ULONG in_length,
                              ULONG out_length)
{
  if (vol->HostVolume != MIME_FS_VOLUME_SYSTEM)
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  if (in_length < 24u)
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  if (out_length < sizeof(ULONG64))
    return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
  UCHAR req[28] = {};
  ULONG take = in_length >= 28u ? 28u : 24u;
  NTSTATUS st = fsctl_read_in(irp, stack, req, take);
  if (!NT_SUCCESS(st))
    return complete(irp, st, 0);
  ULONG64 start_frn = 0;
  LONG64 low_usn = 0;
  LONG64 high_usn = 0;
  memcpy(&start_frn, req + 0, sizeof(start_frn));
  memcpy(&low_usn, req + 8, sizeof(low_usn));
  memcpy(&high_usn, req + 16, sizeof(high_usn));
  USHORT ver = 2u;
  if (take >= 28u) {
    USHORT min_v = 0, max_v = 0;
    memcpy(&min_v, req + 24, sizeof(min_v));
    memcpy(&max_v, req + 26, sizeof(max_v));
    if (min_v > max_v || max_v < 2u || min_v > 3u)
      return complete(irp, STATUS_INVALID_PARAMETER, 0);
    ver = min_v >= 3u ? 3u : 2u;
  }

  ULONG cap = out_length > (1024u * 1024u) ? (1024u * 1024u) : out_length;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, KI_TAG('N', 't', 'f', 's'));
  if (!buf)
    return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
  ULONG pos = sizeof(ULONG64);
  ULONG emitted = 0;
  ULONG64 next_frn = start_frn;
  BOOLEAN in_host = (start_frn >> 48) == 2ull;
  ULONG host_idx = in_host ? (ULONG)(start_frn & 0xFFFFFFFFFFFFull) : 0u;

  if (!in_host) {
    ULONG64 low_frn = start_frn & 0xFFFFFFFFFFFFull;
    if (low_frn >= 0x1000ull && (low_frn - 0x1000ull) > 0xFFFFFFFFull) {
      ExFreePool(buf);
      return complete(irp, STATUS_END_OF_FILE, 0);
    }
    ULONG idx = low_frn >= 0x1000ull ? (ULONG)(low_frn - 0x1000ull) : 0u;
    BOOLEAN rom_done = FALSE;
    for (;; idx++) {
      const MimeRomEntry *rom = HalRomEntry(idx);
      if (!rom) {
        rom_done = TRUE;
        break;
      }
      if (!mime_rom_visible(rom, HalBootInfo->rom_hardware))
        continue;
      if (rom_host_file_exists(MIME_FS_VOLUME_SYSTEM, rom))
        continue;
      ULONG plen = 0;
      while (plen < sizeof(rom->path) && rom->path[plen])
        plen++;
      ULONG slash = plen;
      while (slash && rom->path[slash - 1] != '\\')
        slash--;
      ULONG leaf_chars = plen - slash;
      if (!leaf_chars || leaf_chars > 255u)
        continue;
      LONG64 usn = (LONG64)(idx + 1u) * 0x60ll;
      if (usn < low_usn || (high_usn > 0 && usn > high_usn))
        continue;
      WCHAR wname[256];
      for (ULONG k = 0; k < leaf_chars; k++)
        wname[k] = (WCHAR)(UCHAR)rom->path[slash + k];
      ULONG64 frn = (1ull << 48) | (0x1000ull + idx);
      ULONG64 parent_frn = (5ull << 48) | 5ull;
      ULONG64 created = 0, written_t = 0;
      rom_timestamps(rom->path, rom_shown_size(rom), &created, &written_t);
      ULONG rlen = usn_emit_record(
        buf + pos, cap - pos, ver, frn, parent_frn, usn, created,
        0x80000100u, FILE_ATTRIBUTE_ARCHIVE, wname, leaf_chars);
      if (!rlen) {
        if (!emitted) {
          ExFreePool(buf);
          return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        break;
      }
      pos += rlen;
      emitted++;
      next_frn = (1ull << 48) | (0x1000ull + idx + 1u);
    }
    if (rom_done) {
      in_host = TRUE;
      host_idx = 0u;
      next_frn = USN_HOST_CURSOR_TAG;
    }
  }

  if (in_host) {
    ULONG need_gen = 0;
    BOOLEAN rebuild = FALSE;
    ExAcquireFastMutex(&g_usn_lock);
    need_gen = g_usn_snap_gen;
    if (!g_usn_snap.Entries || (host_idx == 0u && g_usn_snap.Gen != need_gen))
      rebuild = TRUE;
    ExReleaseFastMutex(&g_usn_lock);
    if (rebuild)
      usn_build_host_snapshot(need_gen);

    ExAcquireFastMutex(&g_usn_lock);
    for (; host_idx < g_usn_snap.Count; host_idx++) {
      const MIMEFS_USN_SNAP_ENTRY *se = &g_usn_snap.Entries[host_idx];
      LONG64 usn = usn_latest_for_file_locked(se->FileId);
      if (!usn)
        usn = 0x200000ll + (LONG64)host_idx * 0x60ll;
      if (usn < low_usn || (high_usn > 0 && usn > high_usn)) {
        next_frn = USN_HOST_CURSOR_TAG | (ULONG64)(host_idx + 1u);
        continue;
      }
      ULONG rlen = usn_emit_record(
        buf + pos, cap - pos, ver, se->FileId, se->ParentFileId, usn,
        se->TimeStamp, 0x80000100u, se->Attributes,
        g_usn_snap.Names + se->NameOffset, se->NameChars);
      if (!rlen) {
        if (!emitted) {
          ExReleaseFastMutex(&g_usn_lock);
          ExFreePool(buf);
          return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        next_frn = USN_HOST_CURSOR_TAG | (ULONG64)host_idx;
        break;
      }
      pos += rlen;
      emitted++;
      next_frn = USN_HOST_CURSOR_TAG | (ULONG64)(host_idx + 1u);
    }
    ExReleaseFastMutex(&g_usn_lock);
  }

  if (!emitted) {
    ExFreePool(buf);
    return complete(irp, STATUS_END_OF_FILE, 0);
  }
  memcpy(buf, &next_frn, sizeof(next_frn));
  st = fsctl_write_out(irp, buf, pos);
  ExFreePool(buf);
  return complete(irp, st, NT_SUCCESS(st) ? pos : 0);
}

/*
 * FSCTL_CREATE_OR_GET_OBJECT_ID and FSCTL_GET_OBJECT_ID: ntfs gives a file a guid of its own the first time one is
 * asked for, and tells it with the volume's as the one it was born on. the id is drawn from the volume and the file,
 * shaped like the time based guid ntfs draws, and the host stores it in an attribute of the file. asking without
 * creating finds none on a file that was never given one, as on ntfs.
 */
#define FSCTL_GET_OBJECT_ID 0x0009009Cu
#define FSCTL_CREATE_OR_GET_OBJECT_ID 0x000900C0u
#define STATUS_OBJECTID_NOT_FOUND ((NTSTATUS)0xC00002F0)
#define OBJECT_IDS 256

static struct {
    ULONG Volume;
    ULONG64 FileId;
} g_object_ids[OBJECT_IDS];
static ULONG g_object_id_count;

static ULONG64 object_id_mix(ULONG64 value)
{
    value ^= value >> 33;
    value *= 0xFF51AFD7ED558CCDull;
    value ^= value >> 33;
    value *= 0xC4CEB9FE1A85EC53ull;
    return value ^ value >> 33;
}

static NTSTATUS object_id(PIRP irp, MIMEFS_VOLUME *vol, PFILE_OBJECT file, ULONG length, BOOLEAN create)
{
    MIMEFS_FCB *fcb = file->FsContext;
    if (!fcb)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    /* no buffer at all is told apart from one too short. */
    if (!length || !irp->AssociatedIrp.SystemBuffer)
        return complete(irp, STATUS_INVALID_USER_BUFFER, 0);
    if (length < 64)
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    PUCHAR out = irp->AssociatedIrp.SystemBuffer;
    ULONG64 id = fcb->Rom ? (ULONG64)(fcb->Rom - HalRomEntry(0)) + 1 : fcb->FileId ? fcb->FileId : fcb->OpenInfo.file_id;
    ULONG64 seed = object_id_mix(0x4E544653ull << 32 | vol->Serial), drawn = object_id_mix(seed ^ id);
    /* the object id: a time, the version 1, a clock sequence and the node of the machine, which the volume's serial stands for. */
    UCHAR object[16];
    memcpy(object, &drawn, 6);
    object[6] = 0xF1;
    object[7] = 0x11;
    object[8] = (UCHAR)(0x80 | (seed >> 8 & 0x3F));
    object[9] = (UCHAR)seed;
    memcpy(object + 10, (PUCHAR)&seed + 2, 6);
    object[10] |= 1;
    /* the host keeps the id with the file, as ntfs does, so it is there after a restart and after a rename. */
    ULONG64 hs = MIME_HC_STATUS_INVALID;
    PUCHAR shared = !fcb->Rom && fcb->HostHandle ? ExAllocatePool2(POOL_FLAG_NON_PAGED, 16, KI_TAG('N', 't', 'f', 's')) : nullptr;
    if (shared) {
        memcpy(shared, object, 16);
        hs = HalHypercallUnlocked(MIME_HC_FS_OBJECT_ID, fcb->HostHandle, HalPhysicalOf(shared), create, 0, 0, 0, nullptr);
        if (hs == MIME_HC_STATUS_OK)
            memcpy(object, shared, 16);
        ExFreePool(shared);
    }
    if (hs == MIME_HC_STATUS_NOT_FOUND)
        return complete(irp, STATUS_OBJECTID_NOT_FOUND, 0);
    if (hs != MIME_HC_STATUS_OK) {
        /* a file of the machine's image, or a host file system without attributes: remembered until the machine stops. */
        ULONG volume = fcb->Rom ? ~0u : fcb->Volume;
        BOOLEAN known = FALSE;
        ExAcquireFastMutex(&g_share_lock);
        for (ULONG i = 0; i < g_object_id_count && !known; i++)
            known = g_object_ids[i].Volume == volume && g_object_ids[i].FileId == id;
        if (!known && create) {
            if (g_object_id_count < OBJECT_IDS) {
                g_object_ids[g_object_id_count].Volume = volume;
                g_object_ids[g_object_id_count++].FileId = id;
            }
            known = TRUE;
        }
        ExReleaseFastMutex(&g_share_lock);
        if (!known)
            return complete(irp, STATUS_OBJECTID_NOT_FOUND, 0);
    }
    memset(out, 0, 64);
    memcpy(out, object, 16);
    /* the birth volume, a random guid ntfs draws when the volume gets its own id, and the birth id, the object's. */
    ULONG64 low = object_id_mix(seed + 1), high = object_id_mix(seed + 2);
    memcpy(out + 16, &low, 8);
    memcpy(out + 24, &high, 8);
    out[23] = (UCHAR)((out[23] & 0x0F) | 0x40);
    out[24] = (UCHAR)((out[24] & 0x3F) | 0x80);
    memcpy(out + 32, out, 16);
    /* the domain id stays zero, as windows 11 answers. */
    return complete(irp, STATUS_SUCCESS, 64);
}

#define FSCTL_SET_SPARSE_ 0x000900C4

typedef struct FILE_ALLOCATED_RANGE_BUFFER {
    LARGE_INTEGER FileOffset;
    LARGE_INTEGER Length;
} FILE_ALLOCATED_RANGE_BUFFER;
#define FSCTL_SET_ZERO_DATA_ 0x000980C8
#define FSCTL_QUERY_ALLOCATED_RANGES_ 0x000940CF

static ULONG64 sparse_call(MIMEFS_FCB *fcb, ULONG64 op, ULONG64 start, ULONG64 end, PVOID out, ULONG64 capacity,
                           ULONG64 *count)
{
    return HalHypercallUnlocked(MIME_HC_FS_SPARSE, fcb->HostHandle, op, start, end, out ? HalPhysicalOf(out) : 0,
                                capacity, count);
}

/* the attributes of the file as the host keeps them now. */
static NTSTATUS current_attributes(MIMEFS_FCB *fcb, ULONG *attributes)
{
    MimeFsInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), KI_TAG('N', 't', 'f', 'c'));
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = query(fcb, info);
    *attributes = info->attributes;
    ExFreePool(info);
    return status;
}

/* the attributes a file has, with some more: none goes away. */
static void add_attributes(PFILE_OBJECT file, MIMEFS_FCB *fcb, ULONG attributes)
{
    static const ULONG kept = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                              FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_SPARSE_FILE |
                              0x1000 /* offline */ | 0x2000 /* not content indexed */;
    ULONG now = 0;
    if (fcb->Rom || fcb->StatOnly || !fcb->HostHandle || !NT_SUCCESS(current_attributes(fcb, &now)))
        return;
    ULONG wanted = (now & kept) | attributes;
    if (wanted == (now & kept) && !(now & FILE_ATTRIBUTE_NORMAL))
        return;
    MimeFsBasic *change = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change), KI_TAG('N', 't', 'f', 's'));
    if (!change)
        return;
    memset(change, 0, sizeof(*change));
    change->attributes = wanted;
    change->mask = MIME_FS_BASIC_READONLY;
    if (NT_SUCCESS(host_status(HalHypercallUnlocked(MIME_HC_FS_SET_BASIC, fcb->HostHandle, HalPhysicalOf(change), 0, 0,
                                                    0, 0, nullptr),
                               FALSE))) {
        fcb->OpenInfo.attributes = wanted;
        FsAttrChanged(fcb->Volume, file->FileName.Buffer, file->FileName.Length / sizeof(WCHAR), FALSE);
    }
    ExFreePool(change);
}

/*
 * FSCTL_SET_SPARSE, measured on windows 11: a handle that writes data or attributes, a file and not a directory, and a
 * FILE_SET_SPARSE_BUFFER or nothing, which sets. a file that stops or starts being sparse is whole, as a file that is
 * not sparse always is on ntfs.
 */
static NTSTATUS set_sparse(PIRP irp, PFILE_OBJECT file, MIMEFS_FCB *fcb, ULONG in_length)
{
    if (KeGetPreviousMode() == UserMode && !(fcb->Access & (FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES)))
        return STATUS_ACCESS_DENIED;
    if (fcb->Directory)
        return STATUS_INVALID_PARAMETER;
    if (fcb->Rom || fcb->StatOnly || !fcb->HostHandle)
        return STATUS_ACCESS_DENIED;
    BOOLEAN sparse = in_length ? *(const BOOLEAN *)irp->AssociatedIrp.SystemBuffer != FALSE : TRUE;
    ULONG attributes;
    NTSTATUS status = current_attributes(fcb, &attributes);
    if (!NT_SUCCESS(status))
        return status;
    if (!!(attributes & FILE_ATTRIBUTE_SPARSE_FILE) == sparse)
        return STATUS_SUCCESS;
    FsWbSync(&fcb->Wb);
    status = host_status(sparse_call(fcb, MIME_FS_SPARSE_FILL, 0, 0, nullptr, 0, nullptr), FALSE);
    if (!NT_SUCCESS(status))
        return status;
    MimeFsBasic *change = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change), KI_TAG('N', 't', 'f', 's'));
    if (!change)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(change, 0, sizeof(*change));
    change->attributes = sparse ? attributes | FILE_ATTRIBUTE_SPARSE_FILE : attributes & ~FILE_ATTRIBUTE_SPARSE_FILE;
    change->mask = MIME_FS_BASIC_READONLY;
    status = host_status(HalHypercallUnlocked(MIME_HC_FS_SET_BASIC, fcb->HostHandle, HalPhysicalOf(change), 0, 0, 0, 0,
                                              nullptr), FALSE);
    ExFreePool(change);
    if (NT_SUCCESS(status))
        FsNotifyReport(fcb->Volume, &file->FileName, FILE_ACTION_MODIFIED, FILE_NOTIFY_CHANGE_ATTRIBUTES);
    return status;
}

/* FSCTL_SET_ZERO_DATA: zeroes up to the end of the file and no further; a sparse file gives back its whole pieces. */
static NTSTATUS set_zero_data(PIRP irp, PFILE_OBJECT file, MIMEFS_FCB *fcb, ULONG in_length)
{
    if (in_length < sizeof(LARGE_INTEGER) * 2)
        return STATUS_INVALID_PARAMETER;
    const LARGE_INTEGER *z = irp->AssociatedIrp.SystemBuffer;
    if (z[0].QuadPart < 0 || z[1].QuadPart < z[0].QuadPart)
        return STATUS_INVALID_PARAMETER;
    if (fcb->Directory)
        return STATUS_INVALID_PARAMETER;
    if (fcb->Rom || fcb->StatOnly || !fcb->HostHandle)
        return STATUS_ACCESS_DENIED;
    ULONG attributes;
    NTSTATUS status = current_attributes(fcb, &attributes);
    if (!NT_SUCCESS(status))
        return status;
    FsWbSyncOthers(&fcb->Wb);
    FsWbSync(&fcb->Wb);
    ULONG64 op = attributes & FILE_ATTRIBUTE_SPARSE_FILE ? MIME_FS_SPARSE_PUNCH : MIME_FS_SPARSE_ZERO;
    status = host_status(sparse_call(fcb, op, (ULONG64)z[0].QuadPart, (ULONG64)z[1].QuadPart, nullptr, 0, nullptr),
                         FALSE);
    if (NT_SUCCESS(status))
        FsNotifyReport(fcb->Volume, &file->FileName, FILE_ACTION_MODIFIED, FILE_NOTIFY_CHANGE_LAST_WRITE);
    return status;
}

/*
 * the ranges of a sparse file that hold data, in the pieces of 64 KiB ntfs allocates and cut at the end of the file; a
 * file that is not sparse is one range. the answer is within the asked range, and an output too small for all of them
 * is a partial one.
 */
static NTSTATUS sparse_ranges(MIMEFS_FCB *fcb, ULONG64 start, ULONG64 end, ULONG64 size, BOOLEAN sparse,
                              FILE_ALLOCATED_RANGE_BUFFER *out, ULONG room, ULONG *written)
{
    *written = 0;
    if (end > size)
        end = size;
    if (start >= end)
        return STATUS_SUCCESS;
    if (!sparse) {
        out[0].FileOffset.QuadPart = (LONGLONG)start;
        out[0].Length.QuadPart = (LONGLONG)(end - start);
        *written = 1;
        return STATUS_SUCCESS;
    }
    enum { BATCH = 64 };
    MimeFsRange *host = ExAllocatePool2(POOL_FLAG_NON_PAGED, BATCH * sizeof(MimeFsRange), KI_TAG('N', 't', 'f', 'c'));
    if (!host)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG64 unit = MIME_FS_SPARSE_UNIT, at = start & ~(unit - 1);
    ULONG n = 0;
    NTSTATUS status = STATUS_SUCCESS;
    LONGLONG open_start = -1, open_end = -1;
    while (at < end && NT_SUCCESS(status)) {
        ULONG64 count = 0;
        status = host_status(sparse_call(fcb, MIME_FS_SPARSE_RANGES, at, size, host, BATCH, &count), FALSE);
        if (!NT_SUCCESS(status) || !count)
            break;
        ULONG64 got = count < BATCH ? count : BATCH;
        for (ULONG64 i = 0; i < got; i++) {
            ULONG64 a = host[i].offset & ~(unit - 1), b = (host[i].offset + host[i].length + unit - 1) & ~(unit - 1);
            if (b > size)
                b = size;
            if (open_end >= 0 && (LONGLONG)a <= open_end) {
                if ((LONGLONG)b > open_end)
                    open_end = (LONGLONG)b;
                continue;
            }
            if (open_end >= 0) {
                ULONG64 s = (ULONG64)open_start < start ? start : (ULONG64)open_start;
                ULONG64 e = (ULONG64)open_end > end ? end : (ULONG64)open_end;
                if (s < e) {
                    if (n == room) {
                        status = STATUS_BUFFER_OVERFLOW;
                        break;
                    }
                    out[n].FileOffset.QuadPart = (LONGLONG)s;
                    out[n++].Length.QuadPart = (LONGLONG)(e - s);
                }
            }
            open_start = (LONGLONG)a;
            open_end = (LONGLONG)b;
        }
        at = host[got - 1].offset + host[got - 1].length;
        if (count <= BATCH)
            break;
    }
    if (NT_SUCCESS(status) && open_end >= 0) {
        ULONG64 s = (ULONG64)open_start < start ? start : (ULONG64)open_start;
        ULONG64 e = (ULONG64)open_end > end ? end : (ULONG64)open_end;
        if (s < e) {
            if (n == room)
                status = STATUS_BUFFER_OVERFLOW;
            else {
                out[n].FileOffset.QuadPart = (LONGLONG)s;
                out[n++].Length.QuadPart = (LONGLONG)(e - s);
            }
        }
    }
    ExFreePool(host);
    *written = n;
    return status;
}

static NTSTATUS query_allocated_ranges(PIRP irp, MIMEFS_FCB *fcb, ULONG in_length, ULONG length)
{
    if (in_length < sizeof(FILE_ALLOCATED_RANGE_BUFFER))
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    FILE_ALLOCATED_RANGE_BUFFER *buffer = irp->AssociatedIrp.SystemBuffer;
    LONGLONG offset = buffer->FileOffset.QuadPart, span = buffer->Length.QuadPart;
    if (offset < 0 || span < 0 || offset + span < offset)
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    if (length < sizeof(FILE_ALLOCATED_RANGE_BUFFER))
        return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
    if (fcb->Directory)
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    MimeFsInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), KI_TAG('N', 't', 'f', 'c'));
    if (!info)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    NTSTATUS status = query(fcb, info);
    ULONG64 size = info->size;
    BOOLEAN sparse = (info->attributes & FILE_ATTRIBUTE_SPARSE_FILE) != 0;
    ExFreePool(info);
    if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
    if (sparse && !fcb->Rom && fcb->HostHandle) {
        FsWbSyncOthers(&fcb->Wb);
        FsWbSync(&fcb->Wb);
    }
    ULONG room = length / sizeof(FILE_ALLOCATED_RANGE_BUFFER), n = 0;
    FILE_ALLOCATED_RANGE_BUFFER *out = ExAllocatePool2(POOL_FLAG_NON_PAGED, room * sizeof(*out), KI_TAG('N', 't', 'f', 'c'));
    if (!out)
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    status = sparse_ranges(fcb, (ULONG64)offset, (ULONG64)(offset + span), size, sparse && !fcb->Rom, out, room, &n);
    memcpy(irp->AssociatedIrp.SystemBuffer, out, n * sizeof(*out));
    ExFreePool(out);
    return complete(irp, status, n * sizeof(FILE_ALLOCATED_RANGE_BUFFER));
}

/* the bytes a file holds on the disk: what its data ranges allocate when it is sparse, else its size. */
static ULONG64 compressed_size(MIMEFS_FCB *fcb, const MimeFsInfo *info)
{
    if (!(info->attributes & FILE_ATTRIBUTE_SPARSE_FILE) || fcb->Rom || !fcb->HostHandle)
        return info->size;
    FILE_ALLOCATED_RANGE_BUFFER *out = ExAllocatePool2(POOL_FLAG_NON_PAGED, 64 * sizeof(*out), KI_TAG('N', 't', 'f', 'c'));
    if (!out)
        return info->size;
    ULONG64 total = 0, at = 0;
    for (;;) {
        ULONG n = 0;
        NTSTATUS status = sparse_ranges(fcb, at, info->size, info->size, TRUE, out, 64, &n);
        for (ULONG i = 0; i < n; i++)
            total += (ULONG64)out[i].Length.QuadPart;
        if (status != STATUS_BUFFER_OVERFLOW || !n)
            break;
        at = (ULONG64)(out[n - 1].FileOffset.QuadPart + out[n - 1].Length.QuadPart);
    }
    ExFreePool(out);
    return total;
}

#define FSCTL_GET_NTFS_VOLUME_DATA 0x00090064u
#define FSCTL_GET_NTFS_FILE_RECORD 0x00090068u

static NTSTATUS ntfs_volume_data(PIRP irp, MIMEFS_VOLUME *vol, ULONG length)
{
  if (vol->Esp || vol->Raw) {
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  }
  if (length < 96u) {
    return complete(irp, STATUS_BUFFER_TOO_SMALL, 96u);
  }
  NTFS_GEOMETRY geo;
  NTSTATUS st = ntfs_partition_geometry(vol, &geo);
  if (!NT_SUCCESS(st)) {
    return complete(irp, st, 0);
  }
  ULONG64 free_clusters = geo.TotalClusters / 2ull;
  ULONG64 reserved = 0;
  MimeFsVolumeInfo info;
  if (NT_SUCCESS(volume_size(vol, 0, &info))) {
    ULONG bpc = info.bytes_per_unit ? info.bytes_per_unit : 4096u;
    free_clusters = (info.free_units * bpc) / 4096ull;
    if (free_clusters > geo.TotalClusters) {
      free_clusters = geo.TotalClusters;
    }
    ULONG64 avail = (info.available_units * bpc) / 4096ull;
    if (free_clusters > avail) {
      reserved = free_clusters - avail;
    }
  }
  ULONG64 zone_end = geo.MftLcn + 51200ull;
  if (zone_end > geo.TotalClusters) {
    zone_end = geo.TotalClusters;
  }

  UCHAR *out = irp->AssociatedIrp.SystemBuffer;
  if (!out) {
    return complete(irp, STATUS_INVALID_USER_BUFFER, 0);
  }
  memset(out, 0, 96u);
  *(PULONG64)(out + 0) = vol->VolumeSerial64;
  *(PULONG64)(out + 8) = geo.TotalSectors;
  *(PULONG64)(out + 16) = geo.TotalClusters;
  *(PULONG64)(out + 24) = free_clusters;
  *(PULONG64)(out + 32) = reserved;
  *(PULONG)(out + 40) = 512u;
  *(PULONG)(out + 44) = 4096u;
  *(PULONG)(out + 48) = 1024u;
  *(PULONG)(out + 52) = 0u;
  *(PULONG64)(out + 56) = geo.MftValidLen;
  *(PULONG64)(out + 64) = geo.MftLcn;
  *(PULONG64)(out + 72) = geo.Mft2Lcn;
  *(PULONG64)(out + 80) = geo.MftLcn;
  *(PULONG64)(out + 88) = zone_end;
  return complete(irp, STATUS_SUCCESS, 96u);
}

static NTSTATUS ntfs_file_record(
  PIRP irp, MIMEFS_VOLUME *vol, ULONG in_length, ULONG out_length)
{
  if (vol->Esp || vol->Raw) {
    return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  }
  if (in_length < sizeof(ULONG64) || out_length < 16u) {
    return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
  }
  UCHAR *buf = irp->AssociatedIrp.SystemBuffer;
  if (!buf) {
    return complete(irp, STATUS_INVALID_USER_BUFFER, 0);
  }

  NTFS_GEOMETRY geo;
  NTSTATUS st = ntfs_partition_geometry(vol, &geo);
  if (!NT_SUCCESS(st)) {
    return complete(irp, st, 0);
  }

  /* ntfs reads the low half of the number alone, the sequence is ignored. */
  ULONG index = 0;
  memcpy(&index, buf, sizeof(index));
  if (index >= geo.MftValidLen / 1024ull) {
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  }
  /* a free record is answered with the closest one in use below it. */
  if (index >= NTFS_MFT_RECORDS) {
    index = NTFS_MFT_RECORDS - 1u;
  }

  UCHAR rec[1024];
  fill_ntfs_mft_record(
    rec, index, vol, geo.TotalClusters, geo.MftLcn, geo.MftValidLen);
  ULONG copy = out_length - 12u;
  if (copy > sizeof(rec)) {
    copy = sizeof(rec);
  }
  put64(buf + 0, index);
  put32(buf + 8, sizeof(rec));
  memcpy(buf + 12, rec, copy);
  return complete(
    irp, copy < sizeof(rec) ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS,
    12u + copy);
}

static NTSTATUS NTAPI mimefs_fs_control(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    ULONG length = stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    if (code == FSCTL_SET_REPARSE_POINT || code == FSCTL_GET_REPARSE_POINT || code == FSCTL_DELETE_REPARSE_POINT) {
        PFILE_OBJECT file = stack->FileObject;
        MIMEFS_FCB *fcb = file->FsContext;
        if (!fcb)
            return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        if (fcb->Rom || fcb->EspNode || fcb->StatOnly)
            return complete(irp, code == FSCTL_GET_REPARSE_POINT ? STATUS_NOT_A_REPARSE_POINT : STATUS_ACCESS_DENIED, 0);
        ULONG in_length = stack->Parameters.DeviceIoControl.InputBufferLength, written = 0;
        NTSTATUS status;
        if (code == FSCTL_SET_REPARSE_POINT)
            status = reparse_set(irp, file, fcb, irp->AssociatedIrp.SystemBuffer, in_length);
        else if (code == FSCTL_DELETE_REPARSE_POINT)
            status = reparse_delete(file, fcb, irp->AssociatedIrp.SystemBuffer, in_length);
        else
            status = reparse_get(irp, fcb, length, &written);
        return complete(irp, status, written);
    }
    if (code == FSCTL_SET_SPARSE_ || code == FSCTL_SET_ZERO_DATA_ || code == FSCTL_QUERY_ALLOCATED_RANGES_) {
        PFILE_OBJECT file = stack->FileObject;
        MIMEFS_FCB *fcb = file->FsContext;
        if (!fcb)
            return complete(irp, STATUS_INVALID_PARAMETER, 0);
        ULONG in_length = stack->Parameters.DeviceIoControl.InputBufferLength;
        if (code == FSCTL_QUERY_ALLOCATED_RANGES_)
            return query_allocated_ranges(irp, fcb, in_length, length);
        NTSTATUS status = code == FSCTL_SET_SPARSE_ ? set_sparse(irp, file, fcb, in_length)
                                                    : set_zero_data(irp, file, fcb, in_length);
        return complete(irp, status, 0);
    }
    switch (code) {
    case FSCTL_FILESYSTEM_GET_STATISTICS:
        return fs_statistics(irp, vol, length, FALSE);
    case FSCTL_FILESYSTEM_GET_STATISTICS_EX:
        return fs_statistics(irp, vol, length, TRUE);
    case FSCTL_GET_NTFS_VOLUME_DATA:
        return ntfs_volume_data(irp, vol, length);
    case FSCTL_GET_NTFS_FILE_RECORD:
        return ntfs_file_record(
          irp, vol, stack->Parameters.DeviceIoControl.InputBufferLength,
          length);
    case FSCTL_QUERY_USN_JOURNAL:
        return query_usn_journal(irp, vol, length);
    case FSCTL_READ_USN_JOURNAL:
    case FSCTL_READ_UNPRIVILEGED_USN_JOURNAL:
        return read_usn_journal(irp, stack, vol,
                                stack->Parameters.DeviceIoControl.InputBufferLength,
                                length);
    case FSCTL_ENUM_USN_DATA:
        return enum_usn_data(irp, stack, vol,
                             stack->Parameters.DeviceIoControl.InputBufferLength,
                             length);
    case FSCTL_GET_OBJECT_ID:
        return object_id(irp, vol, stack->FileObject, length, FALSE);
    case FSCTL_CREATE_OR_GET_OBJECT_ID:
        return object_id(irp, vol, stack->FileObject, length, TRUE);
    default:
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

static NTSTATUS NTAPI mimefs_flush(PDEVICE_OBJECT device, PIRP irp)
{
    PFILE_OBJECT file = IoGetCurrentIrpStackLocation(irp)->FileObject;
    MIMEFS_FCB *fcb = file->FsContext;
    if (!fcb) {
        /* the volume itself: what every handle on it still buffers, then the host file system under it. */
        MIMEFS_VOLUME *vol = device->DeviceExtension;
        FsWbFlushVolume(vol->HostVolume);
        return complete(irp, host_status(HalHypercallUnlocked(MIME_HC_FS_SYNC, vol->HostVolume, 0, 0, 0, 0, 0, nullptr),
                                         FALSE), 0);
    }
    if (fcb->Rom || fcb->EspNode)
        return complete(irp, STATUS_SUCCESS, 0);
    NTSTATUS kept = FsWbSync(&fcb->Wb);
    if (!NT_SUCCESS(kept))
        return complete(irp, kept, 0);
    /* the host writes the file out, which takes milliseconds, so the kernel lock is not held meanwhile. */
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_FLUSH, fcb->HostHandle, 0, 0, 0, 0, 0, nullptr);
    return complete(irp, host_status(hs, FALSE), 0);
}

static NTSTATUS mount_volume_pair(PDRIVER_OBJECT fs_driver, PCWSTR name,
                                  ULONG dev_type, ULONG characteristics,
                                  ULONG host_volume, ULONG serial,
                                  const WCHAR *label, BOOLEAN esp,
                                  PDEVICE_OBJECT *out_vol_dev,
                                  MIMEFS_VOLUME **out_vol)
{
  UNICODE_STRING n;
  RtlInitUnicodeString(&n, name);
  PDEVICE_OBJECT vol_dev = nullptr;
  PDRIVER_OBJECT owner = g_volmgr_driver ? g_volmgr_driver : fs_driver;
  NTSTATUS status = IoCreateDevice(owner, 0, &n, dev_type, characteristics,
                                   FALSE, &vol_dev);
  if (!NT_SUCCESS(status))
    return status;
  PDEVICE_OBJECT fs_vdo = nullptr;
  status = IoCreateDevice(fs_driver, sizeof(MIMEFS_VOLUME), nullptr,
                          FILE_DEVICE_DISK_FILE_SYSTEM, characteristics,
                          FALSE, &fs_vdo);
  if (!NT_SUCCESS(status)) {
    IoDeleteDevice(vol_dev);
    return status;
  }
  PVPB vpb = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(VPB),
                             KI_TAG('V', 'p', 'b', ' '));
  if (!vpb) {
    IoDeleteDevice(fs_vdo);
    IoDeleteDevice(vol_dev);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(vpb, 0, sizeof(*vpb));
  vpb->Type = 10;
  vpb->Size = sizeof(VPB);
  vpb->Flags = 1u;
  vpb->DeviceObject = fs_vdo;
  vpb->RealDevice = vol_dev;
  vpb->SerialNumber = serial;
  if (label && label[0]) {
    ULONG chars = (ULONG)wcslen(label);
    if (chars > 32)
      chars = 32;
    memcpy(vpb->VolumeLabel, label, chars * sizeof(WCHAR));
    vpb->VolumeLabelLength = (USHORT)(chars * sizeof(WCHAR));
  }
  vol_dev->Vpb = vpb;
  fs_vdo->Vpb = vpb;
  MIMEFS_VOLUME *vol = fs_vdo->DeviceExtension;
  vol->HostVolume = host_volume;
  vol->Serial = serial;
  vol->VolumeSerial64 = make_volume_serial64(serial);
  vol->Esp = esp;
  if (label && label[0]) {
    ULONG chars = (ULONG)wcslen(label);
    if (chars >= RTL_NUMBER_OF(vol->Label))
      chars = RTL_NUMBER_OF(vol->Label) - 1;
    memcpy(vol->Label, label, chars * sizeof(WCHAR));
  }
  fs_vdo->Flags &= ~DO_DEVICE_INITIALIZING;
  vol_dev->Flags &= ~DO_DEVICE_INITIALIZING;
  if (out_vol_dev)
    *out_vol_dev = vol_dev;
  if (out_vol)
    *out_vol = vol;
  return STATUS_SUCCESS;
}

static NTSTATUS create_volume(PDRIVER_OBJECT driver, PCWSTR name,
                              ULONG host_volume, PCSTR label, ULONG serial)
{
  WCHAR wide[33] = {};
  for (ULONG i = 0; label[i] && i + 1 < RTL_NUMBER_OF(wide); i++)
    wide[i] = (UCHAR)label[i];
  return mount_volume_pair(driver, name, FILE_DEVICE_DISK, 0, host_volume,
                           serial, wide, FALSE, nullptr, nullptr);
}

ULONG MimeFsVolumeDeviceName(ULONG host_volume, PWCHAR out, ULONG capacity)
{
  if (host_volume == MIME_FS_VOLUME_HOST)
    return 0;
  ULONG number = host_volume == MIME_FS_VOLUME_SYSTEM
                     ? 1
                     : host_volume - MIME_FS_VOLUME_DRIVE;
  WCHAR name[40];
  int n = _snwprintf(name, RTL_NUMBER_OF(name), L"\\Device\\HarddiskVolume%u",
                     number);
  if (n <= 0 || (ULONG)n >= capacity)
    return 0;
  memcpy(out, name, (ULONG)n * sizeof(WCHAR));
  out[n] = 0;
  return (ULONG)n;
}

/*
 * the volume of a host drive, made when its letter first comes. it is never deleted, since handles may still be open
 * on it: an unplugged drive is gone and answers no open until the host has it again.
 */
static PDEVICE_OBJECT g_raw_disks[MIME_FS_MAX_DRIVES];
static BOOLEAN g_raw_linked[MIME_FS_MAX_DRIVES];

static ULONG scsi_port_for_volume(const MIMEFS_VOLUME *vol)
{
  if (vol->Esp || vol->HostVolume < MIME_FS_VOLUME_DRIVE)
    return 0;
  ULONG port = 1;
  for (ULONG i = 0; i < MIME_FS_MAX_DRIVES; i++) {
    if (!g_raw_disks[i])
      continue;
    const MIMEFS_VOLUME *rv = g_raw_disks[i]->DeviceExtension;
    if (__atomic_load_n(&rv->Gone, __ATOMIC_ACQUIRE) ||
        (rv->DriveFlags & MIME_FS_DRIVE_CDROM))
      continue;
    if (rv->HostVolume == vol->HostVolume)
      return port;
    port++;
  }
  return 1;
}

static NTSTATUS create_raw_disk(PDRIVER_OBJECT driver, ULONG disk_num,
                                ULONG host_volume, ULONG serial,
                                ULONG drive_flags, const MimeBootDrive *d,
                                BOOLEAN has_drive, BOOLEAN link_global,
                                PDEVICE_OBJECT *out_dev)
{
  WCHAR dir_name[40] = {};
  _snwprintf(dir_name, RTL_NUMBER_OF(dir_name) - 1,
             L"\\Device\\Harddisk%u", disk_num);
  ObCreateDirectory(dir_name, nullptr);
  WCHAR name[48] = {};
  _snwprintf(name, RTL_NUMBER_OF(name) - 1,
             L"\\Device\\Harddisk%u\\DR%u", disk_num, disk_num);
  UNICODE_STRING n;
  RtlInitUnicodeString(&n, name);
  PDEVICE_OBJECT device;
  ULONG chars =
    (drive_flags & (MIME_FS_DRIVE_REMOVABLE | MIME_FS_DRIVE_CDROM))
      ? FILE_REMOVABLE_MEDIA
      : 0;
  PDRIVER_OBJECT owner = g_disk_driver ? g_disk_driver : driver;
  NTSTATUS status = IoCreateDevice(owner, sizeof(MIMEFS_VOLUME), &n,
                                   FILE_DEVICE_DISK, chars, FALSE, &device);
  if (!NT_SUCCESS(status))
    return status;
  MIMEFS_VOLUME *vol = device->DeviceExtension;
  vol->HostVolume = host_volume;
  vol->Serial = serial;
  vol->VolumeSerial64 = make_volume_serial64(serial);
  vol->DriveFlags = drive_flags;
  vol->Raw = TRUE;
  if (d)
    vol->Drive = *d;
  vol->HasDrive = has_drive;
  device->Flags &= ~DO_DEVICE_INITIALIZING;
  if (out_dev)
    *out_dev = device;
  WCHAR part0[56] = {};
  _snwprintf(part0, RTL_NUMBER_OF(part0) - 1,
             L"\\Device\\Harddisk%u\\Partition0", disk_num);
  ObCreateSymbolicLink(part0, name);
  if (disk_num > 0) {
    WCHAR part1[56] = {}, vol_target[48] = {};
    _snwprintf(part1, RTL_NUMBER_OF(part1) - 1,
               L"\\Device\\Harddisk%u\\Partition1", disk_num);
    _snwprintf(vol_target, RTL_NUMBER_OF(vol_target) - 1,
               L"\\Device\\HarddiskVolume%u", disk_num);
    ObCreateSymbolicLink(part1, vol_target);
  }
  if (link_global) {
    WCHAR link[40] = {};
    _snwprintf(link, RTL_NUMBER_OF(link) - 1, L"\\GLOBAL??\\PhysicalDrive%u",
               disk_num);
    ObCreateSymbolicLink(link, name);
  }
  return STATUS_SUCCESS;
}

static void sync_drive_raw_disk(const MimeFsDrive *drive, BOOLEAN gone)
{
  if (drive->volume < MIME_FS_VOLUME_DRIVE)
    return;
  ULONG disk_num = drive->volume - MIME_FS_VOLUME_DRIVE;
  ULONG first = (ULONG)(MIME_FS_DRIVE_FIRST - 'A');
  if (disk_num < first || disk_num - first >= MIME_FS_MAX_DRIVES)
    return;
  ULONG idx = disk_num - first;
  WCHAR link[40] = {};
  _snwprintf(link, RTL_NUMBER_OF(link) - 1, L"\\GLOBAL??\\PhysicalDrive%u",
             disk_num);
  UNICODE_STRING lu;
  RtlInitUnicodeString(&lu, link);
  if (gone || (drive->flags & MIME_FS_DRIVE_CDROM)) {
    if (g_raw_disks[idx]) {
      MIMEFS_VOLUME *rvol = g_raw_disks[idx]->DeviceExtension;
      __atomic_store_n(&rvol->Gone, TRUE, __ATOMIC_RELEASE);
    }
    if (g_raw_linked[idx]) {
      IoDeleteSymbolicLink(&lu);
      g_raw_linked[idx] = FALSE;
    }
    return;
  }
  if (!g_raw_disks[idx]) {
    if (!NT_SUCCESS(create_raw_disk(g_driver, disk_num, drive->volume,
                                    drive->serial, drive->flags, &drive->drive,
                                    drive->has_drive ? TRUE : FALSE, FALSE,
                                    &g_raw_disks[idx])))
      return;
  }
  MIMEFS_VOLUME *rvol = g_raw_disks[idx]->DeviceExtension;
  rvol->Serial = drive->serial;
  rvol->VolumeSerial64 = make_volume_serial64(drive->serial);
  rvol->DriveFlags = drive->flags;
  rvol->Drive = drive->drive;
  rvol->HasDrive = drive->has_drive ? TRUE : FALSE;
  __atomic_store_n(&rvol->Gone, FALSE, __ATOMIC_RELEASE);
  if (!g_raw_linked[idx]) {
    WCHAR target[48] = {};
    _snwprintf(target, RTL_NUMBER_OF(target) - 1,
               L"\\Device\\Harddisk%u\\DR%u", disk_num, disk_num);
    UNICODE_STRING tu;
    RtlInitUnicodeString(&tu, target);
    if (NT_SUCCESS(IoCreateSymbolicLink(&lu, &tu)))
      g_raw_linked[idx] = TRUE;
  }
}

NTSTATUS MimeFsDriveVolume(const MimeFsDrive *drive, BOOLEAN gone,
                           PDEVICE_OBJECT *out)
{
  WCHAR name[40];
  if (!MimeFsVolumeDeviceName(drive->volume, name, RTL_NUMBER_OF(name)))
    return STATUS_INVALID_PARAMETER;
  PDEVICE_OBJECT device = *out;
  MIMEFS_VOLUME *vol = nullptr;
  if (!device) {
    BOOLEAN cd = (drive->flags & MIME_FS_DRIVE_CDROM) != 0;
    ULONG characteristics =
      (drive->flags & (MIME_FS_DRIVE_REMOVABLE | MIME_FS_DRIVE_CDROM)
         ? FILE_REMOVABLE_MEDIA
         : 0) |
      (cd ? FILE_READ_ONLY_DEVICE : 0);
    NTSTATUS status = mount_volume_pair(
      g_driver, name, cd ? FILE_DEVICE_CD_ROM : FILE_DEVICE_DISK,
      characteristics, drive->volume, drive->serial, nullptr, FALSE,
      &device, &vol);
    if (!NT_SUCCESS(status))
      return status;
    *out = device;
  }
  else {
    PDEVICE_OBJECT vdo =
      (device->Vpb && device->Vpb->DeviceObject) ? device->Vpb->DeviceObject
                                                 : device;
    vol = vdo->DeviceExtension;
  }
  vol->HostVolume = drive->volume;
  vol->Serial = drive->serial;
  vol->VolumeSerial64 = make_volume_serial64(drive->serial);
  vol->DriveFlags = drive->flags;
  vol->Drive = drive->drive;
  vol->HasDrive = drive->has_drive ? TRUE : FALSE;
  char label[sizeof(drive->label) + 1] = {};
  memcpy(label, drive->label, sizeof(drive->label));
  ULONG written = 0;
  WCHAR wide[RTL_NUMBER_OF(vol->Label)] = {};
  if (NT_SUCCESS(RtlUTF8ToUnicodeN(wide, sizeof(wide) - sizeof(WCHAR),
                                   &written, label, (ULONG)strlen(label))))
    memcpy(vol->Label, wide, sizeof(wide));
  if (device->Vpb) {
    device->Vpb->SerialNumber = drive->serial;
    ULONG lchars = (ULONG)wcslen(vol->Label);
    if (lchars > 32)
      lchars = 32;
    memcpy(device->Vpb->VolumeLabel, vol->Label, lchars * sizeof(WCHAR));
    device->Vpb->VolumeLabelLength = (USHORT)(lchars * sizeof(WCHAR));
  }
  __atomic_store_n(&vol->Gone, gone, __ATOMIC_RELEASE);
  sync_drive_raw_disk(drive, gone);
  return STATUS_SUCCESS;
}

static NTSTATUS create_esp_volume(PDRIVER_OBJECT driver, ULONG serial)
{
  static const WCHAR label[] = L"SYSTEM";
  return mount_volume_pair(driver, L"\\Device\\HarddiskVolume2",
                           FILE_DEVICE_DISK, 0, MIME_FS_VOLUME_SYSTEM,
                           serial ^ 0x45535032u, label, TRUE, nullptr,
                           nullptr);
}

static NTSTATUS create_raid_port(PDRIVER_OBJECT driver, ULONG serial)
{
  UNICODE_STRING n;
  RtlInitUnicodeString(&n, L"\\Device\\RaidPort0");
  PDEVICE_OBJECT device = nullptr;
  PDRIVER_OBJECT owner = g_raid_driver ? g_raid_driver : driver;
  NTSTATUS status = IoCreateDevice(
    owner, sizeof(MIMEFS_VOLUME), &n, 0x00000004u, 0, FALSE, &device);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  MIMEFS_VOLUME *vol = device->DeviceExtension;
  vol->HostVolume = MIME_FS_VOLUME_SYSTEM;
  vol->Serial = serial;
  vol->VolumeSerial64 = make_volume_serial64(serial);
  vol->Raw = TRUE;
  vol->Drive = HalBootInfo->drive;
  vol->HasDrive = TRUE;
  device->Flags &= ~DO_DEVICE_INITIALIZING;
  ObCreateSymbolicLink(L"\\GLOBAL??\\Scsi0:", L"\\Device\\RaidPort0");
  return STATUS_SUCCESS;
}

static NTSTATUS create_disk(PDRIVER_OBJECT driver, ULONG serial)
{
  NTSTATUS status = create_raw_disk(
    driver, 0, MIME_FS_VOLUME_SYSTEM, serial, 0, &HalBootInfo->drive, TRUE,
    FALSE, nullptr);
  if (NT_SUCCESS(status)) {
    create_raid_port(driver, serial);
  }
  return status;
}

/* the file system control device, \Ntfs, registered with IoRegisterFileSystem so FS filters see it. */
static NTSTATUS create_control(PDRIVER_OBJECT driver)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, L"\\Ntfs");
    PDEVICE_OBJECT device;
    NTSTATUS status = IoCreateDevice(driver, sizeof(MIMEFS_VOLUME), &n, FILE_DEVICE_DISK_FILE_SYSTEM, 0, FALSE,
                                     &device);
    if (!NT_SUCCESS(status))
        return status;
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    vol->Control = TRUE;
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    IoRegisterFileSystem(device);
    return STATUS_SUCCESS;
}

static PDRIVER_DISPATCH g_with_host[IRP_MJ_MAXIMUM_FUNCTION + 1];

/* the requests that need the host's handle of the file give a deferred open one first. */
static NTSTATUS NTAPI mimefs_with_host(PDEVICE_OBJECT device, PIRP irp)
{
    MIMEFS_VOLUME *vol = device->DeviceExtension;
    if (vol->Control)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    MIMEFS_FCB *fcb = stack->FileObject ? stack->FileObject->FsContext : nullptr;
    if (fcb && !fcb->Rom && !fcb->EspNode && fcb->Deferred) {
        NTSTATUS status = ensure_host(fcb, stack->FileObject);
        if (!NT_SUCCESS(status))
            return complete(irp, status, 0);
    }
    return g_with_host[stack->MajorFunction](device, irp);
}

static PDRIVER_DISPATCH g_flt_next[IRP_MJ_MAXIMUM_FUNCTION + 1];

static NTSTATUS NTAPI mimefs_flt_dispatch(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    UCHAR mj = stack->MajorFunction;
    PVOID flt_ctx = nullptr;
    BOOLEAN flt_done = FALSE;
    NTSTATUS status = FsRtlFltPreIrp(device, irp, &flt_ctx, &flt_done);
    if (flt_done)
        return complete(irp, status, irp->IoStatus.Information);
    status = g_flt_next[mj](device, irp);
    if (flt_ctx)
        FsRtlFltPostIrp(device, irp, flt_ctx);
    return status;
}

static NTSTATUS NTAPI volmgr_dispatch(PDEVICE_OBJECT device, PIRP irp)
{
  if (!device->DeviceExtension && device->Vpb && device->Vpb->DeviceObject &&
      g_driver) {
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    UCHAR mj = stack->MajorFunction;
    if (mj <= IRP_MJ_MAXIMUM_FUNCTION && g_driver->MajorFunction[mj])
      return g_driver->MajorFunction[mj](device->Vpb->DeviceObject, irp);
  }
  return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static NTSTATUS volmgr_driver_init(PDRIVER_OBJECT dst, PUNICODE_STRING reg)
{
  (void)reg;
  for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
    dst->MajorFunction[i] = volmgr_dispatch;
  return STATUS_SUCCESS;
}

static NTSTATUS storage_driver_copy(PDRIVER_OBJECT dst, PUNICODE_STRING reg)
{
  (void)reg;
  if (g_driver) {
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
      dst->MajorFunction[i] = g_driver->MajorFunction[i];
  }
  return STATUS_SUCCESS;
}

NTSTATUS MimeFsDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    g_driver = driver;
    ExInitializeFastMutex(&g_share_lock);
    FsCacheInitialize();
    FsAttrInitialize();
    FsWbInitialize();
    FsNotifyInitialize();
    FsLocksInitialize();
    usn_initialize();
    driver->MajorFunction[IRP_MJ_CREATE] = mimefs_create;
    driver->MajorFunction[IRP_MJ_CLEANUP] = mimefs_cleanup;
    driver->MajorFunction[IRP_MJ_CLOSE] = mimefs_close;
    driver->MajorFunction[IRP_MJ_READ] = mimefs_read_write;
    driver->MajorFunction[IRP_MJ_WRITE] = mimefs_read_write;
    driver->MajorFunction[IRP_MJ_QUERY_INFORMATION] = mimefs_query_info;
    driver->MajorFunction[IRP_MJ_SET_INFORMATION] = mimefs_set_info;
    driver->MajorFunction[IRP_MJ_DIRECTORY_CONTROL] = mimefs_directory;
    driver->MajorFunction[IRP_MJ_QUERY_VOLUME_INFORMATION] = mimefs_query_volume;
    driver->MajorFunction[IRP_MJ_SET_VOLUME_INFORMATION] = mimefs_set_volume;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = mimefs_device_control;
    driver->MajorFunction[IRP_MJ_FILE_SYSTEM_CONTROL] = mimefs_fs_control;
    driver->MajorFunction[IRP_MJ_FLUSH_BUFFERS] = mimefs_flush;
    driver->MajorFunction[IRP_MJ_QUERY_SECURITY] = mimefs_query_security;
    driver->MajorFunction[IRP_MJ_SET_SECURITY] = mimefs_set_security;
    static const UCHAR needing[] = {IRP_MJ_READ, IRP_MJ_WRITE, IRP_MJ_SET_INFORMATION, IRP_MJ_DIRECTORY_CONTROL,
                                    IRP_MJ_SET_VOLUME_INFORMATION, IRP_MJ_DEVICE_CONTROL, IRP_MJ_FILE_SYSTEM_CONTROL,
                                    IRP_MJ_FLUSH_BUFFERS, IRP_MJ_QUERY_SECURITY, IRP_MJ_SET_SECURITY};
    for (ULONG i = 0; i < RTL_NUMBER_OF(needing); i++) {
        g_with_host[needing[i]] = driver->MajorFunction[needing[i]];
        driver->MajorFunction[needing[i]] = mimefs_with_host;
    }
    static const UCHAR filtered[] = {IRP_MJ_CREATE, IRP_MJ_CLEANUP, IRP_MJ_CLOSE, IRP_MJ_READ,
                                     IRP_MJ_WRITE, IRP_MJ_QUERY_INFORMATION, IRP_MJ_SET_INFORMATION};
    for (ULONG i = 0; i < RTL_NUMBER_OF(filtered); i++) {
      g_flt_next[filtered[i]] = driver->MajorFunction[filtered[i]];
      driver->MajorFunction[filtered[i]] = mimefs_flt_dispatch;
    }
    IoCreateDriver(L"\\Driver\\disk", storage_driver_copy, &g_disk_driver);
    IoCreateDriver(L"\\Driver\\volmgr", volmgr_driver_init, &g_volmgr_driver);
    IoCreateDriver(
      HalBootInfo->drive.is_nvme ? L"\\Driver\\stornvme"
                                 : L"\\Driver\\storahci",
      storage_driver_copy, &g_raid_driver);
    ULONG serial = HalBootInfo->volume_serial;
    NTSTATUS status = create_volume(driver, L"\\Device\\HarddiskVolume1",
                                    MIME_FS_VOLUME_SYSTEM, "", serial);
    if (NT_SUCCESS(status))
      status = create_esp_volume(driver, serial);
    if (NT_SUCCESS(status))
      status = create_disk(driver, serial);
    if (NT_SUCCESS(status))
      status = create_control(driver);
    return status;
}
