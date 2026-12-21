#include "../ntos.h"

/* the small i/o manager routines drivers call about their thread, their stack and the request they serve. */
#define IRP_DEFER_IO_COMPLETION_PROCESS 0x2000
#define STATUS_EAS_NOT_SUPPORTED ((NTSTATUS)0xC000004FL)

PVOID NTAPI IoGetInitialStack(void)
{
    return KiCurrentThread()->InitialStack;
}

void NTAPI IoGetStackLimits(PULONG_PTR low, PULONG_PTR high)
{
    PKTHREAD thread = KiCurrentThread();
    *low = (ULONG_PTR)thread->StackLimit;
    *high = (ULONG_PTR)thread->StackBase;
}

LOGICAL NTAPI IoWithinStackLimits(ULONG_PTR start, SIZE_T size)
{
    PKTHREAD thread = KiCurrentThread();
    ULONG_PTR end = start + size;
    return start >= (ULONG_PTR)thread->StackLimit && end <= (ULONG_PTR)thread->StackBase && end >= start;
}

BOOLEAN NTAPI IoIsSystemThread(PETHREAD thread)
{
    return thread->SystemThread;
}

/* the process the request was made in, which an irp completed in another one names itself. */
PEPROCESS NTAPI IoGetRequestorProcess(PIRP irp)
{
    if (irp->Flags & IRP_DEFER_IO_COMPLETION_PROCESS)
        return (PEPROCESS)(irp->Overlay.AllocationSize.QuadPart & ~(LONGLONG)6);
    PETHREAD thread = irp->Tail.Overlay.Thread;
    if (!thread)
        return nullptr;
    if (irp->ApcEnvironment == 0)
        return (PEPROCESS)thread->Tcb.Process;
    if (irp->ApcEnvironment == 1)
        return (PEPROCESS)thread->Tcb.ApcStateProcess;
    return nullptr;
}

ULONG NTAPI IoGetRequestorProcessId(PIRP irp)
{
    PEPROCESS process = IoGetRequestorProcess(irp);
    return process ? (ULONG)(ULONG_PTR)process->UniqueProcessId : 0;
}

NTSTATUS NTAPI IoGetRequestorSessionId(PIRP irp, PULONG session)
{
    PEPROCESS process = IoGetRequestorProcess(irp);
    if (!process)
        return STATUS_UNSUCCESSFUL;
    *session = process->SessionId;
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI IoIs32bitProcess(PIRP irp)
{
    if (!irp) {
        PKTHREAD thread = KiCurrentThread();
        return thread->PreviousMode == UserMode && PspIsWow64Process((PEPROCESS)thread->ApcStateProcess);
    }
    if (irp->RequestorMode != UserMode)
        return FALSE;
    PEPROCESS process = IoGetRequestorProcess(irp);
    return process && PspIsWow64Process(process);
}

PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT device)
{
    PDEVICE_OBJECT top = IoGetAttachedDevice(device);
    ObReferenceObject(top);
    return top;
}

/* windows 11 answers for wdm 6.0 and every version before it. */
BOOLEAN NTAPI IoIsWdmVersionAvailable(UCHAR major, UCHAR minor)
{
    return major < 6 || (major == 6 && minor == 0);
}

void NTAPI IoAcquireCancelSpinLock(PKIRQL irql)
{
    *irql = KeAcquireQueuedSpinLock(LockQueueIoCancelLock);
}

void NTAPI IoReleaseCancelSpinLock(KIRQL irql)
{
    KeReleaseQueuedSpinLock(LockQueueIoCancelLock, irql);
}

void NTAPI IoAcquireVpbSpinLock(PKIRQL irql)
{
    *irql = KeAcquireQueuedSpinLock(LockQueueIoVpbLock);
}

void NTAPI IoReleaseVpbSpinLock(KIRQL irql)
{
    KeReleaseQueuedSpinLock(LockQueueIoVpbLock, irql);
}

/* a named event drivers share with programs, created or opened in the namespace and kept by its kernel handle. */
static PKEVENT named_event(PUNICODE_STRING name, PHANDLE handle, EVENT_TYPE type)
{
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, name, OBJ_OPENIF | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE h;
    if (!NT_SUCCESS(ZwCreateEvent(&h, EVENT_ALL_ACCESS, &oa, type, TRUE)))
        return nullptr;
    PVOID event;
    if (!NT_SUCCESS(ObReferenceObjectByHandle(h, 0, ExEventType, KernelMode, &event, nullptr))) {
        *handle = h;
        return nullptr;
    }
    ObDereferenceObject(event);
    *handle = h;
    return event;
}

PKEVENT NTAPI IoCreateNotificationEvent(PUNICODE_STRING name, PHANDLE handle)
{
    return named_event(name, handle, NotificationEvent);
}

PKEVENT NTAPI IoCreateSynchronizationEvent(PUNICODE_STRING name, PHANDLE handle)
{
    return named_event(name, handle, SynchronizationEvent);
}

NTSTATUS NTAPI IoAttachDeviceToDeviceStackSafe(PDEVICE_OBJECT source, PDEVICE_OBJECT target, PDEVICE_OBJECT *attached)
{
    PDEVICE_OBJECT below = IoAttachDeviceToDeviceStack(source, target);
    *attached = below;
    return below ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

NTSTATUS NTAPI IoEnumerateDeviceObjectList(PDRIVER_OBJECT driver,
                                           PDEVICE_OBJECT *list, ULONG size,
                                           PULONG count)
{
  KIRQL irql;
  KeAcquireSpinLock(&IopDatabaseLock, &irql);
  ULONG n = 0;
  for (PDEVICE_OBJECT d = driver->DeviceObject; d; d = d->NextDevice)
    n++;
  *count = n;
  ULONG slots = size / sizeof(PDEVICE_OBJECT);
  NTSTATUS status = slots < n ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
  PDEVICE_OBJECT d = driver->DeviceObject;
  for (ULONG i = 0; i < slots && d; i++, d = d->NextDevice) {
    ObReferenceObject(d);
    list[i] = d;
  }
  KeReleaseSpinLock(&IopDatabaseLock, irql);
  return status;
}

NTSTATUS NTAPI IoGetDeviceProperty(PDEVICE_OBJECT device, ULONG property,
                                   ULONG length, PVOID buffer, PULONG result)
{
  return IopPnpGetDeviceProperty(device, property, length, buffer, result);
}

void NTAPI PoStartNextPowerIrp(PIRP irp)
{
    (void)irp;
}

#define STATUS_NO_EAS_ON_FILE_ ((NTSTATUS)0xC0000052L)
#define STATUS_NO_MORE_EAS_ ((NTSTATUS)0x80000012L)
#define STATUS_EA_LIST_INCONSISTENT_ ((NTSTATUS)0x80000014L)
#define EA_TAG KI_TAG('K', 'e', 'E', 'a')

typedef struct KERNEL_EA_ITEM {
  LIST_ENTRY Links;
  UCHAR Flags;
  UCHAR NameLength;
  USHORT ValueLength;
  char Name[256];
  PUCHAR Value;
} KERNEL_EA_ITEM;

typedef struct KERNEL_EA_FILE {
  LIST_ENTRY Links;
  ULONG Volume;
  ULONG64 FileId;
  PWSTR Path;
  LIST_ENTRY Items;
} KERNEL_EA_FILE;

static LIST_ENTRY g_ea_files = {&g_ea_files, &g_ea_files};
static KSPIN_LOCK g_ea_lock;

static BOOLEAN ea_key_of(PFILE_OBJECT file, PULONG vol, PULONG64 fid)
{
  if (!file)
    return FALSE;
  if (IoFileIdentity(file, vol, fid))
    return TRUE;
  if (!file->FsContext)
    return FALSE;
  *vol = 0xFFFFFFFFu;
  *fid = (ULONG64)(ULONG_PTR)file->FsContext;
  return TRUE;
}

static BOOLEAN ea_name_eq(const char *a, ULONG alen, const char *b, ULONG blen)
{
  if (alen != blen)
    return FALSE;
  for (ULONG i = 0; i < alen; i++) {
    UCHAR ca = (UCHAR)a[i];
    UCHAR cb = (UCHAR)b[i];
    if (ca >= 'a' && ca <= 'z')
      ca -= 'a' - 'A';
    if (cb >= 'a' && cb <= 'z')
      cb -= 'a' - 'A';
    if (ca != cb)
      return FALSE;
  }
  return TRUE;
}

static BOOLEAN ea_name_prefix(const char *name, ULONG nlen, const char *prefix,
                              ULONG plen)
{
  if (nlen < plen)
    return FALSE;
  for (ULONG i = 0; i < plen; i++) {
    UCHAR ca = (UCHAR)name[i];
    UCHAR cb = (UCHAR)prefix[i];
    if (ca >= 'a' && ca <= 'z')
      ca -= 'a' - 'A';
    if (cb >= 'a' && cb <= 'z')
      cb -= 'a' - 'A';
    if (ca != cb)
      return FALSE;
  }
  return TRUE;
}

static PCWSTR ea_strip_path_prefix(PCWSTR path)
{
  if (!path)
    return L"";
  if (path[0] == L'\\' && path[1] == L'?' && path[2] == L'?' &&
      path[3] == L'\\' && path[4] && path[5] == L':') {
    return path + 6;
  }
  if (path[0] && path[1] == L':')
    return path + 2;
  static const WCHAR dev_prefix[] = L"\\Device\\HarddiskVolume";
  ULONG plen = (ULONG)(RTL_NUMBER_OF(dev_prefix) - 1u);
  if (!_wcsnicmp(path, dev_prefix, plen)) {
    PCWSTR p = path + plen;
    while (*p >= L'0' && *p <= L'9')
      p++;
    if (*p == L'\\')
      return p;
  }
  return path;
}

static BOOLEAN ea_path_eq(PCWSTR a, PCWSTR b)
{
  if (!a || !b)
    return FALSE;
  a = ea_strip_path_prefix(a);
  b = ea_strip_path_prefix(b);
  while (*a == L'\\')
    a++;
  while (*b == L'\\')
    b++;
  if (!*a || !*b)
    return FALSE;
  return _wcsicmp(a, b) == 0;
}

static PWSTR ea_dup_file_path(PFILE_OBJECT file)
{
  if (!file || !file->FileName.Buffer || !file->FileName.Length)
    return nullptr;
  ULONG chars = file->FileName.Length / sizeof(WCHAR);
  PWSTR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                               (SIZE_T)(chars + 1u) * sizeof(WCHAR), EA_TAG);
  if (!copy)
    return nullptr;
  memcpy(copy, file->FileName.Buffer, chars * sizeof(WCHAR));
  copy[chars] = 0;
  return copy;
}

void IoPurgeKernelEas(PCWSTR path)
{
  if (!path || !path[0])
    return;
  LIST_ENTRY dead_items;
  LIST_ENTRY dead_files;
  InitializeListHead(&dead_items);
  InitializeListHead(&dead_files);

  KIRQL irql;
  KeAcquireSpinLock(&g_ea_lock, &irql);
  for (PLIST_ENTRY fe = g_ea_files.Flink; fe != &g_ea_files;) {
    PLIST_ENTRY fnext = fe->Flink;
    KERNEL_EA_FILE *f = CONTAINING_RECORD(fe, KERNEL_EA_FILE, Links);
    if (f->Path && ea_path_eq(f->Path, path)) {
      for (PLIST_ENTRY ie = f->Items.Flink; ie != &f->Items;) {
        PLIST_ENTRY inext = ie->Flink;
        KERNEL_EA_ITEM *it = CONTAINING_RECORD(ie, KERNEL_EA_ITEM, Links);
        if (ea_name_prefix(it->Name, it->NameLength, "$Kernel.Purge.", 14u)) {
          RemoveEntryList(&it->Links);
          InsertTailList(&dead_items, &it->Links);
        }
        ie = inext;
      }
      if (IsListEmpty(&f->Items)) {
        RemoveEntryList(&f->Links);
        InsertTailList(&dead_files, &f->Links);
      }
    }
    fe = fnext;
  }
  KeReleaseSpinLock(&g_ea_lock, irql);

  while (!IsListEmpty(&dead_items)) {
    PLIST_ENTRY e = RemoveHeadList(&dead_items);
    KERNEL_EA_ITEM *it = CONTAINING_RECORD(e, KERNEL_EA_ITEM, Links);
    if (it->Value)
      ExFreePoolWithTag(it->Value, EA_TAG);
    ExFreePoolWithTag(it, EA_TAG);
  }
  while (!IsListEmpty(&dead_files)) {
    PLIST_ENTRY e = RemoveHeadList(&dead_files);
    KERNEL_EA_FILE *f = CONTAINING_RECORD(e, KERNEL_EA_FILE, Links);
    if (f->Path)
      ExFreePoolWithTag(f->Path, EA_TAG);
    ExFreePoolWithTag(f, EA_TAG);
  }
}

static KERNEL_EA_FILE *ea_find_file_locked(ULONG vol, ULONG64 fid)
{
  for (PLIST_ENTRY e = g_ea_files.Flink; e != &g_ea_files; e = e->Flink) {
    KERNEL_EA_FILE *f = CONTAINING_RECORD(e, KERNEL_EA_FILE, Links);
    if (f->Volume == vol && f->FileId == fid)
      return f;
  }
  return nullptr;
}

static KERNEL_EA_ITEM *ea_find_item_locked(KERNEL_EA_FILE *f, const char *name,
                                           ULONG len)
{
  for (PLIST_ENTRY e = f->Items.Flink; e != &f->Items; e = e->Flink) {
    KERNEL_EA_ITEM *it = CONTAINING_RECORD(e, KERNEL_EA_ITEM, Links);
    if (ea_name_eq(it->Name, it->NameLength, name, len))
      return it;
  }
  return nullptr;
}

static ULONG ea_pack_entry(PUCHAR dst, ULONG avail, UCHAR flags,
                           const char *name, UCHAR nlen, const UCHAR *val,
                           USHORT vlen)
{
  ULONG raw = 8u + (ULONG)nlen + 1u + (ULONG)vlen;
  ULONG aligned = (raw + 3u) & ~3u;
  if (avail < raw)
    return 0;
  ULONG clear = aligned <= avail ? aligned : raw;
  memset(dst, 0, clear);
  dst[4] = flags;
  dst[5] = nlen;
  *(PUSHORT)(dst + 6) = vlen;
  memcpy(dst + 8, name, nlen);
  dst[8 + nlen] = 0;
  if (vlen && val)
    memcpy(dst + 8 + nlen + 1, val, vlen);
  return aligned <= avail ? aligned : raw;
}

/* query kernel extended attributes stored for a file object. */
NTSTATUS NTAPI FsRtlQueryKernelEaFile(PFILE_OBJECT file, PVOID buffer,
                                      ULONG length, BOOLEAN single, PVOID list,
                                      ULONG list_length, PULONG index,
                                      BOOLEAN restart, PULONG returned)
{
  if (returned)
    *returned = 0;
  if (!file || (!buffer && length))
    return STATUS_INVALID_PARAMETER;
  ULONG vol = 0;
  ULONG64 fid = 0;
  if (!ea_key_of(file, &vol, &fid))
    return STATUS_NO_EAS_ON_FILE_;

  KIRQL irql;
  KeAcquireSpinLock(&g_ea_lock, &irql);
  KERNEL_EA_FILE *f = ea_find_file_locked(vol, fid);

  if (list && list_length) {
    if (list_length < 6u) {
      KeReleaseSpinLock(&g_ea_lock, irql);
      return STATUS_EA_LIST_INCONSISTENT_;
    }
    PUCHAR out = (PUCHAR)buffer;
    ULONG written = 0, prev_off = 0;
    BOOLEAN have_prev = FALSE;
    ULONG pos = 0;
    NTSTATUS st = STATUS_SUCCESS;
    while (pos + 6u <= list_length) {
      const UCHAR *ge = (const UCHAR *)list + pos;
      ULONG next = *(const ULONG *)ge;
      UCHAR nlen = ge[4];
      if (!nlen || pos + 5u + nlen > list_length) {
        st = STATUS_EA_LIST_INCONSISTENT_;
        break;
      }
      const char *name = (const char *)(ge + 5);
      KERNEL_EA_ITEM *it = f ? ea_find_item_locked(f, name, nlen) : nullptr;
      UCHAR flags = it ? it->Flags : 0;
      USHORT vlen = it ? it->ValueLength : 0;
      const UCHAR *val = it ? it->Value : nullptr;
      ULONG step =
        ea_pack_entry(out + written, length - written, flags, name, nlen,
                      val, vlen);
      if (!step) {
        st = have_prev ? STATUS_BUFFER_OVERFLOW : STATUS_BUFFER_TOO_SMALL;
        break;
      }
      if (have_prev)
        *(PULONG)(out + prev_off) = written - prev_off;
      prev_off = written;
      have_prev = TRUE;
      written += step;
      if (single || !next)
        break;
      if (pos + next <= pos || pos + next > list_length ||
          pos + next + 6u > list_length) {
        st = STATUS_EA_LIST_INCONSISTENT_;
        break;
      }
      pos += next;
    }
    KeReleaseSpinLock(&g_ea_lock, irql);
    if (returned)
      *returned = written;
    return st;
  }

  if (!f || IsListEmpty(&f->Items)) {
    KeReleaseSpinLock(&g_ea_lock, irql);
    return STATUS_NO_EAS_ON_FILE_;
  }

  ULONG start = 0;
  if (!restart && index && *index > 0)
    start = *index - 1u;
  PUCHAR out = (PUCHAR)buffer;
  ULONG written = 0, prev_off = 0, idx = 0;
  BOOLEAN have_prev = FALSE, overflow = FALSE;
  for (PLIST_ENTRY e = f->Items.Flink; e != &f->Items; e = e->Flink, idx++) {
    if (idx < start)
      continue;
    KERNEL_EA_ITEM *it = CONTAINING_RECORD(e, KERNEL_EA_ITEM, Links);
    ULONG step =
      ea_pack_entry(out + written, length - written, it->Flags, it->Name,
                    it->NameLength, it->Value, it->ValueLength);
    if (!step) {
      overflow = TRUE;
      break;
    }
    if (have_prev)
      *(PULONG)(out + prev_off) = written - prev_off;
    prev_off = written;
    have_prev = TRUE;
    written += step;
    if (single)
      break;
  }
  KeReleaseSpinLock(&g_ea_lock, irql);
  if (returned)
    *returned = written;
  if (!have_prev)
    return overflow ? STATUS_BUFFER_TOO_SMALL : STATUS_NO_MORE_EAS_;
  return overflow ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* set or delete kernel extended attributes on a file object. */
NTSTATUS NTAPI FsRtlSetKernelEaFile(PFILE_OBJECT file, PVOID buffer,
                                    ULONG length)
{
  if (!file || !buffer || length < 9u)
    return STATUS_INVALID_PARAMETER;
  ULONG vol = 0;
  ULONG64 fid = 0;
  if (!ea_key_of(file, &vol, &fid))
    return STATUS_INVALID_DEVICE_REQUEST;

  const UCHAR *src = (const UCHAR *)buffer;
  ULONG pos = 0;
  while (pos + 8u <= length) {
    ULONG next = *(const ULONG *)(src + pos);
    UCHAR nlen = src[pos + 5];
    USHORT vlen = *(const USHORT *)(src + pos + 6);
    if (!nlen || pos + 8u + nlen + 1u + vlen > length)
      return STATUS_EA_LIST_INCONSISTENT_;
    if (!next)
      break;
    if (pos + next <= pos || pos + next > length ||
        pos + next + 8u > length)
      return STATUS_EA_LIST_INCONSISTENT_;
    pos += next;
  }

  PWSTR path_copy = ea_dup_file_path(file);
  PWSTR old_path = nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_ea_lock, &irql);
  KERNEL_EA_FILE *f = ea_find_file_locked(vol, fid);
  if (!f) {
    f = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*f), EA_TAG);
    if (!f) {
      KeReleaseSpinLock(&g_ea_lock, irql);
      if (path_copy)
        ExFreePoolWithTag(path_copy, EA_TAG);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    f->Volume = vol;
    f->FileId = fid;
    f->Path = path_copy;
    path_copy = nullptr;
    InitializeListHead(&f->Items);
    InsertTailList(&g_ea_files, &f->Links);
  }
  else if (path_copy) {
    if (!f->Path || !ea_path_eq(f->Path, path_copy)) {
      old_path = f->Path;
      f->Path = path_copy;
      path_copy = nullptr;
    }
  }

  pos = 0;
  NTSTATUS st = STATUS_SUCCESS;
  while (pos + 8u <= length) {
    ULONG next = *(const ULONG *)(src + pos);
    UCHAR flags = src[pos + 4];
    UCHAR nlen = src[pos + 5];
    USHORT vlen = *(const USHORT *)(src + pos + 6);
    const char *name = (const char *)(src + pos + 8);
    const UCHAR *val = src + pos + 8 + nlen + 1;
    KERNEL_EA_ITEM *it = ea_find_item_locked(f, name, nlen);
    if (vlen == 0) {
      if (it) {
        RemoveEntryList(&it->Links);
        if (it->Value)
          ExFreePoolWithTag(it->Value, EA_TAG);
        ExFreePoolWithTag(it, EA_TAG);
      }
    }
    else {
      PUCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, vlen, EA_TAG);
      if (!copy) {
        st = STATUS_INSUFFICIENT_RESOURCES;
        break;
      }
      memcpy(copy, val, vlen);
      if (it) {
        if (it->Value)
          ExFreePoolWithTag(it->Value, EA_TAG);
        it->Flags = flags;
        it->ValueLength = vlen;
        it->Value = copy;
      }
      else {
        it = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*it), EA_TAG);
        if (!it) {
          ExFreePoolWithTag(copy, EA_TAG);
          st = STATUS_INSUFFICIENT_RESOURCES;
          break;
        }
        memset(it, 0, sizeof(*it));
        it->Flags = flags;
        it->NameLength = nlen;
        it->ValueLength = vlen;
        memcpy(it->Name, name, nlen);
        it->Value = copy;
        InsertTailList(&f->Items, &it->Links);
      }
    }
    if (!next)
      break;
    pos += next;
  }
  KeReleaseSpinLock(&g_ea_lock, irql);
  if (path_copy)
    ExFreePoolWithTag(path_copy, EA_TAG);
  if (old_path)
    ExFreePoolWithTag(old_path, EA_TAG);
  return st;
}
