#include "fsrtl.h"
#include <mime/ntse.h>

/*
 * directory change notification for file systems. a file system keeps a list per volume and a sync; each directory
 * handle watching has a notify on the list, holding the irps it waits with and the changes that came while none
 * waited. a change goes to the notifies of its directory, or of a directory above it for those watching the tree, in
 * FILE_NOTIFY_INFORMATION records of the name relative to the watched directory.
 */
#define STATUS_NOTIFY_CLEANUP_ ((NTSTATUS)0x0000010BL)
#define STATUS_NOTIFY_ENUM_DIR_ ((NTSTATUS)0x0000010CL)
#define STATUS_DELETE_PENDING_ ((NTSTATUS)0xC0000056L)
#define STATUS_CANCELLED_ ((NTSTATUS)0xC0000120L)
#define NOTIFY_TAG KI_TAG('F', 's', 'N', 'f')

typedef BOOLEAN(NTAPI *PCHECK_FOR_TRAVERSE_ACCESS)(PVOID context, PVOID target, PSECURITY_SUBJECT_CONTEXT subject);
typedef BOOLEAN(NTAPI *PFILTER_REPORT_CHANGE)(PVOID context, PVOID filter_context);

typedef struct _REAL_NOTIFY_SYNC {
    FAST_MUTEX Mutex;
    PKTHREAD Owner;
    ULONG Count;
} REAL_NOTIFY_SYNC;

typedef struct _NOTIFY_CHANGE {
    LIST_ENTRY Links;
    PVOID FsContext;
    PSTRING DirectoryName;
    USHORT CharacterSize;
    BOOLEAN WatchTree;
    BOOLEAN IgnoreBuffer;
    BOOLEAN Overflowed; /* changes were lost: the next irp hears it should list the directory again. */
    BOOLEAN DeletePending;
    ULONG CompletionFilter;
    LIST_ENTRY Irps;
    PSECURITY_SUBJECT_CONTEXT Subject;
    PCHECK_FOR_TRAVERSE_ACCESS Traverse;
    PFILTER_REPORT_CHANGE Filter;
    PEPROCESS Owner;
    PUCHAR Buffer; /* the changes nobody waited for, as many as the first irp's buffer took. */
    ULONG BufferSize, BufferUsed, LastEntry;
} NOTIFY_CHANGE;

static void acquire(PVOID sync)
{
    REAL_NOTIFY_SYNC *s = sync;
    if (s->Owner == KiCurrentThread()) {
        s->Count++;
        return;
    }
    ExAcquireFastMutex(&s->Mutex);
    s->Owner = KiCurrentThread();
    s->Count = 1;
}

static void release(PVOID sync)
{
    REAL_NOTIFY_SYNC *s = sync;
    if (--s->Count)
        return;
    s->Owner = nullptr;
    ExReleaseFastMutex(&s->Mutex);
}

void NTAPI FsRtlNotifyInitializeSync(PVOID *sync)
{
    REAL_NOTIFY_SYNC *s = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_RAISE_ON_FAILURE, sizeof(*s), NOTIFY_TAG);
    ExInitializeFastMutex(&s->Mutex);
    s->Owner = nullptr;
    s->Count = 0;
    *sync = s;
}

void NTAPI FsRtlNotifyUninitializeSync(PVOID *sync)
{
    if (*sync)
        ExFreePoolWithTag(*sync, NOTIFY_TAG);
    *sync = nullptr;
}

/* the irp's buffer, written in the requestor's process wherever the change comes from. */
static NTSTATUS write_irp_buffer(PIRP irp, const void *data, ULONG length)
{
    if (irp->MdlAddress) {
        PMDL mdl = irp->MdlAddress;
        PVOID va = (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
                       ? mdl->MappedSystemVa
                       : MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr, FALSE, 16 /* NormalPagePriority */);
        if (!va)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(va, data, length);
        return STATUS_SUCCESS;
    }
    if (irp->AssociatedIrp.SystemBuffer && (irp->Flags & IRP_BUFFERED_IO)) {
        memcpy(irp->AssociatedIrp.SystemBuffer, data, length);
        return STATUS_SUCCESS;
    }
    if (irp->RequestorMode == KernelMode) {
        memcpy(irp->UserBuffer, data, length);
        return STATUS_SUCCESS;
    }
    PEPROCESS process = IoGetRequestorProcess(irp);
    return process ? IopCopyToProcess(process, irp->UserBuffer, data, length) : STATUS_INVALID_PARAMETER;
}

static void complete(PIRP irp, NTSTATUS status, ULONG_PTR information)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_DISK_INCREMENT);
}

/* the irp is taken off its notify unless its cancel routine already ran. */
static BOOLEAN claim(PIRP irp)
{
    if (!IoSetCancelRoutine(irp, nullptr))
        return FALSE;
    RemoveEntryList(&irp->Tail.Overlay.ListEntry);
    InitializeListHead(&irp->Tail.Overlay.ListEntry);
    return TRUE;
}

/* the changes kept so far, or a request to list the directory again when they did not fit or were lost. */
static void complete_with_buffer(NOTIFY_CHANGE *n, PIRP irp)
{
    ULONG length = FsRtlpParameters(IoGetCurrentIrpStackLocation(irp))->NotifyDirectory.Length;
    if (n->Overflowed || (n->BufferUsed && n->BufferUsed > length) || n->IgnoreBuffer) {
        n->Overflowed = FALSE;
        n->BufferUsed = 0;
        complete(irp, STATUS_NOTIFY_ENUM_DIR_, 0);
        return;
    }
    ULONG used = n->BufferUsed;
    NTSTATUS status = used ? write_irp_buffer(irp, n->Buffer, used) : STATUS_SUCCESS;
    n->BufferUsed = 0;
    complete(irp, NT_SUCCESS(status) ? STATUS_SUCCESS : status, NT_SUCCESS(status) ? used : 0);
}

static void NTAPI cancel_notify(PDEVICE_OBJECT device, PIRP irp)
{
    IoReleaseCancelSpinLock(irp->CancelIrql);
    /* the notify is found through the list entry, which the sync guards: the irp holds the sync in its context. */
    PVOID sync = irp->Tail.Overlay.DriverContext[0];
    acquire(sync);
    RemoveEntryList(&irp->Tail.Overlay.ListEntry);
    InitializeListHead(&irp->Tail.Overlay.ListEntry);
    release(sync);
    complete(irp, STATUS_CANCELLED_, 0);
}

static NOTIFY_CHANGE *find(PLIST_ENTRY list, PVOID fs_context)
{
    for (PLIST_ENTRY l = list->Flink; l != list; l = l->Flink) {
        NOTIFY_CHANGE *n = CONTAINING_RECORD(l, NOTIFY_CHANGE, Links);
        if (n->FsContext == fs_context)
            return n;
    }
    return nullptr;
}

static void free_notify(NOTIFY_CHANGE *n)
{
    RemoveEntryList(&n->Links);
    if (n->Subject) {
        SeReleaseSubjectContext(n->Subject);
        ExFreePoolWithTag(n->Subject, NOTIFY_TAG);
    }
    if (n->Buffer)
        ExFreePoolWithTag(n->Buffer, NOTIFY_TAG);
    if (n->Owner)
        ObDereferenceObject(n->Owner);
    ExFreePoolWithTag(n, NOTIFY_TAG);
}

/* every irp of the notify ends with the status, the notify itself when asked. */
static void complete_all(NOTIFY_CHANGE *n, NTSTATUS status)
{
    while (!IsListEmpty(&n->Irps)) {
        PIRP irp = CONTAINING_RECORD(n->Irps.Flink, IRP, Tail.Overlay.ListEntry);
        if (!claim(irp)) {
            RemoveEntryList(&irp->Tail.Overlay.ListEntry);
            InitializeListHead(&irp->Tail.Overlay.ListEntry);
            continue;
        }
        complete(irp, status, 0);
    }
}

void NTAPI FsRtlNotifyFilterChangeDirectory(PVOID sync, PLIST_ENTRY list, PVOID fs_context, PSTRING directory,
                                            BOOLEAN watch_tree, BOOLEAN ignore_buffer, ULONG filter, PIRP irp,
                                            PCHECK_FOR_TRAVERSE_ACCESS traverse, PSECURITY_SUBJECT_CONTEXT subject,
                                            PFILTER_REPORT_CHANGE filter_callback)
{
    acquire(sync);
    NOTIFY_CHANGE *n = find(list, fs_context);
    /* no irp: the directory is being deleted, and its watchers hear so. */
    if (!irp) {
        if (n) {
            n->DeletePending = TRUE;
            complete_all(n, STATUS_DELETE_PENDING_);
        }
        release(sync);
        if (subject) {
            SeReleaseSubjectContext(subject);
            ExFreePool(subject);
        }
        return;
    }
    if (!n) {
        n = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*n), NOTIFY_TAG);
        if (!n) {
            release(sync);
            complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
            return;
        }
        n->FsContext = fs_context;
        n->DirectoryName = directory;
        n->CharacterSize = directory && directory->Length && ((PWSTR)directory->Buffer)[0] == L'\\' ? 2 : 1;
        n->WatchTree = watch_tree;
        n->IgnoreBuffer = ignore_buffer;
        n->CompletionFilter = filter;
        n->Traverse = traverse;
        n->Filter = filter_callback;
        n->Subject = subject;
        subject = nullptr;
        n->Owner = PsCurrentProcess();
        ObReferenceObject(n->Owner);
        InitializeListHead(&n->Irps);
        InsertTailList(list, &n->Links);
    }
    if (subject) {
        SeReleaseSubjectContext(subject);
        ExFreePool(subject);
    }
    if (n->DeletePending) {
        release(sync);
        complete(irp, STATUS_DELETE_PENDING_, 0);
        return;
    }
    if (n->BufferUsed || n->Overflowed) {
        complete_with_buffer(n, irp);
        release(sync);
        return;
    }
    IoMarkIrpPending(irp);
    irp->IoStatus.Information = (ULONG_PTR)n;
    irp->Tail.Overlay.DriverContext[0] = sync;
    InsertTailList(&n->Irps, &irp->Tail.Overlay.ListEntry);
    IoSetCancelRoutine(irp, cancel_notify);
    if (irp->Cancel && IoSetCancelRoutine(irp, nullptr)) {
        RemoveEntryList(&irp->Tail.Overlay.ListEntry);
        release(sync);
        complete(irp, STATUS_CANCELLED_, 0);
        return;
    }
    release(sync);
}

void NTAPI FsRtlNotifyFullChangeDirectory(PVOID sync, PLIST_ENTRY list, PVOID fs_context, PSTRING directory,
                                          BOOLEAN watch_tree, BOOLEAN ignore_buffer, ULONG filter, PIRP irp,
                                          PCHECK_FOR_TRAVERSE_ACCESS traverse, PSECURITY_SUBJECT_CONTEXT subject)
{
    FsRtlNotifyFilterChangeDirectory(sync, list, fs_context, directory, watch_tree, ignore_buffer, filter, irp,
                                     traverse, subject, nullptr);
}

void NTAPI FsRtlNotifyChangeDirectory(PVOID sync, PVOID fs_context, PSTRING directory, PLIST_ENTRY list,
                                      BOOLEAN watch_tree, ULONG filter, PIRP irp)
{
    FsRtlNotifyFilterChangeDirectory(sync, list, fs_context, directory, watch_tree, TRUE, filter, irp, nullptr,
                                     nullptr, nullptr);
}

static BOOLEAN same_chars(const UCHAR *a, const UCHAR *b, ULONG count, USHORT size)
{
    for (ULONG i = 0; i < count; i++) {
        WCHAR x = size == 2 ? ((const WCHAR *)a)[i] : a[i], y = size == 2 ? ((const WCHAR *)b)[i] : b[i];
        if (RtlUpcaseUnicodeChar(x) != RtlUpcaseUnicodeChar(y))
            return FALSE;
    }
    return TRUE;
}

/* appends one record to the notify's buffer, sized after the length of the first irp that waited. */
static void buffer_change(NOTIFY_CHANGE *n, ULONG action, const UCHAR *name, ULONG bytes, ULONG irp_length)
{
    ULONG record = (12 + bytes + 3) & ~3u;
    if (!n->Buffer) {
        n->BufferSize = irp_length ? irp_length : 4096;
        n->Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, n->BufferSize, NOTIFY_TAG);
        n->BufferUsed = 0;
    }
    if (!n->Buffer || n->BufferUsed + record > n->BufferSize) {
        n->Overflowed = TRUE;
        return;
    }
    if (n->BufferUsed)
        *(PULONG)(n->Buffer + n->LastEntry) = n->BufferUsed - n->LastEntry;
    PUCHAR e = n->Buffer + n->BufferUsed;
    *(PULONG)e = 0;
    *(PULONG)(e + 4) = action;
    *(PULONG)(e + 8) = bytes;
    memcpy(e + 12, name, bytes);
    n->LastEntry = n->BufferUsed;
    n->BufferUsed += record;
}

/*
 * the change of the target in every notify of its directory, or of one above it watching the tree. the name the
 * records carry is the target's below the watched directory, widened to unicode for an ansi file system.
 */
void NTAPI FsRtlNotifyFilterReportChange(PVOID sync, PLIST_ENTRY list, PSTRING target, USHORT name_offset,
                                         PSTRING stream, PSTRING normalized_parent, ULONG filter_match, ULONG action,
                                         PVOID target_context, PVOID filter_context)
{
    acquire(sync);
    for (PLIST_ENTRY l = list->Flink; l != list;) {
        NOTIFY_CHANGE *n = CONTAINING_RECORD(l, NOTIFY_CHANGE, Links);
        l = l->Flink;
        if (n->DeletePending || !(n->CompletionFilter & filter_match) || !n->DirectoryName)
            continue;
        USHORT size = n->CharacterSize;
        PSTRING parent = normalized_parent ? normalized_parent : target;
        ULONG parent_chars = normalized_parent ? parent->Length / size : (name_offset ? name_offset / size - 1 : 0);
        ULONG dir_chars = n->DirectoryName->Length / size;
        /* the root is one separator, its children follow it without another. */
        if (dir_chars == 1)
            dir_chars = 0;
        BOOLEAN direct = parent_chars == dir_chars;
        BOOLEAN below = n->WatchTree && parent_chars > dir_chars &&
                        (size == 2 ? ((PWSTR)parent->Buffer)[dir_chars] == L'\\' : parent->Buffer[dir_chars] == '\\');
        if ((!direct && !below) || !same_chars((const UCHAR *)parent->Buffer, (const UCHAR *)n->DirectoryName->Buffer,
                                               dir_chars, size))
            continue;
        if (below && n->Traverse && target_context && !n->Traverse(n->FsContext, target_context, n->Subject))
            continue;
        if (n->Filter && !n->Filter(n->FsContext, filter_context))
            continue;
        ULONG skip = dir_chars + 1;
        ULONG total = target->Length / size;
        if (skip > total)
            continue;
        ULONG chars = total - skip;
        WCHAR wide[512];
        const UCHAR *name;
        ULONG bytes;
        if (size == 2) {
            name = (const UCHAR *)((PWSTR)target->Buffer + skip);
            bytes = chars * sizeof(WCHAR);
        } else {
            ULONG made = 0;
            RtlMultiByteToUnicodeN(wide, sizeof(wide), &made, target->Buffer + skip, chars);
            name = (const UCHAR *)wide;
            bytes = made;
        }
        PIRP irp = IsListEmpty(&n->Irps) ? nullptr : CONTAINING_RECORD(n->Irps.Flink, IRP, Tail.Overlay.ListEntry);
        ULONG irp_length = irp ? FsRtlpParameters(IoGetCurrentIrpStackLocation(irp))->NotifyDirectory.Length : 0;
        if (!n->IgnoreBuffer)
            buffer_change(n, action, name, bytes, irp_length);
        else
            n->Overflowed = TRUE;
        if (irp && claim(irp))
            complete_with_buffer(n, irp);
    }
    release(sync);
}

void NTAPI FsRtlNotifyFullReportChange(PVOID sync, PLIST_ENTRY list, PSTRING target, USHORT name_offset,
                                       PSTRING stream, PSTRING normalized_parent, ULONG filter_match, ULONG action,
                                       PVOID target_context)
{
    FsRtlNotifyFilterReportChange(sync, list, target, name_offset, stream, normalized_parent, filter_match, action,
                                  target_context, nullptr);
}

void NTAPI FsRtlNotifyReportChange(PVOID sync, PLIST_ENTRY list, PSTRING target, PUSHORT name_offset,
                                   ULONG filter_match)
{
    FsRtlNotifyFilterReportChange(sync, list, target, *name_offset, nullptr, nullptr, filter_match, 0, nullptr,
                                  nullptr);
}

/* the handle closed: its irps end with STATUS_NOTIFY_CLEANUP and the notify goes. */
void NTAPI FsRtlNotifyCleanup(PVOID sync, PLIST_ENTRY list, PVOID fs_context)
{
    acquire(sync);
    NOTIFY_CHANGE *n = find(list, fs_context);
    if (n) {
        complete_all(n, STATUS_NOTIFY_CLEANUP_);
        free_notify(n);
    }
    release(sync);
}

void NTAPI FsRtlNotifyCleanupAll(PVOID sync, PLIST_ENTRY list)
{
    acquire(sync);
    while (!IsListEmpty(list)) {
        NOTIFY_CHANGE *n = CONTAINING_RECORD(list->Flink, NOTIFY_CHANGE, Links);
        complete_all(n, STATUS_NOTIFY_CLEANUP_);
        free_notify(n);
    }
    release(sync);
}

/*
 * the lite notifications of a file system that keeps a list for each directory: a watch has no name, and a change is
 * reported to every watch of the list it is given, its name relative to the directory and a stream after a colon.
 * the sync is made on first use.
 */
static void *lite_sync(PVOID *sync)
{
    if (!__atomic_load_n(sync, __ATOMIC_ACQUIRE)) {
        PVOID fresh;
        FsRtlNotifyInitializeSync(&fresh);
        PVOID expected = nullptr;
        if (!__atomic_compare_exchange_n(sync, &expected, fresh, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            FsRtlNotifyUninitializeSync(&fresh);
    }
    return *sync;
}

void NTAPI FsRtlNotifyFilterChangeDirectoryLite(PVOID *sync, PLIST_ENTRY list, PVOID fs_context, ULONG filter,
                                                BOOLEAN watch_tree, PIRP irp, PCHECK_FOR_TRAVERSE_ACCESS traverse,
                                                PSECURITY_SUBJECT_CONTEXT subject,
                                                PFILTER_REPORT_CHANGE filter_callback)
{
    if (IsListEmpty(list) && !irp)
        return;
    FsRtlNotifyFilterChangeDirectory(lite_sync(sync), list, fs_context, nullptr, watch_tree, FALSE, filter, irp,
                                     traverse, subject, filter_callback);
}

void NTAPI FsRtlNotifyFilterReportChangeLiteEx(PVOID *sync, PLIST_ENTRY list, PUNICODE_STRING name,
                                               PUNICODE_STRING stream, ULONG filter_match, ULONG action,
                                               PVOID target_context, PVOID filter_context, UCHAR flags,
                                               PVOID extended)
{
    if (IsListEmpty(list) || (extended && *(PULONG)extended < 0x58))
        return;
    PVOID s = lite_sync(sync);
    acquire(s);
    WCHAR joined[512];
    ULONG bytes = name->Length;
    if (bytes > sizeof(joined))
        bytes = sizeof(joined);
    memcpy(joined, name->Buffer, bytes);
    if (stream && bytes + 2 + stream->Length <= sizeof(joined)) {
        joined[bytes / 2] = L':';
        memcpy(joined + bytes / 2 + 1, stream->Buffer, stream->Length);
        bytes += 2 + stream->Length;
    }
    for (PLIST_ENTRY l = list->Flink; l != list;) {
        NOTIFY_CHANGE *n = CONTAINING_RECORD(l, NOTIFY_CHANGE, Links);
        l = l->Flink;
        if (n->DeletePending || !(n->CompletionFilter & filter_match))
            continue;
        /* a change below the directory reaches only a watch of the tree that may traverse to it. */
        if (!(flags & 1) && (!n->WatchTree || (n->Traverse && !n->Traverse(n->FsContext, target_context, n->Subject))))
            continue;
        if (n->Filter && filter_context && !n->Filter(n->FsContext, filter_context))
            continue;
        PIRP irp = IsListEmpty(&n->Irps) ? nullptr : CONTAINING_RECORD(n->Irps.Flink, IRP, Tail.Overlay.ListEntry);
        ULONG irp_length = irp ? FsRtlpParameters(IoGetCurrentIrpStackLocation(irp))->NotifyDirectory.Length : 0;
        buffer_change(n, action, (const UCHAR *)joined, bytes, irp_length);
        if (irp && claim(irp))
            complete_with_buffer(n, irp);
    }
    release(s);
}

void NTAPI FsRtlNotifyFilterReportChangeLite(PVOID *sync, PLIST_ENTRY list,
                                             PUNICODE_STRING name,
                                             PUNICODE_STRING stream,
                                             ULONG filter_match, ULONG action,
                                             PVOID target_context,
                                             PVOID filter_context, UCHAR flags)
{
  FsRtlNotifyFilterReportChangeLiteEx(sync, list, name, stream, filter_match,
                                      action, target_context, filter_context,
                                      flags, nullptr);
}
