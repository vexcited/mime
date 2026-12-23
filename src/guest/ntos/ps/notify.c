#include "../ntos.h"

typedef struct _EX_RUNDOWN_REF {
  ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;
void NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF ref);
BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF ref);

NTSTATUS ObpCaptureNameString(PVOID object, PUNICODE_STRING name);
NTSTATUS NTAPI SeGetCachedSigningLevel(PFILE_OBJECT file, PULONG flags,
                                       PUCHAR level, PUCHAR thumbprint,
                                       PULONG thumbprint_size,
                                       PULONG algorithm);

#define NOTIFY_SLOTS 64
#define STATUS_INVALID_PARAMETER_2_ ((NTSTATUS)0xC00000F0L)
#define LDRP_IMAGE_INTEGRITY_FORCED 0x20u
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
#define IMAGE_INFO_MACHINE_TYPE_MISMATCH (1u << 11)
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
  return (module->Flags & LDRP_IMAGE_INTEGRITY_FORCED) != 0;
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

/*
 * the routine of one slot, protected until released. the walks hold one at a
 * time, so a routine may unregister another that has not run yet.
 */
static PS_NOTIFY_BLOCK *acquire_notify(PS_NOTIFY_BLOCK **slots, ULONG i)
{
  if (!__atomic_load_n(&slots[i], __ATOMIC_ACQUIRE))
    return nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  PS_NOTIFY_BLOCK *blk = slots[i];
  if (blk && !ExAcquireRundownProtection(&blk->Rundown))
    blk = nullptr;
  KeReleaseSpinLock(&g_lock, irql);
  return blk;
}

static BOOLEAN any_notify(PS_NOTIFY_BLOCK **slots)
{
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++)
    if (__atomic_load_n(&slots[i], __ATOMIC_ACQUIRE))
      return TRUE;
  return FALSE;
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

/*
 * PspCallProcessNotifyRoutines: the walk ends at the routine that refuses the
 * process. its caller then ends the process, whose exit is told to them all.
 */
NTSTATUS PspNotifyProcessCreate(PEPROCESS process, PCUNICODE_STRING image,
                                PCUNICODE_STRING command_line)
{
  PFILE_OBJECT file =
    process->ImageSection ? process->ImageSection->File : nullptr;
  PS_CREATE_NOTIFY_INFO info = {
    .Size = sizeof(info),
    .Flags = image ? 1 : 0,
    .ParentProcessId = process->InheritedFromUniqueProcessId,
    .CreatingThreadId = {PsGetCurrentProcessId(), PsGetCurrentThreadId()},
    .FileObject = file,
    .ImageFileName = image ? image : file ? &file->FileName : nullptr,
    .CommandLine = command_line,
    .CreationStatus = STATUS_SUCCESS,
  };
  __atomic_store_n(&process->CreateNotifyReported, TRUE, __ATOMIC_RELEASE);
  if (!any_notify(g_process))
    return STATUS_SUCCESS;

  KeEnterCriticalRegion();
  for (ULONG i = 0; i < NOTIFY_SLOTS && NT_SUCCESS(info.CreationStatus); i++) {
    PS_NOTIFY_BLOCK *blk = acquire_notify(g_process, i);
    if (!blk)
      continue;
    if (blk->Flags & 2) {
      KiInvokeCallback4(blk->Routine, FALSE, (ULONG_PTR)process,
                        (ULONG_PTR)process->UniqueProcessId, (ULONG_PTR)&info,
                        0);
    }
    else {
      KiInvokeCallback4(blk->Routine, FALSE,
                        (ULONG_PTR)process->InheritedFromUniqueProcessId,
                        (ULONG_PTR)process->UniqueProcessId, TRUE, 0);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
  KeLeaveCriticalRegion();
  return info.CreationStatus;
}

void PspNotifyProcess(PEPROCESS process, BOOLEAN create)
{
  if (create) {
    PspNotifyProcessCreate(process, nullptr, nullptr);
    return;
  }
  if (!__atomic_exchange_n(&process->CreateNotifyReported, FALSE,
                           __ATOMIC_ACQ_REL) ||
      !any_notify(g_process)) {
    return;
  }

  KeEnterCriticalRegion();
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++) {
    PS_NOTIFY_BLOCK *blk = acquire_notify(g_process, i);
    if (!blk)
      continue;
    if (blk->Flags & 2) {
      KiInvokeCallback4(blk->Routine, FALSE, (ULONG_PTR)process,
                        (ULONG_PTR)process->UniqueProcessId, 0, 0);
    }
    else {
      KiInvokeCallback4(blk->Routine, FALSE,
                        (ULONG_PTR)process->InheritedFromUniqueProcessId,
                        (ULONG_PTR)process->UniqueProcessId, FALSE, 0);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
  KeLeaveCriticalRegion();
}

void PspNotifyThread(PETHREAD thread, BOOLEAN create)
{
  if (!any_notify(g_thread))
    return;
  PEPROCESS owner = (PEPROCESS)thread->Tcb.Process;
  BOOLEAN is_system = owner && owner->SystemProcess;
  KeEnterCriticalRegion();
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++) {
    PS_NOTIFY_BLOCK *blk = acquire_notify(g_thread, i);
    if (!blk)
      continue;
    if (!is_system || !(blk->Flags & 1)) {
      KiInvokeCallback4(blk->Routine, FALSE,
                        (ULONG_PTR)thread->Cid.UniqueProcess,
                        (ULONG_PTR)thread->Cid.UniqueThread, create, 0);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
  KeLeaveCriticalRegion();
}

static USHORT read_pe_machine(PVOID base, SIZE_T size, BOOLEAN system_mode)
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

/* the routines run in the process that maps the image, not its target. */
static USHORT image_pe_machine(PEPROCESS process, PVOID base, SIZE_T size,
                               BOOLEAN system_mode)
{
  if (system_mode || process == (PEPROCESS)KiCurrentThread()->ApcStateProcess)
    return read_pe_machine(base, size, system_mode);
  KAPC_STATE saved;
  KeStackAttachProcess(&process->Pcb, &saved);
  USHORT machine = read_pe_machine(base, size, FALSE);
  KeUnstackDetachProcess(&saved);
  return machine;
}

void PspNotifyImage(PCUNICODE_STRING name, PEPROCESS process, PVOID base,
                    SIZE_T size, PFILE_OBJECT file)
{
  WCHAR full_buf[512];
  PWSTR full_pool = nullptr;
  UNICODE_STRING copy = {};
  if (name && name->Buffer && name->Length)
    copy = *name;
  if (file) {
    UNICODE_STRING resolved = {};
    NTSTATUS status = ObpQueryNameString(file, &resolved, full_buf,
                                         RTL_NUMBER_OF(full_buf));
    if (status == STATUS_BUFFER_TOO_SMALL) {
      status = ObpCaptureNameString(file, &resolved);
      if (NT_SUCCESS(status))
        full_pool = resolved.Buffer;
    }
    if (NT_SUCCESS(status) && resolved.Length)
      copy = resolved;
  }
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
  USHORT img_machine = image_pe_machine(process, base, size, system_mode);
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
    (conflicting_arch ? IMAGE_INFO_MACHINE_TYPE_MISMATCH : 0u) |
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
  KeEnterCriticalRegion();
  for (ULONG i = 0; i < NOTIFY_SLOTS; i++) {
    PS_NOTIFY_BLOCK *blk = acquire_notify(g_image, i);
    if (!blk)
      continue;
    if (!conflicting_arch ||
        (blk->Flags & PS_IMAGE_NOTIFY_CONFLICTING_ARCHITECTURE)) {
      KiInvokeCallback4(
        blk->Routine, FALSE, (ULONG_PTR)&copy,
        (ULONG_PTR)(process ? process->UniqueProcessId : nullptr),
        (ULONG_PTR)&info.ImageInfo, 0);
    }
    ExReleaseRundownProtection(&blk->Rundown);
  }
  KeLeaveCriticalRegion();
  if (full_pool)
    ExFreePool(full_pool);
}

BOOLEAN PspImageNotifyRegistered(void)
{
  return any_notify(g_image);
}
