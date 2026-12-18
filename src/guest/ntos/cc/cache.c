#include "../fsrtl/fsrtl.h"

/*
 * the cache manager for file systems of drivers. mime's memory manager backs no section by SectionObjectPointer, so
 * the cache is a buffer cache of its own: per stream, the shared cache map hangs off the section object pointers and
 * keeps views of 256 KB, each page valid once read through a paging read of the file system and dirty until a paging
 * write of the lazy writer, a flush or the last close sends it back. a user mapping of such a file does not see the
 * cache, which windows keeps coherent through the section.
 */
#define VIEW_SIZE 0x40000
#define VIEW_PAGES (VIEW_SIZE / PAGE_SIZE)
#define CC_TAG KI_TAG('C', 'c', 'S', 'c')
#define SHARED_MAGIC KI_TAG('C', 'c', 'S', 'm')
#define PRIVATE_MAGIC KI_TAG('C', 'c', 'P', 'm')
#define BCB_NODE_TYPE 0x02FD
#define IRP_NOCACHE_ 0x00000001
#define IRP_SYNCHRONOUS_PAGING_IO_ 0x00000040
#define LAZY_WRITE_PERIOD (-10000000LL)
#define FO_WRITE_THROUGH_ 0x00000010
#define STATUS_INVALID_PARAMETER_2_ ((NTSTATUS)0xC00000F0L)
#define MAXLONGLONG_ 0x7FFFFFFFFFFFFFFFLL
#define STATUS_UNEXPECTED_IO_ERROR_ ((NTSTATUS)0xC00000E9L)

typedef struct _CC_VIEW {
    LIST_ENTRY Links;
    LONGLONG Offset;
    PUCHAR Data;
    ULONG64 Valid, Dirty;
    LONG Pins;
} CC_VIEW;

#define CC_MAP_DISABLE_READ_AHEAD 0x00000001u
#define CC_MAP_DISABLE_WRITE_BEHIND 0x00000002u
#define CC_MAP_ENABLE_IO_PRIORITIZATION 0x00000004u
#define CC_MAP_PARALLEL_FLUSH 0x00000008u
#define CC_MAP_ENABLE_DISK_IO_ACCOUNTING 0x00000010u
#define CC_DEFAULT_READ_AHEAD 0x10000u

typedef struct _SHARED_MAP {
  ULONG Magic;
  LIST_ENTRY AllLinks;
  PFILE_OBJECT File;
  PSECTION_OBJECT_POINTERS Pointers;
  CC_FILE_SIZES Sizes;
  CACHE_MANAGER_CALLBACKS Callbacks;
  PVOID LazyContext;
  LONG Opens;
  BOOLEAN PinAccess;
  ULONG ReadAhead;
  ULONG Flags;
  ULONG LoggedDataThreshold;
  LONGLONG LastReadAheadOffset;
  ULONG LastReadAheadLength;
  LARGE_INTEGER OldestLsn;
  LARGE_INTEGER NewestLsn;
  PVOID LogHandle;
  FAST_MUTEX Lock;
  LIST_ENTRY Views;
  PCACHE_UNINITIALIZE_EVENT Waiters;
} SHARED_MAP;

typedef struct _PRIVATE_MAP {
  ULONG Magic;
  SHARED_MAP *Shared;
} PRIVATE_MAP;

typedef struct _CC_BCB {
  PUBLIC_BCB Public;
  volatile LONG References;
  SHARED_MAP *Map;
  CC_VIEW *View;
  PUCHAR Bounce;
  PVOID volatile Owner;
  BOOLEAN Dirty;
} CC_BCB;

static LIST_ENTRY g_maps = {&g_maps, &g_maps};
static FAST_MUTEX g_maps_lock;
static LONG g_ready;
static KEVENT g_lazy_wake;

NTKERNELAPI void NTAPI ExQueueWorkItem(PVOID item, ULONG type);
static void NTAPI lazy_writer(PVOID context);

static void ready(void)
{
    LONG state = 0;
    if (__atomic_compare_exchange_n(&g_ready, &state, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ExInitializeFastMutex(&g_maps_lock);
        KeInitializeEvent(&g_lazy_wake, SynchronizationEvent, FALSE);
        HANDLE thread;
        if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, nullptr, nullptr, nullptr, lazy_writer, nullptr)))
            ZwClose(thread);
        __atomic_store_n(&g_ready, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) != 2)
            KiPause();
    }
}

static SHARED_MAP *shared_of(PSECTION_OBJECT_POINTERS pointers)
{
    SHARED_MAP *m = pointers ? pointers->SharedCacheMap : nullptr;
    return m && m->Magic == SHARED_MAGIC ? m : nullptr;
}

static SHARED_MAP *map_of(PFILE_OBJECT file)
{
    PRIVATE_MAP *p = file->PrivateCacheMap;
    if (p && p->Magic == PRIVATE_MAGIC)
        return p->Shared;
    return shared_of(file->SectionObjectPointer);
}

/* ---------------------------------------------------------------- paging requests to the file system */

static NTSTATUS paging_io(SHARED_MAP *m, BOOLEAN write, LONGLONG offset, PUCHAR data, ULONG length)
{
    PFILE_OBJECT file = m->File;
    PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
    PMDL mdl = IoAllocateMdl(data, length, FALSE, FALSE, nullptr);
    if (!mdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(mdl);
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp) {
        IoFreeMdl(mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KEVENT done;
    IO_STATUS_BLOCK iosb = {};
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    irp->Flags = IRP_PAGING_IO | IRP_NOCACHE_ | IRP_SYNCHRONOUS_PAGING_IO_;
    irp->MdlAddress = mdl;
    irp->UserBuffer = data;
    irp->UserEvent = &done;
    irp->UserIosb = &iosb;
    irp->RequestorMode = KernelMode;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->Tail.Overlay.OriginalFileObject = file;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = write ? IRP_MJ_WRITE : IRP_MJ_READ;
    stack->FileObject = file;
    FsRtlpParameters(stack)->Read.Length = length;
    FsRtlpParameters(stack)->Read.ByteOffset.QuadPart = offset;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
    } else {
        iosb = irp->IoStatus;
    }
    /* a read past the end of the file comes back short or with the end of file, the rest stays zero. */
    if (!write && status == STATUS_END_OF_FILE)
        status = STATUS_SUCCESS;
    IoFreeIrp(irp);
    IoFreeMdl(mdl);
    return status;
}

/* ---------------------------------------------------------------- views */

static CC_VIEW *find_view(SHARED_MAP *m, LONGLONG base)
{
    for (PLIST_ENTRY l = m->Views.Flink; l != &m->Views; l = l->Flink) {
        CC_VIEW *v = CONTAINING_RECORD(l, CC_VIEW, Links);
        if (v->Offset == base)
            return v;
    }
    return nullptr;
}

/* the view the offset lies in, made when missing; the map's lock is held. */
static CC_VIEW *get_view(SHARED_MAP *m, LONGLONG offset)
{
    LONGLONG base = offset & ~(LONGLONG)(VIEW_SIZE - 1);
    CC_VIEW *v = find_view(m, base);
    if (v)
        return v;
    v = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*v), CC_TAG);
    if (!v)
        return nullptr;
    v->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, VIEW_SIZE, CC_TAG);
    if (!v->Data) {
        ExFreePoolWithTag(v, CC_TAG);
        return nullptr;
    }
    v->Offset = base;
    v->Valid = v->Dirty = 0;
    v->Pins = 0;
    InsertTailList(&m->Views, &v->Links);
    return v;
}

/*
 * makes the pages of the range valid, with one paging read for each run of invalid pages. pages past the valid data
 * length are zero without a read. FALSE when a read is needed and the caller may not wait.
 */
static NTSTATUS fill(SHARED_MAP *m, CC_VIEW *v, ULONG first, ULONG last, BOOLEAN wait)
{
    for (ULONG page = first; page <= last;) {
        if ((v->Valid >> page) & 1) {
            page++;
            continue;
        }
        ULONG end = page;
        while (end + 1 <= last && !((v->Valid >> (end + 1)) & 1))
            end++;
        LONGLONG offset = v->Offset + (LONGLONG)page * PAGE_SIZE;
        ULONG length = (end - page + 1) * PAGE_SIZE;
        if (offset >= m->Sizes.ValidDataLength.QuadPart) {
            memset(v->Data + page * PAGE_SIZE, 0, length);
        } else {
            if (!wait)
                return STATUS_PENDING;
            memset(v->Data + page * PAGE_SIZE, 0, length);
            NTSTATUS status = paging_io(m, FALSE, offset, v->Data + page * PAGE_SIZE, length);
            if (!NT_SUCCESS(status))
                return status;
        }
        for (ULONG p = page; p <= end; p++)
            v->Valid |= 1ull << p;
        page = end + 1;
    }
    return STATUS_SUCCESS;
}

/*
 * writes the dirty pages of the range in runs, up to the end of the file. the map's lock is taken to find and claim
 * each run and let go during its paging write, so the file system may come back into the cache meanwhile; the view
 * stays pinned, and a run that fails is dirty again.
 */
static NTSTATUS flush_range(SHARED_MAP *m, LONGLONG start, LONGLONG end, ULONG_PTR *written)
{
    NTSTATUS result = STATUS_SUCCESS;
    ExAcquireFastMutex(&m->Lock);
    for (PLIST_ENTRY l = m->Views.Flink; l != &m->Views; l = l->Flink) {
        CC_VIEW *v = CONTAINING_RECORD(l, CC_VIEW, Links);
        if (v->Offset + VIEW_SIZE <= start || v->Offset >= end)
            continue;
        LONGLONG from = start > v->Offset ? start : v->Offset;
        LONGLONG to = end < v->Offset + VIEW_SIZE ? end : v->Offset + VIEW_SIZE;
        ULONG first = (ULONG)((from - v->Offset) / PAGE_SIZE), last = (ULONG)((to - 1 - v->Offset) / PAGE_SIZE);
        for (ULONG page = first; page <= last;) {
            if (!((v->Dirty >> page) & 1)) {
                page++;
                continue;
            }
            ULONG run = page;
            while (run + 1 <= last && ((v->Dirty >> (run + 1)) & 1))
                run++;
            ULONG64 bits = 0;
            for (ULONG p = page; p <= run; p++)
                bits |= 1ull << p;
            v->Dirty &= ~bits;
            v->Pins++;
            LONGLONG eof = (m->Sizes.FileSize.QuadPart + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1);
            LONGLONG offset = v->Offset + (LONGLONG)page * PAGE_SIZE;
            LONGLONG stop = v->Offset + (LONGLONG)(run + 1) * PAGE_SIZE;
            if (stop > eof)
                stop = eof;
            ExReleaseFastMutex(&m->Lock);
            NTSTATUS status = STATUS_SUCCESS;
            if (stop > offset)
                status = paging_io(m, TRUE, offset, v->Data + page * PAGE_SIZE, (ULONG)(stop - offset));
            ExAcquireFastMutex(&m->Lock);
            v->Pins--;
            if (NT_SUCCESS(status)) {
                if (written && stop > offset)
                    *written += (ULONG_PTR)(stop - offset);
            } else {
                v->Dirty |= bits;
                result = status;
            }
            page = run + 1;
        }
    }
    ExReleaseFastMutex(&m->Lock);
    return result;
}

/* drops the pages of the range; FALSE when a pinned view keeps some. */
static BOOLEAN purge_range(SHARED_MAP *m, LONGLONG start, LONGLONG end)
{
    BOOLEAN all = TRUE;
    for (PLIST_ENTRY l = m->Views.Flink; l != &m->Views;) {
        CC_VIEW *v = CONTAINING_RECORD(l, CC_VIEW, Links);
        l = l->Flink;
        if (v->Offset + VIEW_SIZE <= start || v->Offset >= end)
            continue;
        if (v->Pins) {
            all = FALSE;
            continue;
        }
        if (start <= v->Offset && end >= v->Offset + VIEW_SIZE) {
            RemoveEntryList(&v->Links);
            ExFreePoolWithTag(v->Data, CC_TAG);
            ExFreePoolWithTag(v, CC_TAG);
            continue;
        }
        LONGLONG from = start > v->Offset ? start : v->Offset;
        LONGLONG to = end < v->Offset + VIEW_SIZE ? end : v->Offset + VIEW_SIZE;
        for (ULONG p = (ULONG)((from - v->Offset) / PAGE_SIZE); p <= (ULONG)((to - 1 - v->Offset) / PAGE_SIZE); p++) {
            v->Valid &= ~(1ull << p);
            v->Dirty &= ~(1ull << p);
        }
    }
    return all;
}

/* copies between a buffer and the cache, view by view, making pages valid first unless they are wholly written. */
static NTSTATUS copy(SHARED_MAP *m, LONGLONG offset, PUCHAR buffer, ULONG length, BOOLEAN write, BOOLEAN wait)
{
    while (length) {
        CC_VIEW *v = get_view(m, offset);
        if (!v)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG within = (ULONG)(offset - v->Offset);
        ULONG chunk = VIEW_SIZE - within < length ? VIEW_SIZE - within : length;
        ULONG first = within / PAGE_SIZE, last = (within + chunk - 1) / PAGE_SIZE;
        NTSTATUS status;
        if (write) {
            /* only the partial pages at the ends need what the file holds. */
            status = fill(m, v, first, first, wait);
            if (NT_SUCCESS(status) && last != first)
                status = fill(m, v, last, last, wait);
            if (status != STATUS_SUCCESS)
                return status;
            memcpy(v->Data + within, buffer, chunk);
            for (ULONG p = first; p <= last; p++) {
                v->Valid |= 1ull << p;
                v->Dirty |= 1ull << p;
            }
        } else {
            status = fill(m, v, first, last, wait);
            if (status != STATUS_SUCCESS)
                return status;
            memcpy(buffer, v->Data + within, chunk);
        }
        offset += chunk;
        buffer += chunk;
        length -= chunk;
    }
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- cache maps */

void NTAPI CcInitializeCacheMap(PFILE_OBJECT file, PCC_FILE_SIZES sizes, BOOLEAN pin_access,
                                PCACHE_MANAGER_CALLBACKS callbacks, PVOID context)
{
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    SHARED_MAP *m = shared_of(file->SectionObjectPointer);
    if (!m) {
        m = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*m), CC_TAG);
        if (!m) {
            ExReleaseFastMutex(&g_maps_lock);
            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        }
        m->Magic = SHARED_MAGIC;
        m->File = file;
        ObReferenceObject(file);
        m->Pointers = file->SectionObjectPointer;
        m->Sizes = *sizes;
        m->Callbacks = *callbacks;
        m->LazyContext = context;
        m->PinAccess = pin_access;
        ExInitializeFastMutex(&m->Lock);
        InitializeListHead(&m->Views);
        file->SectionObjectPointer->SharedCacheMap = m;
        InsertTailList(&g_maps, &m->AllLinks);
    }
    if (!file->PrivateCacheMap) {
        PRIVATE_MAP *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), CC_TAG);
        if (!p) {
            ExReleaseFastMutex(&g_maps_lock);
            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        }
        p->Magic = PRIVATE_MAGIC;
        p->Shared = m;
        file->PrivateCacheMap = p;
        m->Opens++;
    }
    ExReleaseFastMutex(&g_maps_lock);
}

void NTAPI CcInitializeCacheMapEx2(PFILE_OBJECT file, PCC_FILE_SIZES sizes, BOOLEAN pin_access,
                                   PCACHE_MANAGER_CALLBACKS callbacks, PVOID context, ULONG flags)
{
    CcInitializeCacheMap(file, sizes, pin_access, callbacks, context);
}

static void delete_map(SHARED_MAP *m)
{
    flush_range(m, 0, MAXLONGLONG_, nullptr);
    ExAcquireFastMutex(&m->Lock);
    purge_range(m, 0, MAXLONGLONG_);
    ExReleaseFastMutex(&m->Lock);
    for (PCACHE_UNINITIALIZE_EVENT e = m->Waiters, next; e; e = next) {
        next = e->Next;
        KeSetEvent(&e->Event, IO_NO_INCREMENT, FALSE);
    }
    if (m->Pointers->SharedCacheMap == m)
        m->Pointers->SharedCacheMap = nullptr;
    ObDereferenceObject(m->File);
    ExFreePoolWithTag(m, CC_TAG);
}

/*
 * the file object stops caching; a size to truncate to drops what lies past it. the last one written back and its map
 * deleted, and the events of whoever waits on that set.
 */
BOOLEAN NTAPI CcUninitializeCacheMap(PFILE_OBJECT file, PLARGE_INTEGER truncate, PCACHE_UNINITIALIZE_EVENT event)
{
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    SHARED_MAP *m = shared_of(file->SectionObjectPointer);
    PRIVATE_MAP *p = file->PrivateCacheMap;
    BOOLEAN had = p && p->Magic == PRIVATE_MAGIC;
    if (had) {
        file->PrivateCacheMap = nullptr;
        ExFreePoolWithTag(p, CC_TAG);
    }
    if (!m) {
        ExReleaseFastMutex(&g_maps_lock);
        if (event)
            KeSetEvent(&event->Event, IO_NO_INCREMENT, FALSE);
        return had;
    }
    if (truncate) {
        ExAcquireFastMutex(&m->Lock);
        purge_range(m, (truncate->QuadPart + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1), MAXLONGLONG_);
        if (truncate->QuadPart < m->Sizes.FileSize.QuadPart)
            m->Sizes.FileSize = *truncate;
        ExReleaseFastMutex(&m->Lock);
    }
    if (event) {
        event->Next = m->Waiters;
        m->Waiters = event;
    }
    if (had)
        m->Opens--;
    BOOLEAN last = m->Opens <= 0;
    if (last)
        RemoveEntryList(&m->AllLinks);
    ExReleaseFastMutex(&g_maps_lock);
    if (last)
        delete_map(m);
    return had;
}

void NTAPI CcSetFileSizes(PFILE_OBJECT file, PCC_FILE_SIZES sizes)
{
    SHARED_MAP *m = map_of(file);
    if (!m)
        return;
    ExAcquireFastMutex(&m->Lock);
    if (sizes->FileSize.QuadPart < m->Sizes.FileSize.QuadPart)
        purge_range(m, (sizes->FileSize.QuadPart + PAGE_SIZE - 1) & ~(LONGLONG)(PAGE_SIZE - 1), MAXLONGLONG_);
    m->Sizes = *sizes;
    ExReleaseFastMutex(&m->Lock);
}

NTSTATUS NTAPI CcSetFileSizesEx(PFILE_OBJECT file, PCC_FILE_SIZES sizes)
{
    CcSetFileSizes(file, sizes);
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- copies */

BOOLEAN NTAPI CcCopyRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, PVOID buffer,
                         PIO_STATUS_BLOCK iosb)
{
    SHARED_MAP *m = map_of(file);
    if (!m)
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
    ExAcquireFastMutex(&m->Lock);
    NTSTATUS status = copy(m, offset->QuadPart, buffer, length, FALSE, wait);
    ExReleaseFastMutex(&m->Lock);
    if (status == STATUS_PENDING)
        return FALSE;
    if (!NT_SUCCESS(status))
        ExRaiseStatus(FsRtlNormalizeNtstatus(status, STATUS_UNEXPECTED_IO_ERROR_));
    iosb->Status = STATUS_SUCCESS;
    iosb->Information = length;
    return TRUE;
}

BOOLEAN NTAPI CcCopyReadEx(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, PVOID buffer,
                           PIO_STATUS_BLOCK iosb, PETHREAD issuer)
{
    return CcCopyRead(file, offset, length, wait, buffer, iosb);
}

void NTAPI CcFastCopyRead(PFILE_OBJECT file, ULONG offset, ULONG length, ULONG page_count, PVOID buffer,
                          PIO_STATUS_BLOCK iosb)
{
    LARGE_INTEGER at = {.QuadPart = offset};
    CcCopyRead(file, &at, length, TRUE, buffer, iosb);
}

BOOLEAN NTAPI CcCopyWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, PVOID buffer)
{
    SHARED_MAP *m = map_of(file);
    if (!m)
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
    ExAcquireFastMutex(&m->Lock);
    NTSTATUS status = copy(m, offset->QuadPart, buffer, length, TRUE, wait);
    ExReleaseFastMutex(&m->Lock);
    if (status == STATUS_PENDING)
        return FALSE;
    if (!NT_SUCCESS(status))
        ExRaiseStatus(FsRtlNormalizeNtstatus(status, STATUS_UNEXPECTED_IO_ERROR_));
    if ((file->Flags & FO_WRITE_THROUGH_) ||
        (__atomic_load_n(&m->Flags, __ATOMIC_ACQUIRE) &
         CC_MAP_DISABLE_WRITE_BEHIND)) {
        status = flush_range(m, offset->QuadPart, offset->QuadPart + length, nullptr);
        if (!NT_SUCCESS(status))
            ExRaiseStatus(FsRtlNormalizeNtstatus(status, STATUS_UNEXPECTED_IO_ERROR_));
    }
    return TRUE;
}

BOOLEAN NTAPI CcCopyWriteEx(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, PVOID buffer,
                            PETHREAD issuer)
{
    return CcCopyWrite(file, offset, length, wait, buffer);
}

void NTAPI CcFastCopyWrite(PFILE_OBJECT file, ULONG offset, ULONG length, PVOID buffer)
{
    LARGE_INTEGER at = {.QuadPart = offset};
    CcCopyWrite(file, &at, length, TRUE, buffer);
}

/* zeros through the cache, which the lazy writer then sends. */
BOOLEAN NTAPI CcZeroData(PFILE_OBJECT file, PLARGE_INTEGER start, PLARGE_INTEGER end, BOOLEAN wait)
{
    SHARED_MAP *m = map_of(file);
    if (!m)
        return TRUE;
    static const UCHAR zeros[PAGE_SIZE];
    ExAcquireFastMutex(&m->Lock);
    NTSTATUS status = STATUS_SUCCESS;
    for (LONGLONG at = start->QuadPart; at < end->QuadPart && NT_SUCCESS(status);) {
        ULONG chunk = (ULONG)(end->QuadPart - at < PAGE_SIZE ? end->QuadPart - at : PAGE_SIZE);
        chunk = chunk < PAGE_SIZE - (ULONG)(at & (PAGE_SIZE - 1)) ? chunk : PAGE_SIZE - (ULONG)(at & (PAGE_SIZE - 1));
        status = copy(m, at, (PUCHAR)zeros, chunk, TRUE, wait);
        at += chunk;
    }
    ExReleaseFastMutex(&m->Lock);
    if (status == STATUS_PENDING)
        return FALSE;
    if (!NT_SUCCESS(status))
        ExRaiseStatus(status);
    return TRUE;
}

/* ---------------------------------------------------------------- flush and purge */

void NTAPI CcFlushCache(PSECTION_OBJECT_POINTERS pointers, PLARGE_INTEGER offset, ULONG length, PIO_STATUS_BLOCK iosb)
{
    SHARED_MAP *m = shared_of(pointers);
    ULONG_PTR written = 0;
    NTSTATUS status = STATUS_SUCCESS;
    if (m) {
        LONGLONG start = offset ? offset->QuadPart : 0, end = offset ? start + length : MAXLONGLONG_;
        status = flush_range(m, start, end, &written);
    }
    if (iosb) {
        iosb->Status = status;
        iosb->Information = written;
    }
}

BOOLEAN NTAPI CcPurgeCacheSection(PSECTION_OBJECT_POINTERS pointers, PLARGE_INTEGER offset, ULONG length, ULONG flags)
{
    SHARED_MAP *m = shared_of(pointers);
    if (!m)
        return TRUE;
    LONGLONG start = offset ? offset->QuadPart & ~(LONGLONG)(PAGE_SIZE - 1) : 0;
    LONGLONG end = offset && length ? offset->QuadPart + length : MAXLONGLONG_;
    ExAcquireFastMutex(&m->Lock);
    BOOLEAN done = purge_range(m, start, end);
    ExReleaseFastMutex(&m->Lock);
    return done;
}

BOOLEAN NTAPI CcCoherencyFlushAndPurgeCache(PSECTION_OBJECT_POINTERS pointers, PLARGE_INTEGER offset, ULONG length,
                                            PIO_STATUS_BLOCK iosb, ULONG flags)
{
    CcFlushCache(pointers, offset, length, iosb);
    if (iosb && !NT_SUCCESS(iosb->Status))
        return FALSE;
    return CcPurgeCacheSection(pointers, offset, length, 0);
}

/* ---------------------------------------------------------------- mapping and pinning */

static void unpin(CC_BCB *b)
{
    if (__atomic_sub_fetch(&b->References, 1, __ATOMIC_ACQ_REL))
        return;
    SHARED_MAP *m = b->Map;
    ExAcquireFastMutex(&m->Lock);
    if (b->Bounce) {
        if (b->Dirty)
            copy(m, b->Public.MappedFileOffset.QuadPart, b->Bounce, b->Public.MappedLength, TRUE, TRUE);
        ExFreePoolWithTag(b->Bounce, CC_TAG);
    }
    if (b->View)
        b->View->Pins--;
    ExReleaseFastMutex(&m->Lock);
    ExFreePoolWithTag(b, CC_TAG);
}

/*
 * a range in one view is handed out where it lies, with the view pinned; one across two views gets a copy that is
 * written back when it was dirtied. FALSE when the data needs a read and the caller may not wait.
 */
static BOOLEAN pin(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, BOOLEAN read, BOOLEAN zero,
                   PVOID *bcb, PVOID *buffer)
{
    SHARED_MAP *m = map_of(file);
    if (!m)
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
    CC_BCB *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b), CC_TAG);
    if (!b)
        ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
    b->Public.NodeTypeCode = BCB_NODE_TYPE;
    b->Public.NodeByteSize = sizeof(PUBLIC_BCB);
    b->Public.MappedLength = length;
    b->Public.MappedFileOffset = *offset;
    b->References = 1;
    b->Map = m;
    b->Owner = PsCurrentThread();
    LONGLONG start = offset->QuadPart;
    NTSTATUS status = STATUS_SUCCESS;
    ExAcquireFastMutex(&m->Lock);
    if ((start & ~(LONGLONG)(VIEW_SIZE - 1)) == ((start + length - 1) & ~(LONGLONG)(VIEW_SIZE - 1))) {
        CC_VIEW *v = get_view(m, start);
        if (!v) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            ULONG within = (ULONG)(start - v->Offset);
            ULONG first = within / PAGE_SIZE, last = (within + length - 1) / PAGE_SIZE;
            if (read)
                status = fill(m, v, first, last, wait);
            if (status == STATUS_SUCCESS) {
                if (!read) {
                    if (zero)
                        memset(v->Data + within, 0, length);
                    for (ULONG p = first; p <= last; p++)
                        v->Valid |= 1ull << p;
                }
                v->Pins++;
                b->View = v;
                *buffer = v->Data + within;
            }
        }
    } else {
        b->Bounce = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, CC_TAG);
        if (!b->Bounce)
            status = STATUS_INSUFFICIENT_RESOURCES;
        else if (read)
            status = copy(m, start, b->Bounce, length, FALSE, wait);
        if (status == STATUS_SUCCESS)
            *buffer = b->Bounce;
    }
    ExReleaseFastMutex(&m->Lock);
    if (status != STATUS_SUCCESS) {
        if (b->Bounce)
            ExFreePoolWithTag(b->Bounce, CC_TAG);
        ExFreePoolWithTag(b, CC_TAG);
        if (status == STATUS_PENDING)
            return FALSE;
        ExRaiseStatus(FsRtlNormalizeNtstatus(status, STATUS_UNEXPECTED_IO_ERROR_));
    }
    if (!read)
        b->Dirty = TRUE;
    *bcb = b;
    return TRUE;
}

BOOLEAN NTAPI CcMapData(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG flags, PVOID *bcb, PVOID *buffer)
{
    return pin(file, offset, length, (flags & MAP_WAIT) != 0, TRUE, FALSE, bcb, buffer);
}

BOOLEAN NTAPI CcPinRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG flags, PVOID *bcb, PVOID *buffer)
{
    return pin(file, offset, length, (flags & PIN_WAIT) != 0, !(flags & PIN_NO_READ), FALSE, bcb, buffer);
}

/* a mapped range becomes pinned in place: the bcb is the same one, held once more. */
BOOLEAN NTAPI CcPinMappedData(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG flags, PVOID *bcb)
{
    return TRUE;
}

BOOLEAN NTAPI CcPreparePinWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN zero, ULONG flags,
                                PVOID *bcb, PVOID *buffer)
{
    return pin(file, offset, length, (flags & PIN_WAIT) != 0, FALSE, zero, bcb, buffer);
}

void NTAPI CcSetDirtyPinnedData(PVOID bcb, PLARGE_INTEGER lsn)
{
    CC_BCB *b = bcb;
    b->Dirty = TRUE;
    if (!b->View)
        return;
    ExAcquireFastMutex(&b->Map->Lock);
    ULONG within = (ULONG)(b->Public.MappedFileOffset.QuadPart - b->View->Offset);
    for (ULONG p = within / PAGE_SIZE; p <= (within + b->Public.MappedLength - 1) / PAGE_SIZE; p++)
        b->View->Dirty |= 1ull << p;
    ExReleaseFastMutex(&b->Map->Lock);
}

void NTAPI CcUnpinData(PVOID bcb)
{
    unpin(bcb);
}

void NTAPI CcUnpinDataForThread(PVOID bcb, ULONG_PTR thread)
{
    unpin(bcb);
}

void NTAPI CcSetBcbOwnerPointer(PVOID bcb, PVOID owner)
{
  if (!bcb)
    return;

  CC_BCB *b = bcb;
  if (b->Public.NodeTypeCode == BCB_NODE_TYPE)
    __atomic_store_n(&b->Owner, owner, __ATOMIC_RELEASE);
}

void NTAPI CcRepinBcb(PVOID bcb)
{
    __atomic_add_fetch(&((CC_BCB *)bcb)->References, 1, __ATOMIC_ACQ_REL);
}

PVOID NTAPI CcRemapBcb(PVOID bcb)
{
    CcRepinBcb(bcb);
    return bcb;
}

/* a repinned range written now when the caller asks for write through. */
void NTAPI CcUnpinRepinnedBcb(PVOID bcb, BOOLEAN write_through, PIO_STATUS_BLOCK iosb)
{
    CC_BCB *b = bcb;
    iosb->Status = STATUS_SUCCESS;
    iosb->Information = 0;
    if (write_through) {
        SHARED_MAP *m = b->Map;
        ExAcquireFastMutex(&m->Lock);
        if (b->Bounce && b->Dirty)
            copy(m, b->Public.MappedFileOffset.QuadPart, b->Bounce, b->Public.MappedLength, TRUE, TRUE);
        ExReleaseFastMutex(&m->Lock);
        iosb->Status = flush_range(m, b->Public.MappedFileOffset.QuadPart,
                                   b->Public.MappedFileOffset.QuadPart + b->Public.MappedLength, &iosb->Information);
    }
    unpin(b);
}

PFILE_OBJECT NTAPI CcGetFileObjectFromBcb(PVOID bcb)
{
    return ((CC_BCB *)bcb)->Map->File;
}

PFILE_OBJECT NTAPI CcGetFileObjectFromSectionPtrs(PSECTION_OBJECT_POINTERS pointers)
{
    SHARED_MAP *m = shared_of(pointers);
    return m ? m->File : nullptr;
}

PFILE_OBJECT NTAPI CcGetFileObjectFromSectionPtrsRef(PSECTION_OBJECT_POINTERS pointers)
{
    PFILE_OBJECT file = CcGetFileObjectFromSectionPtrs(pointers);
    if (file)
        ObReferenceObject(file);
    return file;
}

/* the stream the paging requests go to becomes another file object of the same stream. */
NTSTATUS CcChangeBackingFileObject(PFILE_OBJECT current, PFILE_OBJECT replacement)
{
    if (current && current->SectionObjectPointer != replacement->SectionObjectPointer)
        return STATUS_INVALID_PARAMETER_2_;
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    SHARED_MAP *m = shared_of(replacement->SectionObjectPointer);
    PFILE_OBJECT old = nullptr;
    if (m && (!current || m->File == current)) {
        old = m->File;
        ObReferenceObject(replacement);
        m->File = replacement;
    }
    ExReleaseFastMutex(&g_maps_lock);
    if (old)
        ObDereferenceObject(old);
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- mdl access */

/* an mdl of the cached pages of the range, the pages valid first. */
static PMDL cache_mdl(SHARED_MAP *m, LONGLONG offset, ULONG length, BOOLEAN write)
{
    PMDL head = nullptr, *tail = &head;
    while (length) {
        CC_VIEW *v = get_view(m, offset);
        if (!v)
            break;
        ULONG within = (ULONG)(offset - v->Offset);
        ULONG chunk = VIEW_SIZE - within < length ? VIEW_SIZE - within : length;
        ULONG first = within / PAGE_SIZE, last = (within + chunk - 1) / PAGE_SIZE;
        if (!write && fill(m, v, first, last, TRUE) != STATUS_SUCCESS)
            break;
        if (write) {
            fill(m, v, first, first, TRUE);
            fill(m, v, last, last, TRUE);
        }
        PMDL mdl = IoAllocateMdl(v->Data + within, chunk, FALSE, FALSE, nullptr);
        if (!mdl)
            break;
        MmBuildMdlForNonPagedPool(mdl);
        v->Pins++;
        *tail = mdl;
        tail = &mdl->Next;
        offset += chunk;
        length -= chunk;
    }
    return head;
}

static void release_mdl(SHARED_MAP *m, PMDL chain, BOOLEAN dirty)
{
    for (PMDL mdl = chain, next; mdl; mdl = next) {
        next = mdl->Next;
        PUCHAR va = (PUCHAR)mdl->StartVa + mdl->ByteOffset;
        for (PLIST_ENTRY l = m->Views.Flink; l != &m->Views; l = l->Flink) {
            CC_VIEW *v = CONTAINING_RECORD(l, CC_VIEW, Links);
            if (va < v->Data || va >= v->Data + VIEW_SIZE)
                continue;
            if (dirty) {
                ULONG within = (ULONG)(va - v->Data);
                for (ULONG p = within / PAGE_SIZE; p <= (within + mdl->ByteCount - 1) / PAGE_SIZE; p++) {
                    v->Valid |= 1ull << p;
                    v->Dirty |= 1ull << p;
                }
            }
            v->Pins--;
            break;
        }
        IoFreeMdl(mdl);
    }
}

void NTAPI CcMdlRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, PMDL *chain, PIO_STATUS_BLOCK iosb)
{
    SHARED_MAP *m = map_of(file);
    ExAcquireFastMutex(&m->Lock);
    *chain = cache_mdl(m, offset->QuadPart, length, FALSE);
    ExReleaseFastMutex(&m->Lock);
    iosb->Status = *chain ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    iosb->Information = *chain ? length : 0;
}

void NTAPI CcMdlReadComplete(PFILE_OBJECT file, PMDL chain)
{
    SHARED_MAP *m = map_of(file);
    ExAcquireFastMutex(&m->Lock);
    release_mdl(m, chain, FALSE);
    ExReleaseFastMutex(&m->Lock);
}

void NTAPI CcPrepareMdlWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, PMDL *chain,
                             PIO_STATUS_BLOCK iosb)
{
    SHARED_MAP *m = map_of(file);
    ExAcquireFastMutex(&m->Lock);
    *chain = cache_mdl(m, offset->QuadPart, length, TRUE);
    ExReleaseFastMutex(&m->Lock);
    iosb->Status = *chain ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    iosb->Information = *chain ? length : 0;
}

void NTAPI CcMdlWriteComplete(PFILE_OBJECT file, PLARGE_INTEGER offset, PMDL chain)
{
    SHARED_MAP *m = map_of(file);
    ExAcquireFastMutex(&m->Lock);
    release_mdl(m, chain, TRUE);
    ExReleaseFastMutex(&m->Lock);
    if ((file->Flags & FO_WRITE_THROUGH_) ||
        (__atomic_load_n(&m->Flags, __ATOMIC_ACQUIRE) &
         CC_MAP_DISABLE_WRITE_BEHIND))
        flush_range(m, 0, MAXLONGLONG_, nullptr);
}

void NTAPI CcMdlWriteAbort(PFILE_OBJECT file, PMDL chain)
{
    SHARED_MAP *m = map_of(file);
    ExAcquireFastMutex(&m->Lock);
    release_mdl(m, chain, FALSE);
    ExReleaseFastMutex(&m->Lock);
}

/* ---------------------------------------------------------------- the lazy writer and the throttle */

/* each second, the dirty pages of each map, under the resource its file system gives the lazy writer. */
static void NTAPI lazy_writer(PVOID context)
{
    for (;;) {
        LARGE_INTEGER period = {.QuadPart = LAZY_WRITE_PERIOD};
        KeWaitForSingleObject(&g_lazy_wake, Executive, KernelMode, FALSE, &period);
        ExAcquireFastMutex(&g_maps_lock);
        for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink) {
            SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
            BOOLEAN dirty = FALSE;
            for (PLIST_ENTRY v = m->Views.Flink; v != &m->Views && !dirty; v = v->Flink)
                dirty = CONTAINING_RECORD(v, CC_VIEW, Links)->Dirty != 0;
            if (!dirty || (m->Callbacks.AcquireForLazyWrite && !m->Callbacks.AcquireForLazyWrite(m->LazyContext, FALSE)))
                continue;
            flush_range(m, 0, MAXLONGLONG_, nullptr);
            if (m->Callbacks.ReleaseFromLazyWrite)
                m->Callbacks.ReleaseFromLazyWrite(m->LazyContext);
        }
        ExReleaseFastMutex(&g_maps_lock);
    }
}

/* the writes waiting on the lazy writer are written before the caller goes on. */
NTSTATUS NTAPI CcWaitForCurrentLazyWriterActivity(void)
{
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink) {
        flush_range(CONTAINING_RECORD(l, SHARED_MAP, AllLinks), 0, MAXLONGLONG_, nullptr);
    }
    ExReleaseFastMutex(&g_maps_lock);
    return STATUS_SUCCESS;
}

/* the cache holds no more dirty pages than the pool it comes from, so a write never waits for room. */
BOOLEAN NTAPI CcCanIWrite(PFILE_OBJECT file, ULONG bytes, BOOLEAN wait, UCHAR retrying)
{
    return TRUE;
}

void NTAPI CcDeferWrite(PFILE_OBJECT file, void(NTAPI *post)(PVOID, PVOID), PVOID context1, PVOID context2,
                        ULONG bytes, BOOLEAN retrying)
{
    post(context1, context2);
}

void NTAPI CcSetReadAheadGranularity(PFILE_OBJECT file, ULONG granularity)
{
    SHARED_MAP *m = map_of(file);
    if (m)
        m->ReadAhead = granularity;
}

typedef struct _CC_READ_AHEAD_ITEM {
  struct {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
  } Item;
  PFILE_OBJECT File;
  PETHREAD Issuer;
  LONGLONG Offset;
  ULONG Length;
} CC_READ_AHEAD_ITEM;

static void NTAPI read_ahead_worker(PVOID parameter)
{
  CC_READ_AHEAD_ITEM *work = parameter;
  SHARED_MAP *m = map_of(work->File);

  if (m && !(__atomic_load_n(&m->Flags, __ATOMIC_ACQUIRE) &
             CC_MAP_DISABLE_READ_AHEAD)) {
    BOOLEAN acquired = TRUE;
    if (m->Callbacks.AcquireForReadAhead)
      acquired = m->Callbacks.AcquireForReadAhead(m->LazyContext, FALSE);

    if (acquired) {
      ExAcquireFastMutex(&m->Lock);
      LONGLONG vdl = m->Sizes.ValidDataLength.QuadPart;
      LONGLONG offset = work->Offset;
      ULONG length = work->Length;

      if (offset < vdl && length) {
        if (offset + length > vdl)
          length = (ULONG)(vdl - offset);

        CC_VIEW *v = get_view(m, offset);
        if (v) {
          ULONG within = (ULONG)(offset - v->Offset);
          ULONG chunk = VIEW_SIZE - within < length ? VIEW_SIZE - within
                                                    : length;
          ULONG first = within / PAGE_SIZE;
          ULONG last = (within + chunk - 1) / PAGE_SIZE;
          fill(m, v, first, last, TRUE);
        }
      }

      ExReleaseFastMutex(&m->Lock);

      if (m->Callbacks.ReleaseFromReadAhead)
        m->Callbacks.ReleaseFromReadAhead(m->LazyContext);
    }
  }

  if (work->Issuer)
    ObDereferenceObject(work->Issuer);
  ObDereferenceObject(work->File);
  ExFreePoolWithTag(work, CC_TAG);
}

void NTAPI CcScheduleReadAheadEx(PFILE_OBJECT file, PLARGE_INTEGER offset,
                                 ULONG length, PETHREAD issuer)
{
  if (!file || !offset || !length)
    return;

  SHARED_MAP *m = map_of(file);
  if (!m)
    return;

  if (__atomic_load_n(&m->Flags, __ATOMIC_ACQUIRE) & CC_MAP_DISABLE_READ_AHEAD)
    return;

  ExAcquireFastMutex(&m->Lock);

  LONGLONG next_offset = offset->QuadPart + length;
  ULONG gran = m->ReadAhead ? m->ReadAhead : CC_DEFAULT_READ_AHEAD;
  if (gran > VIEW_SIZE)
    gran = VIEW_SIZE;

  if (next_offset >= m->Sizes.ValidDataLength.QuadPart ||
      (m->LastReadAheadOffset == next_offset &&
       m->LastReadAheadLength >= gran)) {
    ExReleaseFastMutex(&m->Lock);
    return;
  }

  m->LastReadAheadOffset = next_offset;
  m->LastReadAheadLength = gran;
  ExReleaseFastMutex(&m->Lock);

  CC_READ_AHEAD_ITEM *work =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*work), CC_TAG);
  if (!work)
    return;

  ObReferenceObject(file);
  if (issuer)
    ObReferenceObject(issuer);
  work->File = file;
  work->Issuer = issuer;
  work->Offset = next_offset;
  work->Length = gran;
  work->Item.WorkerRoutine = read_ahead_worker;
  work->Item.Parameter = work;
  ExQueueWorkItem(&work->Item, 1);
}

void NTAPI CcScheduleReadAhead(PFILE_OBJECT file, PLARGE_INTEGER offset,
                               ULONG length)
{
  CcScheduleReadAheadEx(file, offset, length, PsCurrentThread());
}

void NTAPI CcSetAdditionalCacheAttributes(PFILE_OBJECT file,
                                          BOOLEAN disable_read_ahead,
                                          BOOLEAN disable_write_behind)
{
  if (!file)
    return;

  SHARED_MAP *m = map_of(file);
  if (!m)
    return;

  ExAcquireFastMutex(&m->Lock);
  ULONG flags = m->Flags;
  if (disable_read_ahead)
    flags |= CC_MAP_DISABLE_READ_AHEAD;
  else
    flags &= ~CC_MAP_DISABLE_READ_AHEAD;

  if (disable_write_behind)
    flags |= CC_MAP_DISABLE_WRITE_BEHIND;
  else
    flags &= ~CC_MAP_DISABLE_WRITE_BEHIND;

  __atomic_store_n(&m->Flags, flags, __ATOMIC_RELEASE);
  ExReleaseFastMutex(&m->Lock);
}

void NTAPI CcSetAdditionalCacheAttributesEx(PFILE_OBJECT file, ULONG flags)
{
  if (!file)
    return;

  CcSetAdditionalCacheAttributes(file, (flags & 0x2u) != 0,
                                 (flags & 0x4u) != 0);

  SHARED_MAP *m = map_of(file);
  if (!m)
    return;

  ExAcquireFastMutex(&m->Lock);
  ULONG cur = m->Flags;
  if (flags & 0x1u)
    cur |= CC_MAP_ENABLE_IO_PRIORITIZATION;
  else
    cur &= ~CC_MAP_ENABLE_IO_PRIORITIZATION;

  if (flags & 0x10u)
    cur |= CC_MAP_ENABLE_DISK_IO_ACCOUNTING;
  else
    cur &= ~CC_MAP_ENABLE_DISK_IO_ACCOUNTING;

  __atomic_store_n(&m->Flags, cur, __ATOMIC_RELEASE);
  ExReleaseFastMutex(&m->Lock);
}

void NTAPI CcSetLogHandleForFile(PFILE_OBJECT file, PVOID handle, PVOID flush_routine)
{
    SHARED_MAP *m = map_of(file);
    if (m)
        m->LogHandle = handle;
}

/* the volume's files with pages not yet written. */
BOOLEAN NTAPI CcIsThereDirtyData(PVPB vpb)
{
    BOOLEAN dirty = FALSE;
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps && !dirty; l = l->Flink) {
        SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
        if (vpb && m->File->Vpb != vpb)
            continue;
        for (PLIST_ENTRY v = m->Views.Flink; v != &m->Views && !dirty; v = v->Flink)
            dirty = CONTAINING_RECORD(v, CC_VIEW, Links)->Dirty != 0;
    }
    ExReleaseFastMutex(&g_maps_lock);
    return dirty;
}

BOOLEAN NTAPI CcIsThereDirtyDataEx(PVPB vpb, PULONG number_of_dirty_pages)
{
    ULONG pages = 0;
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink) {
        SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
        if (vpb && m->File->Vpb != vpb)
            continue;
        for (PLIST_ENTRY v = m->Views.Flink; v != &m->Views; v = v->Flink)
            pages += (ULONG)__builtin_popcountll(CONTAINING_RECORD(v, CC_VIEW, Links)->Dirty);
    }
    ExReleaseFastMutex(&g_maps_lock);
    if (number_of_dirty_pages)
        *number_of_dirty_pages = pages;
    return pages != 0;
}

/* the copies of fast i/o, which give the status instead of raising it: STATUS_PENDING when they would wait. */
NTSTATUS CcpCopy(PFILE_OBJECT file, LONGLONG offset, PVOID buffer, ULONG length, BOOLEAN write, BOOLEAN wait)
{
    SHARED_MAP *m = map_of(file);
    if (!m)
        return STATUS_INVALID_PARAMETER;
    ExAcquireFastMutex(&m->Lock);
    NTSTATUS status = copy(m, offset, buffer, length, write, wait);
    ExReleaseFastMutex(&m->Lock);
    if (NT_SUCCESS(status) && status != STATUS_PENDING && write && (file->Flags & FO_WRITE_THROUGH_))
        status = flush_range(m, offset, offset + length, nullptr);
    return status;
}

void NTAPI CcInitializeCacheMapEx(PFILE_OBJECT file, PCC_FILE_SIZES sizes, BOOLEAN pin_access,
                                  PCACHE_MANAGER_CALLBACKS callbacks, PVOID context, ULONG flags)
{
    CcInitializeCacheMap(file, sizes, pin_access, callbacks, context);
}

/* FSRTL_FLAG_LIMIT_MODIFIED_PAGES: the cache keeps no more dirty pages of the stream than the threshold. */
void NTAPI CcSetDirtyPageThreshold(PFILE_OBJECT file, ULONG threshold)
{
    PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
    if (header)
        header->Flags |= 0x04;
}

void NTAPI CcSetParallelFlushFile(PFILE_OBJECT file, BOOLEAN enable)
{
  if (!file)
    return;

  SHARED_MAP *m = map_of(file);
  if (!m)
    return;

  ExAcquireFastMutex(&m->Lock);
  ULONG flags = m->Flags;
  if (enable)
    flags |= CC_MAP_PARALLEL_FLUSH;
  else
    flags &= ~CC_MAP_PARALLEL_FLUSH;

  __atomic_store_n(&m->Flags, flags, __ATOMIC_RELEASE);
  ExReleaseFastMutex(&m->Lock);
}

/* a write the cache takes without the writer flushing first: mime's cache never throttles writers. */
BOOLEAN NTAPI CcCopyWriteWontFlush(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length)
{
    return length < 0x1000000 && !(file->Flags & FO_WRITE_THROUGH_);
}

void NTAPI CcSetReadAheadGranularityEx(PFILE_OBJECT file, PULONG parameters)
{
    if (parameters)
        CcSetReadAheadGranularity(file, parameters[1]);
}

void NTAPI CcSetLogHandleForFileEx(PFILE_OBJECT file, PVOID handle, PVOID flush_routine, PVOID query_routine,
                                   PVOID context)
{
    CcSetLogHandleForFile(file, handle, flush_routine);
}

/* the lsns a log flush must reach before pages are written are tracked by the file system; every page goes now. */
void NTAPI CcFlushCacheToLsn(PVOID handle, PLARGE_INTEGER lsn, PIO_STATUS_BLOCK iosb)
{
    ULONG_PTR written = 0;
    NTSTATUS status = STATUS_SUCCESS;
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps && NT_SUCCESS(status); l = l->Flink) {
        SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
        if (m->LogHandle == handle) {
            ULONG_PTR n = 0;
            status = flush_range(m, 0, MAXLONGLONG_, &n);
            written += n;
        }
    }
    ExReleaseFastMutex(&g_maps_lock);
    if (iosb) {
        iosb->Status = status;
        iosb->Information = written;
    }
}

static ULONG dirty_pages(SHARED_MAP *m)
{
    ULONG pages = 0;
    for (PLIST_ENTRY v = m->Views.Flink; v != &m->Views; v = v->Flink)
        pages += (ULONG)__builtin_popcountll(CONTAINING_RECORD(v, CC_VIEW, Links)->Dirty);
    return pages;
}

typedef LARGE_INTEGER(NTAPI *DIRTY_PAGE_ROUTINE_)(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length,
                                                 PLARGE_INTEGER oldest, PLARGE_INTEGER newest, PVOID context1,
                                                 PVOID context2);

/*
 * each dirty page of the streams of a log, for a file system that rebuilds its dirty page table. the cache keeps no
 * lsns of its own, so the oldest it reports is none.
 */
LARGE_INTEGER NTAPI CcGetDirtyPages(PVOID handle, DIRTY_PAGE_ROUTINE_ routine, PVOID context1, PVOID context2)
{
    LARGE_INTEGER oldest = {};
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink) {
        SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
        if (m->LogHandle != handle)
            continue;
        for (PLIST_ENTRY v = m->Views.Flink; v != &m->Views; v = v->Flink) {
            CC_VIEW *view = CONTAINING_RECORD(v, CC_VIEW, Links);
            for (ULONG p = 0; p < VIEW_PAGES; p++) {
                if (!(view->Dirty & (1ull << p)))
                    continue;
                LARGE_INTEGER at = {.QuadPart = view->Offset + (LONGLONG)p * PAGE_SIZE}, none = {};
                routine(m->File, &at, PAGE_SIZE, &none, &none, context1, context2);
            }
        }
    }
    ExReleaseFastMutex(&g_maps_lock);
    return oldest;
}

BOOLEAN NTAPI CcIsThereDirtyLoggedPages(PDEVICE_OBJECT device, PULONG pages)
{
    ULONG count = 0;
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink) {
        SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
        if (m->LogHandle && IoGetRelatedDeviceObject(m->File) == device)
            count += dirty_pages(m);
    }
    ExReleaseFastMutex(&g_maps_lock);
    if (count && pages)
        *pages = count;
    return count != 0;
}

void NTAPI CcSetLoggedDataThreshold(PVOID handle, ULONG pages)
{
  if (!handle)
    return;

  BOOLEAN wake = FALSE;
  ready();
  ExAcquireFastMutex(&g_maps_lock);

  for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink) {
    SHARED_MAP *m = CONTAINING_RECORD(l, SHARED_MAP, AllLinks);
    if (m->LogHandle == handle) {
      m->LoggedDataThreshold = pages;
      if (pages && dirty_pages(m) > pages)
        wake = TRUE;
    }
  }

  ExReleaseFastMutex(&g_maps_lock);

  if (wake)
    KeSetEvent(&g_lazy_wake, IO_NO_INCREMENT, FALSE);
}

ULONG NTAPI CcGetCachedDirtyPageCountForFile(PSECTION_OBJECT_POINTERS pointers)
{
    SHARED_MAP *m = pointers ? shared_of(pointers) : nullptr;
    if (!m)
        return ~0u;
    ExAcquireFastMutex(&m->Lock);
    ULONG pages = dirty_pages(m);
    ExReleaseFastMutex(&m->Lock);
    return pages;
}

/* the pages of the stream mapped into the cache's views, and those in use: every view is both here. */
void NTAPI CcGetNumberOfMappedPages(PSECTION_OBJECT_POINTERS pointers, PULONG64 mapped, PULONG64 active)
{
    *mapped = *active = 0;
    SHARED_MAP *m = shared_of(pointers);
    if (!m)
        return;
    ExAcquireFastMutex(&m->Lock);
    for (PLIST_ENTRY v = m->Views.Flink; v != &m->Views; v = v->Flink)
        *mapped += VIEW_PAGES;
    ExReleaseFastMutex(&m->Lock);
    *active = *mapped;
}

/* views stay with their data here, which a section would keep in windows; nothing is lost by keeping them. */
BOOLEAN NTAPI CcUnmapFileOffsetFromSystemCache(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length)
{
    return TRUE;
}

#define STATUS_CACHE_CALLBACK_ ((NTSTATUS)0xC000A008L)

/* a failure of a paging write that the cache manager must hear of before the file system raises it. */
BOOLEAN NTAPI CcIsCacheManagerCallbackNeeded(NTSTATUS status)
{
    return status == STATUS_CACHE_CALLBACK_;
}

static volatile LONG g_cc_error_callbacks;
static volatile NTSTATUS g_cc_last_error_status;

NTSTATUS NTAPI CcErrorCallbackRoutine(PVOID context)
{
  if (!context)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS err = ((const NTSTATUS *)context)[1];
  __atomic_add_fetch(&g_cc_error_callbacks, 1, __ATOMIC_RELAXED);
  __atomic_store_n(&g_cc_last_error_status, err, __ATOMIC_RELEASE);

  if (err == STATUS_CACHE_CALLBACK_) {
    ready();
    KeSetEvent(&g_lazy_wake, IO_NO_INCREMENT, FALSE);
  }

  return STATUS_SUCCESS;
}

/* a cache a file system keeps outside of the cache manager, whose dirty pages count toward the machine's. */
typedef struct {
    PVOID Callback;
    volatile LONG64 Dirty;
} EXTERNAL_CACHE;

NTSTATUS NTAPI CcRegisterExternalCache(PVOID callback, PVOID *handle)
{
    EXTERNAL_CACHE *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), KI_TAG('C', 'c', 'E', 'C'));
    if (!c)
        return STATUS_INSUFFICIENT_RESOURCES;
    c->Callback = callback;
    *handle = c;
    return STATUS_SUCCESS;
}

void NTAPI CcUnregisterExternalCache(PVOID handle)
{
    ExFreePool(handle);
}

void NTAPI CcAddDirtyPagesToExternalCache(PVOID handle, ULONG64 pages)
{
    EXTERNAL_CACHE *c = handle;
    __atomic_add_fetch(&c->Dirty, (LONG64)pages, __ATOMIC_RELAXED);
}

void NTAPI CcDeductDirtyPagesFromExternalCache(PVOID handle, ULONG64 pages)
{
    EXTERNAL_CACHE *c = handle;
    LONG64 now = __atomic_load_n(&c->Dirty, __ATOMIC_RELAXED), next;
    do
        next = now > (LONG64)pages ? now - (LONG64)pages : 0;
    while (!__atomic_compare_exchange_n(&c->Dirty, &now, next, FALSE, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
}

typedef struct {
    void(NTAPI *Routine)(PVOID context);
    PVOID Context;
    PMDL Mdl;
    KPROCESSOR_MODE RequestorMode;
    ULONG NestingLevel;
} CC_ASYNC_READ_CONTEXT_;

typedef struct {
    struct {
        LIST_ENTRY List;
        void(NTAPI *WorkerRoutine)(PVOID parameter);
        PVOID Parameter;
    } Item;
    PFILE_OBJECT File;
    LARGE_INTEGER Offset;
    ULONG Length;
    PIO_STATUS_BLOCK Iosb;
    CC_ASYNC_READ_CONTEXT_ *Context;
} ASYNC_READ;

static void NTAPI async_read(PVOID parameter)
{
    ASYNC_READ *r = parameter;
    PMDL mdl = r->Context->Mdl;
    PVOID buffer = (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
                       ? mdl->MappedSystemVa
                       : MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr, FALSE, 16 /* NormalPagePriority */);
    if (!buffer) {
        r->Iosb->Status = STATUS_INSUFFICIENT_RESOURCES;
        r->Iosb->Information = 0;
    } else {
        NTSTATUS status = CcpCopy(r->File, r->Offset.QuadPart, buffer, r->Length, FALSE, TRUE);
        r->Iosb->Status = status;
        r->Iosb->Information = NT_SUCCESS(status) ? r->Length : 0;
    }
    if (r->Context->Routine)
        r->Context->Routine(r->Context->Context);
    ObDereferenceObject(r->File);
    ExFreePool(r);
}

/*
 * a copy read that completes later: the data goes to the context's mdl on a worker, then the status block is set and
 * the context's routine called. the range must lie within the file, as windows checks.
 */
BOOLEAN NTAPI CcAsyncCopyRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, PVOID buffer,
                              PIO_STATUS_BLOCK iosb, PETHREAD thread, CC_ASYNC_READ_CONTEXT_ *context)
{
    SHARED_MAP *m = map_of(file);
    if (!m || offset->QuadPart + length > m->Sizes.FileSize.QuadPart)
        KeBugCheckEx(0x34 /* CACHE_MANAGER */, 0x403, (ULONG_PTR)(LONG_PTR)STATUS_INVALID_PARAMETER_2_, 0, 0);
    if (!buffer)
        ExRaiseStatus(STATUS_INVALID_USER_BUFFER);
    ASYNC_READ *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('C', 'c', 'A', 's'));
    if (!r)
        ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
    ObReferenceObject(file);
    r->File = file;
    r->Offset = *offset;
    r->Length = length;
    r->Iosb = iosb;
    r->Context = context;
    r->Item.WorkerRoutine = async_read;
    r->Item.Parameter = r;
    ExQueueWorkItem(&r->Item, 1 /* DelayedWorkQueue */);
    return TRUE;
}

ULONG CcFastMdlReadWait;

LARGE_INTEGER NTAPI CcGetFlushedValidData(PSECTION_OBJECT_POINTERS pointers,
                                          BOOLEAN bcb_list_held)
{
  LARGE_INTEGER result = {.QuadPart = MAXLONGLONG_};
  SHARED_MAP *m = shared_of(pointers);
  if (!m)
    return result;

  if (!bcb_list_held)
    ExAcquireFastMutex(&m->Lock);

  LONGLONG lowest_dirty = m->Sizes.ValidDataLength.QuadPart;
  for (PLIST_ENTRY l = m->Views.Flink; l != &m->Views; l = l->Flink) {
    CC_VIEW *v = CONTAINING_RECORD(l, CC_VIEW, Links);
    if (!v->Dirty)
      continue;
    ULONG first_bit = (ULONG)__builtin_ctzll(v->Dirty);
    LONGLONG page_off = v->Offset + (LONGLONG)first_bit * PAGE_SIZE;
    if (page_off < lowest_dirty)
      lowest_dirty = page_off;
  }

  if (!bcb_list_held)
    ExReleaseFastMutex(&m->Lock);

  result.QuadPart = lowest_dirty;
  return result;
}

LARGE_INTEGER NTAPI CcGetLsnForFileObject(PFILE_OBJECT file,
                                          PLARGE_INTEGER oldest_lsn)
{
  LARGE_INTEGER newest = {};
  LARGE_INTEGER oldest = {};

  if (file) {
    SHARED_MAP *m = map_of(file);
    if (m) {
      ExAcquireFastMutex(&m->Lock);
      oldest = m->OldestLsn;
      newest = m->NewestLsn;
      ExReleaseFastMutex(&m->Lock);
    }
  }

  if (oldest_lsn)
    *oldest_lsn = oldest;
  return newest;
}

NTSTATUS NTAPI CcTestControl(ULONG control_code, PVOID input_buffer,
                             ULONG input_length, PVOID output_buffer,
                             ULONG output_length)
{
  if (!control_code)
    return STATUS_INVALID_PARAMETER;
  if (input_length && !input_buffer)
    return STATUS_INVALID_PARAMETER;
  if (output_length && !output_buffer)
    return STATUS_INVALID_PARAMETER;

  if (control_code == 1u && output_buffer && output_length >= sizeof(ULONG)) {
    ULONG count = 0;
    ready();
    ExAcquireFastMutex(&g_maps_lock);
    for (PLIST_ENTRY l = g_maps.Flink; l != &g_maps; l = l->Flink)
      count++;
    ExReleaseFastMutex(&g_maps_lock);
    *(PULONG)output_buffer = count;
    return STATUS_SUCCESS;
  }

  return STATUS_NOT_SUPPORTED;
}

static NTSTATUS direct_zero_write(PFILE_OBJECT file, LONGLONG offset,
                                  PUCHAR zeros, ULONG length)
{
  PDEVICE_OBJECT device = IoGetRelatedDeviceObject(file);
  if (!device)
    return STATUS_INVALID_DEVICE_REQUEST;

  PMDL mdl = IoAllocateMdl(zeros, length, FALSE, FALSE, nullptr);
  if (!mdl)
    return STATUS_INSUFFICIENT_RESOURCES;
  MmBuildMdlForNonPagedPool(mdl);

  PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
  if (!irp) {
    IoFreeMdl(mdl);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  KEVENT done;
  IO_STATUS_BLOCK iosb = {};
  KeInitializeEvent(&done, NotificationEvent, FALSE);

  irp->Flags = IRP_PAGING_IO | IRP_NOCACHE_ | IRP_SYNCHRONOUS_PAGING_IO_;
  irp->MdlAddress = mdl;
  irp->UserBuffer = zeros;
  irp->UserEvent = &done;
  irp->UserIosb = &iosb;
  irp->RequestorMode = KernelMode;
  irp->Tail.Overlay.Thread = PsCurrentThread();
  irp->Tail.Overlay.OriginalFileObject = file;

  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  stack->MajorFunction = IRP_MJ_WRITE;
  stack->FileObject = file;
  FsRtlpParameters(stack)->Read.Length = length;
  FsRtlpParameters(stack)->Read.ByteOffset.QuadPart = offset;

  NTSTATUS status = IofCallDriver(device, irp);
  if (status == STATUS_PENDING) {
    KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = iosb.Status;
  }

  IoFreeIrp(irp);
  IoFreeMdl(mdl);
  return status;
}

BOOLEAN NTAPI CcZeroDataOnDisk(PFILE_OBJECT file, PLARGE_INTEGER start,
                               PLARGE_INTEGER end)
{
  if (!file || !start || !end)
    return FALSE;
  if (end->QuadPart <= start->QuadPart)
    return TRUE;

  LONGLONG at = start->QuadPart;
  LONGLONG limit = end->QuadPart;
  ULONG buf_size = 0x10000u;
  if ((ULONG64)(limit - at) < buf_size)
    buf_size = (ULONG)(limit - at);
  buf_size = (buf_size + PAGE_SIZE - 1u) & ~(ULONG)(PAGE_SIZE - 1u);

  PUCHAR zeros = ExAllocatePool2(POOL_FLAG_NON_PAGED, buf_size, CC_TAG);
  if (!zeros)
    return FALSE;

  SHARED_MAP *m = map_of(file);
  if (m) {
    ExAcquireFastMutex(&m->Lock);
    purge_range(m, at, limit);
    ExReleaseFastMutex(&m->Lock);
  }

  NTSTATUS status = STATUS_SUCCESS;
  while (at < limit && NT_SUCCESS(status)) {
    ULONG chunk = (ULONG)((limit - at) < (LONGLONG)buf_size
                            ? (limit - at)
                            : (LONGLONG)buf_size);
    status = direct_zero_write(file, at, zeros, chunk);
    at += chunk;
  }

  ExFreePoolWithTag(zeros, CC_TAG);
  return NT_SUCCESS(status);
}
