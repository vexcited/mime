#include "../ntos.h"

typedef struct _EX_RUNDOWN_REF {
  ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;
void NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF ref);
BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF ref);

NTSTATUS NTAPI SeGetCachedSigningLevel(PFILE_OBJECT file, PULONG flags,
                                       PUCHAR level, PUCHAR thumbprint,
                                       PULONG thumbprint_size,
                                       PULONG algorithm);

#define NOTIFY_SLOTS 64
#define STATUS_INVALID_PARAMETER_2_ ((NTSTATUS)0xC00000F0L)
#define IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY 0x0080
#define PS_NOTIFY_TAG KI_TAG('P', 's', 'N', 't')

typedef struct _PS_CREATE_NOTIFY_INFO {
  SIZE_T Size;
  ULONG Flags;
  HANDLE ParentProcessId;
  CLIENT_ID CreatingThreadId;
  PFILE_OBJECT FileObject;
  PCUNICODE_STRING ImageFileName;
  PCUNICODE_STRING CommandLine;
  NTSTATUS CreationStatus;
} PS_CREATE_NOTIFY_INFO, *PPS_CREATE_NOTIFY_INFO;

typedef struct _IMAGE_INFO {
  ULONG Properties;
  PVOID ImageBase;
  ULONG ImageSelector;
  SIZE_T ImageSize;
  ULONG ImageSectionNumber;
} IMAGE_INFO, *PIMAGE_INFO;

typedef struct _IMAGE_INFO_EX {
  SIZE_T Size;
  IMAGE_INFO ImageInfo;
  PFILE_OBJECT FileObject;
} IMAGE_INFO_EX;

typedef void(NTAPI *PCREATE_PROCESS_NOTIFY_ROUTINE_EX)(
    PEPROCESS process, HANDLE id, PPS_CREATE_NOTIFY_INFO info);
typedef void(NTAPI *PLOAD_IMAGE_NOTIFY_ROUTINE)(PUNICODE_STRING name,
                                                HANDLE process,
                                                PIMAGE_INFO info);

#define IMAGE_ADDRESSING_MODE_32BIT 3
#define IMAGE_INFO_SYSTEM_MODE (1u << 8)
#define IMAGE_INFO_EXTENDED_INFO_PRESENT (1u << 10)
#define IMAGE_INFO_SIGNATURE_LEVEL_SHIFT 12
#define IMAGE_INFO_SIGNATURE_TYPE_SHIFT 16
#define PS_IMAGE_NOTIFY_CONFLICTING_ARCHITECTURE 0x1u

typedef struct PS_NOTIFY_BLOCK {
  EX_RUNDOWN_REF Rundown;
  PVOID Routine;
  ULONG Flags;
} PS_NOTIFY_BLOCK;

static PS_NOTIFY_BLOCK *g_process[NOTIFY_SLOTS];
static PS_NOTIFY_BLOCK *g_thread[NOTIFY_SLOTS];
static PS_NOTIFY_BLOCK *g_image[NOTIFY_SLOTS];
static KSPIN_LOCK g_lock;

static BOOLEAN verify_callback_routine(PVOID routine, BOOLEAN force_integrity)
{
  if (!routine)
    return FALSE;
  if (!force_integrity)
    return TRUE;
  PKLDR_DATA_TABLE_ENTRY module = MiLookupModule((ULONG_PTR)routine);
  if (!module)
    return FALSE;
  if (module == MiKernelModule() || module == MiBackingKernelModule())
    return TRUE;
  PIMAGE_DOS_HEADER dos = module->DllBase;
  PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)((PUCHAR)dos + dos->e_lfanew);
  return (nt->OptionalHeader.DllCharacteristics &
          IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY) != 0;
}

static NTSTATUS add_notify(PS_NOTIFY_BLOCK **slots, PVOID routine, ULONG flags,
                           NTSTATUS full_status)
{
  PS_NOTIFY_BLOCK *blk = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*blk),
                                         PS_NOTIFY_TAG);
  if (!blk)
    return STATUS_INSUFFICIENT_RESOURCES;
  ExInitializeRundownProtection(&blk->Rundown);
  blk->Routine = routine;
  blk->Flags = flags;
  NTSTATUS status = full_status;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++) {
    if (!slots[i]) {
      slots[i] = blk;
      status = STATUS_SUCCESS;
      break;
    }
  }
  KeReleaseSpinLock(&g_lock, irql);
  if (!NT_SUCCESS(status))
    ExFreePoolWithTag(blk, PS_NOTIFY_TAG);
  return status;
}

static NTSTATUS remove_notify(PS_NOTIFY_BLOCK **slots, PVOID routine,
                              BOOLEAN match_flags, ULONG flags)
{
  PS_NOTIFY_BLOCK *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++) {
    PS_NOTIFY_BLOCK *blk = slots[i];
    if (blk && blk->Routine == routine &&
        (!match_flags || blk->Flags == flags)) {
      slots[i] = nullptr;
      found = blk;
      break;
    }
  }
  KeReleaseSpinLock(&g_lock, irql);
  if (!found)
    return STATUS_PROCEDURE_NOT_FOUND;
  ExWaitForRundownProtectionRelease(&found->Rundown);
  ExFreePoolWithTag(found, PS_NOTIFY_TAG);
  return STATUS_SUCCESS;
}

static ULONG snapshot_notify(PS_NOTIFY_BLOCK **slots, PS_NOTIFY_BLOCK **out)
{
  ULONG n = 0;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++) {
    PS_NOTIFY_BLOCK *blk = slots[i];
    if (blk && ExAcquireRundownProtection(&blk->Rundown))
      out[n++] = blk;
  }
  KeReleaseSpinLock(&g_lock, irql);
  return n;
}

static NTSTATUS set_process_notify(PVOID routine, ULONG flags, BOOLEAN remove)
{
  if (remove)
    return remove_notify(g_process, routine, TRUE, flags);
  if (!verify_callback_routine(routine, (flags & 2) != 0))
    return STATUS_ACCESS_DENIED;
  return add_notify(g_process, routine, flags, STATUS_INVALID_PARAMETER);
}

NTSTATUS NTAPI PsSetCreateProcessNotifyRoutine(
    PCREATE_PROCESS_NOTIFY_ROUTINE routine, BOOLEAN remove)
{
  return set_process_notify((PVOID)routine, 0, remove);
}

NTSTATUS NTAPI PsSetCreateProcessNotifyRoutineEx(
    PCREATE_PROCESS_NOTIFY_ROUTINE_EX routine, BOOLEAN remove)
{
  return set_process_notify((PVOID)routine, 2, remove);
}

NTSTATUS PspSetCreateProcessNotifyRoutineEx2(ULONG type, PVOID routine,
                                             BOOLEAN remove)
{
  if (type != 0)
    return STATUS_INVALID_PARAMETER;
  return set_process_notify(routine, 6, remove);
}

NTSTATUS NTAPI PsSetCreateThreadNotifyRoutine(
    PCREATE_THREAD_NOTIFY_ROUTINE routine)
{
  if (!routine)
    return STATUS_INVALID_PARAMETER;
  return add_notify(g_thread, (PVOID)routine, 0, STATUS_INSUFFICIENT_RESOURCES);
}

NTSTATUS PspSetCreateThreadNotifyRoutineEx(ULONG type, PVOID routine)
{
  if (type > 1)
    return STATUS_INVALID_PARAMETER;
  ULONG flags = type == 0 ? 1 : 2;
  if (!verify_callback_routine(routine, TRUE))
    return STATUS_ACCESS_DENIED;
  return add_notify(g_thread, routine, flags, STATUS_INSUFFICIENT_RESOURCES);
}

NTSTATUS NTAPI PsRemoveCreateThreadNotifyRoutine(
    PCREATE_THREAD_NOTIFY_ROUTINE routine)
{
  return remove_notify(g_thread, (PVOID)routine, FALSE, 0);
}

NTSTATUS NTAPI PsSetLoadImageNotifyRoutineEx(PLOAD_IMAGE_NOTIFY_ROUTINE routine,
                                             ULONG_PTR flags)
{
  if (flags & ~(ULONG_PTR)1)
    return STATUS_INVALID_PARAMETER_2_;
  if (!routine)
    return STATUS_INVALID_PARAMETER;
  return add_notify(g_image, (PVOID)routine, (ULONG)flags,
                    STATUS_INSUFFICIENT_RESOURCES);
}

NTSTATUS NTAPI PsSetLoadImageNotifyRoutine(PLOAD_IMAGE_NOTIFY_ROUTINE routine)
{
  return PsSetLoadImageNotifyRoutineEx(routine, 0);
}

NTSTATUS NTAPI PsRemoveLoadImageNotifyRoutine(
    PLOAD_IMAGE_NOTIFY_ROUTINE routine)
{
  return remove_notify(g_image, (PVOID)routine, FALSE, 0);
}

void PspSyncProcessNotify(PVOID routine, ULONG flags, BOOLEAN remove)
{
  if (!routine)
    return;
  if (remove)
    remove_notify(g_process, routine, TRUE, flags);
  else
    add_notify(g_process, routine, flags, STATUS_INVALID_PARAMETER);
}

void PspSyncThreadNotify(PVOID routine, ULONG flags, BOOLEAN remove)
{
  if (!routine)
    return;
  if (remove)
    remove_notify(g_thread, routine, FALSE, 0);
  else
    add_notify(g_thread, routine, flags, STATUS_INSUFFICIENT_RESOURCES);
}

void PspSyncImageNotify(PVOID routine, ULONG flags, BOOLEAN remove)
{
  if (!routine)
    return;
  if (remove)
    remove_notify(g_image, routine, FALSE, 0);
  else
    add_notify(g_image, routine, flags, STATUS_INSUFFICIENT_RESOURCES);
}

NTSTATUS PspNotifyProcessCreate(PEPROCESS process, PCUNICODE_STRING image,
                                PCUNICODE_STRING command_line)
{
  PS_CREATE_NOTIFY_INFO info = {};
  info.Size = sizeof(info);
  info.ParentProcessId = process->InheritedFromUniqueProcessId;
  info.CreatingThreadId.UniqueProcess = PsGetCurrentProcessId();
  info.CreatingThreadId.UniqueThread = PsGetCurrentThreadId();
  info.FileObject = process->ImageSection ? process->ImageSection->File
                                          : nullptr;
  info.Flags = image ? 1 : 0;
  info.ImageFileName = image;
  info.CommandLine = command_line;
  info.CreationStatus = STATUS_SUCCESS;
  PS_NOTIFY_BLOCK *list[NOTIFY_SLOTS];
  ULONG count = snapshot_notify(g_process, list);
  ULONG notified = 0;
  for (ULONG i = 0; i < count; i++) {
    PS_NOTIFY_BLOCK *blk = list[i];
    if (blk->Flags & 2) {
      ((PCREATE_PROCESS_NOTIFY_ROUTINE_EX)blk->Routine)(
          process, process->UniqueProcessId, &info);
      if (!NT_SUCCESS(info.CreationStatus))
        break;
    }
    else {
      ((PCREATE_PROCESS_NOTIFY_ROUTINE)blk->Routine)(
          process->InheritedFromUniqueProcessId, process->UniqueProcessId,
          TRUE);
    }
    notified = i + 1;
  }
  if (!NT_SUCCESS(info.CreationStatus)) {
    for (ULONG i = notified; i > 0; i--) {
      PS_NOTIFY_BLOCK *blk = list[i - 1];
      if (blk->Flags & 2) {
        ((PCREATE_PROCESS_NOTIFY_ROUTINE_EX)blk->Routine)(
            process, process->UniqueProcessId, nullptr);
      }
      else {
        ((PCREATE_PROCESS_NOTIFY_ROUTINE)blk->Routine)(
            process->InheritedFromUniqueProcessId, process->UniqueProcessId,
            FALSE);
      }
    }
    __atomic_store_n(&process->CreateNotifyReported, FALSE, __ATOMIC_RELEASE);
  }
  else {
    __atomic_store_n(&process->CreateNotifyReported, TRUE, __ATOMIC_RELEASE);
  }
  for (ULONG i = 0; i < count; i++)
    ExReleaseRundownProtection(&list[i]->Rundown);
  return info.CreationStatus;
}

void PspNotifyProcess(PEPROCESS process, BOOLEAN create)
{
  if (create) {
    PspNotifyProcessCreate(process, nullptr, nullptr);
    return;
  }
  if (!__atomic_exchange_n(&process->CreateNotifyReported, FALSE,
                           __ATOMIC_ACQ_REL)) {
    return;
  }
  PS_NOTIFY_BLOCK *list[NOTIFY_SLOTS];
  ULONG count = snapshot_notify(g_process, list);
  for (ULONG i = 0; i < count; i++) {
    PS_NOTIFY_BLOCK *blk = list[i];
    if (blk->Flags & 2) {
      ((PCREATE_PROCESS_NOTIFY_ROUTINE_EX)blk->Routine)(
          process, process->UniqueProcessId, nullptr);
    }
    else {
      ((PCREATE_PROCESS_NOTIFY_ROUTINE)blk->Routine)(
          process->InheritedFromUniqueProcessId, process->UniqueProcessId,
          FALSE);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
}

void PspNotifyThread(PETHREAD thread, BOOLEAN create)
{
  PEPROCESS owner = (PEPROCESS)thread->Tcb.Process;
  BOOLEAN is_system = owner && owner->SystemProcess;
  PS_NOTIFY_BLOCK *list[NOTIFY_SLOTS];
  ULONG count = snapshot_notify(g_thread, list);
  for (ULONG i = 0; i < count; i++) {
    PS_NOTIFY_BLOCK *blk = list[i];
    if (!is_system || !(blk->Flags & 1)) {
      ((PCREATE_THREAD_NOTIFY_ROUTINE)blk->Routine)(
          thread->Cid.UniqueProcess, thread->Cid.UniqueThread, create);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
}

static USHORT image_pe_machine(PVOID base, SIZE_T size, BOOLEAN system_mode)
{
  if (!base || size < sizeof(IMAGE_DOS_HEADER))
    return 0;
  IMAGE_DOS_HEADER dos = {};
  if (system_mode) {
    memcpy(&dos, base, sizeof(dos));
  }
  else {
    if (!NT_SUCCESS(MimeCopyFromUser(&dos, base, sizeof(dos))))
      return 0;
  }
  if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
      (SIZE_T)dos.e_lfanew + sizeof(ULONG) + sizeof(IMAGE_FILE_HEADER) > size) {
    return 0;
  }
  struct {
    ULONG Signature;
    IMAGE_FILE_HEADER FileHeader;
  } hdr = {};
  if (system_mode) {
    memcpy(&hdr, (const UCHAR *)base + dos.e_lfanew, sizeof(hdr));
  }
  else {
    if (!NT_SUCCESS(MimeCopyFromUser(&hdr, (const UCHAR *)base + dos.e_lfanew,
                                     sizeof(hdr)))) {
      return 0;
    }
  }
  if (hdr.Signature != IMAGE_NT_SIGNATURE)
    return 0;
  return hdr.FileHeader.Machine;
}

void PspNotifyImage(PCUNICODE_STRING name, PEPROCESS process, PVOID base,
                    SIZE_T size, PFILE_OBJECT file)
{
  WCHAR full_buf[512];
  UNICODE_STRING copy = {};
  if (name && name->Buffer && name->Length)
    copy = *name;
  if (file) {
    UNICODE_STRING resolved = {};
    if (NT_SUCCESS(ObpQueryNameString(file, &resolved, full_buf,
                                      RTL_NUMBER_OF(full_buf))) &&
        resolved.Length) {
      copy = resolved;
    }
  }
  if (!copy.Buffer || !copy.Length)
    return;
  UCHAR sig_level = 0;
  UCHAR sig_type = 0;
  if (file) {
    MI_CONTROL_AREA *ca = file->SectionObjectPointer
                              ? file->SectionObjectPointer->ImageSectionObject
                              : nullptr;
    MI_SEGMENT *seg = ca ? (MI_SEGMENT *)ca->Segment : nullptr;
    UCHAR cached = seg ? (UCHAR)((seg->SegmentFlags >> 24) & 0x7Fu) : 0;
    if (cached) {
      sig_level = cached & 0x0Fu;
      sig_type = (cached >> 4) & 0x07u;
    }
    else if (SeGetFileSignatureInfo(file, &sig_level, &sig_type, nullptr) &&
             seg) {
      ULONG sig_byte = (ULONG)(sig_level & 0x0Fu) |
                       ((ULONG)(sig_type & 0x07u) << 4);
      seg->SegmentFlags =
          (seg->SegmentFlags & 0x80FFFFFFu) | (sig_byte << 24);
    }
  }
  BOOLEAN system_mode = !process || (ULONG_PTR)base > MIME_USER_ADDRESS_LIMIT;
  USHORT img_machine = image_pe_machine(base, size, system_mode);
  BOOLEAN conflicting_arch = FALSE;
  if (img_machine) {
    if (system_mode) {
      conflicting_arch = img_machine != MIME_NATIVE_MACHINE;
    }
    else {
      USHORT proc_machine =
        process->Machine ? process->Machine : MIME_NATIVE_MACHINE;
      if (img_machine != proc_machine &&
          !(PspIsWow64Process(process) && img_machine == MIME_NATIVE_MACHINE)) {
        conflicting_arch = TRUE;
      }
    }
  }
  IMAGE_INFO_EX info = {};
  info.Size = sizeof(info);
  info.ImageInfo.Properties =
    IMAGE_ADDRESSING_MODE_32BIT | IMAGE_INFO_EXTENDED_INFO_PRESENT |
    (system_mode ? IMAGE_INFO_SYSTEM_MODE : 0u) |
    ((ULONG)(sig_level & 0xFu) << IMAGE_INFO_SIGNATURE_LEVEL_SHIFT) |
    ((ULONG)(sig_type & 0x7u) << IMAGE_INFO_SIGNATURE_TYPE_SHIFT);
  info.ImageInfo.ImageBase = base;
  info.ImageInfo.ImageSize = size;
  info.FileObject = file;
  if (!process) {
    PKLDR_DATA_TABLE_ENTRY mod = MiLookupModule((ULONG_PTR)base);
    if (mod && mod->BaseDllName.Buffer && mod->BaseDllName.Length) {
      MiPiDDBCacheInsert(&mod->BaseDllName, mod->TimeDateStamp, STATUS_SUCCESS);
    }
    else if (copy.Buffer && copy.Length) {
      ULONG chars = copy.Length / sizeof(WCHAR);
      ULONG start = chars;
      while (start > 0 && copy.Buffer[start - 1] != L'\\')
        start--;
      UNICODE_STRING leaf = {
        .Length = (USHORT)((chars - start) * sizeof(WCHAR)),
        .MaximumLength = (USHORT)((chars - start) * sizeof(WCHAR)),
        .Buffer = copy.Buffer + start,
      };
      ULONG ts = 0;
      if (base && size >= sizeof(IMAGE_DOS_HEADER)) {
        const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew >= 0 &&
            (SIZE_T)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) <= size) {
          const IMAGE_NT_HEADERS64 *nt =
            (const IMAGE_NT_HEADERS64 *)((const UCHAR *)base + dos->e_lfanew);
          if (nt->Signature == IMAGE_NT_SIGNATURE)
            ts = nt->FileHeader.TimeDateStamp;
        }
      }
      MiPiDDBCacheInsert(&leaf, ts, STATUS_SUCCESS);
    }
    SeNotifyImageVerificationDriverInfo(&copy, base, size, file, sig_level,
                                        sig_type);
  }
  PS_NOTIFY_BLOCK *list[NOTIFY_SLOTS];
  ULONG count = snapshot_notify(g_image, list);
  for (ULONG i = 0; i < count; i++) {
    PS_NOTIFY_BLOCK *blk = list[i];
    if (!conflicting_arch ||
        (blk->Flags & PS_IMAGE_NOTIFY_CONFLICTING_ARCHITECTURE)) {
      ((PLOAD_IMAGE_NOTIFY_ROUTINE)blk->Routine)(
          &copy, process ? process->UniqueProcessId : nullptr, &info.ImageInfo);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
}

BOOLEAN PspImageNotifyRegistered(void)
{
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++)
    if (__atomic_load_n(&g_image[i], __ATOMIC_ACQUIRE))
      return TRUE;
  return FALSE;
}
