#include "../ntos.h"

void FASTCALL KeAcquireInStackQueuedSpinLock(PKSPIN_LOCK lock, PKLOCK_QUEUE_HANDLE handle);
void FASTCALL KeReleaseInStackQueuedSpinLock(PKLOCK_QUEUE_HANDLE handle);

/*
 * executive resources and fast resources, as windows lays them out: 0x68 bytes either way, told apart by bit 0 of the
 * flag word at 0x1a, which only fast resources set. both keep their state under the spin lock inside them, and their
 * waiters each wait on an event of their own stack, in a ring the releasing thread walks to hand the resource over.
 */
#define RESOURCE_BUGCHECK 0x1C6
#define RESOURCE_NOT_OWNED 0xE3

#define RES_FAST 0x01
#define RES_DISABLE_BOOST 0x08
#define RES_FAST_ANY_APC 0x08 /* of a fast resource: may be taken inside a special kernel apc. */
#define RES_LEGACY 0x40       /* of a fast resource: the ERESOURCE routines take it too. */
#define RES_EXCLUSIVE 0x80

#define RESOURCE_OWNER_POINTER_IS_THREAD 0x1

typedef struct _OWNER_ENTRY {
    ULONG_PTR OwnerThread;
    ULONG TableSize; /* the count of an owner above three flag bits, the size of the table in its first entry. */
    ULONG Spare;
} OWNER_ENTRY, *POWNER_ENTRY;
MIME_STATIC_ASSERT(sizeof(OWNER_ENTRY) == 0x10, "OWNER_ENTRY");
MIME_STATIC_ASSERT(sizeof(ERESOURCE) == 0x68, "ERESOURCE");
MIME_STATIC_ASSERT(offsetof(ERESOURCE, Flag) == 0x1a, "ERESOURCE Flag");
MIME_STATIC_ASSERT(offsetof(ERESOURCE, OwnerEntry) == 0x30, "ERESOURCE OwnerEntry");
MIME_STATIC_ASSERT(offsetof(ERESOURCE, SpinLock) == 0x60, "ERESOURCE SpinLock");

#define OWNER_REFERENCED 0x2
#define OWNER_ONE 0x8

typedef struct _RES_WAITER {
    LIST_ENTRY Links;
    KEVENT Event;
    PKTHREAD Thread;
    ULONG Kind;
    struct _EX_FAST_OWNER_ENTRY *Entry;
} RES_WAITER;

/* the waiters are a ring without a head, the field of the resource points at the oldest. */
static void ring_push(PVOID *head, RES_WAITER *w)
{
    RES_WAITER *first = *head;
    if (!first) {
        w->Links.Flink = w->Links.Blink = &w->Links;
        *head = w;
        return;
    }
    w->Links.Flink = &first->Links;
    w->Links.Blink = first->Links.Blink;
    first->Links.Blink->Flink = &w->Links;
    first->Links.Blink = &w->Links;
}

static RES_WAITER *ring_pop(PVOID *head)
{
    RES_WAITER *first = *head;
    if (!first)
        return nullptr;
    if (first->Links.Flink == &first->Links) {
        *head = nullptr;
    } else {
        first->Links.Blink->Flink = first->Links.Flink;
        first->Links.Flink->Blink = first->Links.Blink;
        *head = CONTAINING_RECORD(first->Links.Flink, RES_WAITER, Links);
    }
    return first;
}

static void prepare_waiter(RES_WAITER *w, ULONG kind)
{
    KeInitializeEvent(&w->Event, NotificationEvent, FALSE);
    w->Thread = KiCurrentThread();
    w->Kind = kind;
    w->Entry = nullptr;
}

/* the thread that hands the resource over has done the bookkeeping of the waiter before it sets the event. */
static void wait_for_grant(RES_WAITER *w)
{
    KeWaitForSingleObject(&w->Event, WrResource, KernelMode, FALSE, nullptr);
}

/* ------------------------------------------------------------------ executive resources */

static volatile LONG g_resource_count;

ULONG ExQueryResourceCount(void)
{
    return (ULONG)__atomic_load_n(&g_resource_count, __ATOMIC_RELAXED);
}

static POWNER_ENTRY first_entry(PERESOURCE r)
{
    return (POWNER_ENTRY)r->OwnerEntry;
}

/* the table's first entry holds its size, the owners are the others. */
static ULONG table_size(PERESOURCE r)
{
    return r->OwnerTable ? ((POWNER_ENTRY)r->OwnerTable)[0].TableSize : 0;
}

static ULONG entry_count(POWNER_ENTRY e)
{
    return e->TableSize >> 3;
}

static POWNER_ENTRY find_owner(PERESOURCE r, ULONG_PTR owner)
{
    if (first_entry(r)->OwnerThread == owner)
        return first_entry(r);
    POWNER_ENTRY table = r->OwnerTable;
    for (ULONG i = 1; i < table_size(r); i++)
        if (table[i].OwnerThread == owner)
            return &table[i];
    return nullptr;
}

static POWNER_ENTRY find_free(PERESOURCE r)
{
    if (!first_entry(r)->OwnerThread)
        return first_entry(r);
    POWNER_ENTRY table = r->OwnerTable;
    for (ULONG i = 1; i < table_size(r); i++)
        if (!table[i].OwnerThread)
            return &table[i];
    return nullptr;
}

/* called and returns with the lock held, which it lets go meanwhile: the caller looks at the resource again. */
static BOOLEAN grow_table(PERESOURCE r, PKLOCK_QUEUE_HANDLE h)
{
    ULONG size = table_size(r) ? table_size(r) * 2 : 4;
    KeReleaseInStackQueuedSpinLock(h);
    POWNER_ENTRY table = ExAllocatePool2(POOL_FLAG_NON_PAGED, size * sizeof(OWNER_ENTRY), KI_TAG('R', 'e', 's', 'O'));
    KeAcquireInStackQueuedSpinLock(&r->SpinLock, h);
    if (!table)
        return FALSE;
    POWNER_ENTRY unused = table;
    if (table_size(r) < size) {
        if (r->OwnerTable)
            memcpy(table, r->OwnerTable, table_size(r) * sizeof(OWNER_ENTRY));
        table[0].OwnerThread = 0;
        table[0].TableSize = size;
        unused = r->OwnerTable;
        r->OwnerTable = table;
    }
    if (unused) {
        KeReleaseInStackQueuedSpinLock(h);
        ExFreePoolWithTag(unused, 0);
        KeAcquireInStackQueuedSpinLock(&r->SpinLock, h);
    }
    return TRUE;
}

static void take_entry(PERESOURCE r, POWNER_ENTRY e, ULONG_PTR owner)
{
    e->OwnerThread = owner;
    e->TableSize = (e->TableSize & 7) | OWNER_ONE;
    r->ActiveEntries++;
    r->ActiveCount = 1;
}

/* each is counted an owner now, and takes its entry once it runs, see register_shared. */
static void grant_shared_waiters(PERESOURCE r)
{
    RES_WAITER *w;
    while ((w = ring_pop((PVOID *)&r->SharedWaiters))) {
        r->NumberOfSharedWaiters--;
        r->ActiveEntries++;
        r->ActiveCount = 1;
        KeSetEvent(&w->Event, 0, FALSE);
    }
}

static void grant_exclusive_waiter(PERESOURCE r)
{
    RES_WAITER *w = ring_pop((PVOID *)&r->ExclusiveWaiters);
    r->NumberOfExclusiveWaiters--;
    r->Flag |= RES_EXCLUSIVE;
    take_entry(r, first_entry(r), (ULONG_PTR)w->Thread);
    KeSetEvent(&w->Event, 0, FALSE);
}

/*
 * one hold of the entry let go, under the lock. the last owner hands the resource on: the shared waiters first when it
 * was held exclusive, an exclusive waiter first when it was shared. a thread the entry kept a reference on is returned.
 */
static PVOID release_entry(PERESOURCE r, POWNER_ENTRY e)
{
    PVOID referenced = nullptr;
    e->TableSize -= OWNER_ONE;
    if (entry_count(e))
        return nullptr;
    if (e->TableSize & OWNER_REFERENCED)
        referenced = (PVOID)(e->OwnerThread & ~(ULONG_PTR)3);
    e->OwnerThread = 0;
    e->TableSize = 0;
    BOOLEAN exclusive = (r->Flag & RES_EXCLUSIVE) != 0;
    r->Flag &= ~RES_EXCLUSIVE;
    if (--r->ActiveEntries)
        return referenced;
    r->ActiveCount = 0;
    if (r->SharedWaiters && (exclusive || !r->ExclusiveWaiters))
        grant_shared_waiters(r);
    else if (r->ExclusiveWaiters)
        grant_exclusive_waiter(r);
    return referenced;
}

static void register_shared(PERESOURCE r, PKTHREAD self)
{
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&r->SpinLock, &h);
    for (;;) {
        POWNER_ENTRY e = find_owner(r, (ULONG_PTR)self);
        if (e) {
            e->TableSize += OWNER_ONE;
            r->ActiveEntries--;
            break;
        }
        e = find_free(r);
        if (e) {
            e->OwnerThread = (ULONG_PTR)self;
            e->TableSize = (e->TableSize & 7) | OWNER_ONE;
            break;
        }
        if (!grow_table(r, &h)) {
            KeReleaseInStackQueuedSpinLock(&h);
            LARGE_INTEGER delay = {.QuadPart = -10000};
            KeDelayExecutionThread(KernelMode, FALSE, &delay);
            KeAcquireInStackQueuedSpinLock(&r->SpinLock, &h);
        }
    }
    KeReleaseInStackQueuedSpinLock(&h);
}

enum { SHARED_NORMAL, SHARED_STARVE, SHARED_WAIT_EXCLUSIVE };

/*
 * a shared hold: granted beside other shared owners unless a thread waits for it exclusive, which starving ignores. an
 * owner is granted again, but for the waiting kind with an exclusive waiter, and the exclusive owner always is.
 */
static BOOLEAN acquire_shared(PERESOURCE r, BOOLEAN wait, ULONG mode)
{
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&r->SpinLock, &h);
    for (;;) {
        if (!r->ActiveEntries) {
            take_entry(r, first_entry(r), (ULONG_PTR)self);
            KeReleaseInStackQueuedSpinLock(&h);
            return TRUE;
        }
        if (r->Flag & RES_EXCLUSIVE) {
            if (first_entry(r)->OwnerThread == (ULONG_PTR)self) {
                first_entry(r)->TableSize += OWNER_ONE;
                KeReleaseInStackQueuedSpinLock(&h);
                return TRUE;
            }
            break;
        }
        BOOLEAN blocked = r->NumberOfExclusiveWaiters != 0;
        POWNER_ENTRY e = find_owner(r, (ULONG_PTR)self);
        if (e && !(mode == SHARED_WAIT_EXCLUSIVE && blocked)) {
            e->TableSize += OWNER_ONE;
            KeReleaseInStackQueuedSpinLock(&h);
            return TRUE;
        }
        if (e || (blocked && mode != SHARED_STARVE))
            break;
        e = find_free(r);
        if (e) {
            take_entry(r, e, (ULONG_PTR)self);
            KeReleaseInStackQueuedSpinLock(&h);
            return TRUE;
        }
        if (!grow_table(r, &h))
            break;
    }
    if (!wait) {
        KeReleaseInStackQueuedSpinLock(&h);
        return FALSE;
    }
    RES_WAITER w;
    prepare_waiter(&w, 0);
    r->ContentionCount++;
    r->NumberOfSharedWaiters++;
    ring_push((PVOID *)&r->SharedWaiters, &w);
    KeReleaseInStackQueuedSpinLock(&h);
    wait_for_grant(&w);
    register_shared(r, self);
    return TRUE;
}

static BOOLEAN acquire_exclusive(PERESOURCE r, BOOLEAN wait)
{
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&r->SpinLock, &h);
    if (!r->ActiveEntries) {
        r->Flag |= RES_EXCLUSIVE;
        take_entry(r, first_entry(r), (ULONG_PTR)self);
        KeReleaseInStackQueuedSpinLock(&h);
        return TRUE;
    }
    if ((r->Flag & RES_EXCLUSIVE) && first_entry(r)->OwnerThread == (ULONG_PTR)self) {
        first_entry(r)->TableSize += OWNER_ONE;
        KeReleaseInStackQueuedSpinLock(&h);
        return TRUE;
    }
    if (!wait) {
        KeReleaseInStackQueuedSpinLock(&h);
        return FALSE;
    }
    RES_WAITER w;
    prepare_waiter(&w, 0);
    r->ContentionCount++;
    r->NumberOfExclusiveWaiters++;
    ring_push((PVOID *)&r->ExclusiveWaiters, &w);
    KeReleaseInStackQueuedSpinLock(&h);
    wait_for_grant(&w);
    return TRUE;
}

static void release_for(PERESOURCE r, ULONG_PTR owner)
{
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&r->SpinLock, &h);
    POWNER_ENTRY e = (r->Flag & RES_EXCLUSIVE) ? first_entry(r) : find_owner(r, owner);
    if (!e || !owner || !r->ActiveEntries)
        KeBugCheckEx(RESOURCE_NOT_OWNED, (ULONG_PTR)r, owner, (ULONG_PTR)r->OwnerTable, 2);
    PVOID referenced = release_entry(r, e);
    KeReleaseInStackQueuedSpinLock(&h);
    if (referenced)
        ObfDereferenceObject(referenced);
}

/* the fast resources the ERESOURCE routines are handed, see the end of the file. */
BOOLEAN NTAPI ExAcquireFastResourceExclusive(PVOID resource, PVOID entry, BOOLEAN wait);
static BOOLEAN legacy_acquire_shared(PVOID resource, BOOLEAN wait, ULONG kind);
static void legacy_release(PVOID resource, ULONG_PTR owner);
static ULONG legacy_shared_count(PVOID resource);
static BOOLEAN legacy_is_exclusive(PVOID resource);
static void legacy_convert(PVOID resource);

static BOOLEAN is_fast(PERESOURCE r)
{
    if ((r->Flag & (RES_FAST | RES_LEGACY)) == RES_FAST)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0xF, (ULONG_PTR)r, 0, 0);
    return (r->Flag & RES_FAST) != 0;
}

static void not_fast(PERESOURCE r)
{
    if (r->Flag & RES_FAST)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0xE, (ULONG_PTR)r, 0, 0);
}

/*
 * windows links every resource into a list of the system, which a pool block freed with a live resource in it would
 * leave dangling. nothing here walks the list, so each resource is a list of its own and only counted.
 */
static void initialize(PERESOURCE r, ULONG timeout)
{
    memset(r, 0, sizeof(*r));
    r->SystemResourcesList.Flink = r->SystemResourcesList.Blink = &r->SystemResourcesList;
    /* the deadlock timeout windows keeps in the high half of Reserved2, in periods of four seconds. */
    ((PULONG)&r->Reserved2)[1] = timeout;
    __atomic_add_fetch(&g_resource_count, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI ExInitializeResourceLite(PERESOURCE resource)
{
    initialize(resource, ~0u);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExInitializeResourceLite2(PERESOURCE resource, ULONG timeout_ms)
{
    initialize(resource, timeout_ms == ~0u ? ~0u : (timeout_ms + 3999) / 4000);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExDeleteResourceLite(PERESOURCE resource)
{
    not_fast(resource);
    __atomic_sub_fetch(&g_resource_count, 1, __ATOMIC_RELAXED);
    if (resource->OwnerTable)
        ExFreePoolWithTag(resource->OwnerTable, 0);
    resource->OwnerTable = nullptr;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExReinitializeResourceLite(PERESOURCE resource)
{
    not_fast(resource);
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&resource->SpinLock, &h);
    ULONG size = table_size(resource) ? table_size(resource) : 1;
    for (ULONG i = 0; i < size; i++) {
        POWNER_ENTRY e = i ? &((POWNER_ENTRY)resource->OwnerTable)[i] : first_entry(resource);
        if (e->OwnerThread && (e->TableSize & OWNER_REFERENCED))
            ObDereferenceObjectDeferDelete((PVOID)(e->OwnerThread & ~(ULONG_PTR)3));
        e->OwnerThread = 0;
        e->TableSize = 0;
    }
    resource->ActiveCount = 0;
    resource->ActiveEntries = 0;
    resource->Flag &= ~RES_EXCLUSIVE;
    resource->ContentionCount = 0;
    resource->NumberOfSharedWaiters = 0;
    resource->NumberOfExclusiveWaiters = 0;
    resource->SharedWaiters = nullptr;
    resource->ExclusiveWaiters = nullptr;
    KeReleaseInStackQueuedSpinLock(&h);
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI ExAcquireResourceExclusiveLite(PERESOURCE resource, BOOLEAN wait)
{
    if (is_fast(resource))
        return ExAcquireFastResourceExclusive(resource, nullptr, wait);
    return acquire_exclusive(resource, wait);
}

BOOLEAN NTAPI ExTryToAcquireResourceExclusiveLite(PERESOURCE resource)
{
    return ExAcquireResourceExclusiveLite(resource, FALSE);
}

BOOLEAN NTAPI ExAcquireResourceSharedLite(PERESOURCE resource, BOOLEAN wait)
{
    if (is_fast(resource))
        return legacy_acquire_shared(resource, wait, SHARED_NORMAL);
    return acquire_shared(resource, wait, SHARED_NORMAL);
}

BOOLEAN NTAPI ExAcquireSharedStarveExclusive(PERESOURCE resource, BOOLEAN wait)
{
    if (is_fast(resource))
        return legacy_acquire_shared(resource, wait, SHARED_STARVE);
    return acquire_shared(resource, wait, SHARED_STARVE);
}

BOOLEAN NTAPI ExAcquireSharedWaitForExclusive(PERESOURCE resource, BOOLEAN wait)
{
    not_fast(resource);
    return acquire_shared(resource, wait, SHARED_WAIT_EXCLUSIVE);
}

void FASTCALL ExReleaseResourceLite(PERESOURCE resource)
{
    if (is_fast(resource))
        legacy_release(resource, (ULONG_PTR)KiCurrentThread());
    else
        release_for(resource, (ULONG_PTR)KiCurrentThread());
}

void NTAPI ExReleaseResourceForThreadLite(PERESOURCE resource, ULONG_PTR thread)
{
    if (is_fast(resource))
        legacy_release(resource, thread);
    else
        release_for(resource, thread);
}

/* the forms that enter a region return the win32 thread of the caller. */
static PVOID win32_thread(void)
{
    return KiCurrentThread()->Win32Thread;
}

PVOID NTAPI ExEnterCriticalRegionAndAcquireResourceExclusive(PERESOURCE resource)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(resource, TRUE);
    return win32_thread();
}

PVOID NTAPI ExEnterCriticalRegionAndAcquireResourceShared(PERESOURCE resource)
{
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(resource, TRUE);
    return win32_thread();
}

PVOID NTAPI ExEnterCriticalRegionAndAcquireSharedWaitForExclusive(PERESOURCE resource)
{
    KeEnterCriticalRegion();
    ExAcquireSharedWaitForExclusive(resource, TRUE);
    return win32_thread();
}

void FASTCALL ExReleaseResourceAndLeaveCriticalRegion(PERESOURCE resource)
{
    ExReleaseResourceLite(resource);
    KeLeaveCriticalRegion();
}

/* the priority region raises the i/o priority of the thread on windows, which nothing here schedules by. */
PVOID NTAPI ExEnterPriorityRegionAndAcquireResourceExclusive(PERESOURCE resource)
{
    return ExEnterCriticalRegionAndAcquireResourceExclusive(resource);
}

PVOID NTAPI ExEnterPriorityRegionAndAcquireResourceShared(PERESOURCE resource)
{
    return ExEnterCriticalRegionAndAcquireResourceShared(resource);
}

void FASTCALL ExReleaseResourceAndLeavePriorityRegion(PERESOURCE resource)
{
    ExReleaseResourceAndLeaveCriticalRegion(resource);
}

/* the exclusive owner keeps its entry as a shared one, and the shared waiters come in beside it. */
void NTAPI ExConvertExclusiveToSharedLite(PERESOURCE resource)
{
    if (is_fast(resource)) {
        legacy_convert(resource);
        return;
    }
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&resource->SpinLock, &h);
    if (resource->Flag & RES_EXCLUSIVE) {
        resource->Flag &= ~RES_EXCLUSIVE;
        grant_shared_waiters(resource);
    }
    KeReleaseInStackQueuedSpinLock(&h);
}

BOOLEAN NTAPI ExIsResourceAcquiredExclusiveLite(PERESOURCE resource)
{
    if (is_fast(resource))
        return legacy_is_exclusive(resource);
    return (resource->Flag & RES_EXCLUSIVE) && first_entry(resource)->OwnerThread == (ULONG_PTR)KiCurrentThread();
}

/* the holds of the caller, the exclusive ones too. */
ULONG NTAPI ExIsResourceAcquiredSharedLite(PERESOURCE resource)
{
    if (is_fast(resource))
        return legacy_shared_count(resource);
    if (!resource->ActiveEntries)
        return 0;
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&resource->SpinLock, &h);
    POWNER_ENTRY e = find_owner(resource, (ULONG_PTR)KiCurrentThread());
    ULONG count = e ? entry_count(e) : 0;
    KeReleaseInStackQueuedSpinLock(&h);
    return count;
}

ULONG NTAPI ExGetExclusiveWaiterCount(PERESOURCE resource)
{
    not_fast(resource);
    return resource->NumberOfExclusiveWaiters;
}

ULONG NTAPI ExGetSharedWaiterCount(PERESOURCE resource)
{
    not_fast(resource);
    return resource->NumberOfSharedWaiters;
}

void NTAPI ExDisableResourceBoostLite(PERESOURCE resource)
{
    not_fast(resource);
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&resource->SpinLock, &h);
    resource->Flag |= RES_DISABLE_BOOST;
    KeReleaseInStackQueuedSpinLock(&h);
}

/*
 * the owner of the calling thread's hold becomes the pointer, which ExReleaseResourceForThreadLite is handed later,
 * from any thread. a pointer that is a thread is referenced until then.
 */
void NTAPI ExSetResourceOwnerPointerEx(PERESOURCE resource, PVOID owner, ULONG flags)
{
    not_fast(resource);
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    KeAcquireInStackQueuedSpinLock(&resource->SpinLock, &h);
    POWNER_ENTRY e = (resource->Flag & RES_EXCLUSIVE) ? first_entry(resource) : find_owner(resource, (ULONG_PTR)self);
    if (!e || !resource->ActiveEntries)
        KeBugCheckEx(RESOURCE_NOT_OWNED, (ULONG_PTR)resource, (ULONG_PTR)self, (ULONG_PTR)resource->OwnerTable, 3);
    if (flags & RESOURCE_OWNER_POINTER_IS_THREAD) {
        if (((ULONG_PTR)owner & ~(ULONG_PTR)3) != (ULONG_PTR)self)
            KeBugCheckEx(0x132, (ULONG_PTR)resource, (ULONG_PTR)resource->OwnerTable, (ULONG_PTR)self,
                         (ULONG_PTR)owner);
        if (!(e->TableSize & OWNER_REFERENCED)) {
            ObfReferenceObject(self);
            e->TableSize |= OWNER_REFERENCED;
        }
    }
    e->OwnerThread = (ULONG_PTR)owner;
    KeReleaseInStackQueuedSpinLock(&h);
}

void NTAPI ExSetResourceOwnerPointer(PERESOURCE resource, PVOID owner)
{
    ExSetResourceOwnerPointerEx(resource, owner, 0);
}

/* ------------------------------------------------------------------ fast resources */

#define FAST_EXCLUSIVE 0x1
#define FAST_WAITING 0x2
#define FAST_SHARE 0x4

#define FAST_ENTRY_DISOWNED 0x1 /* in Thread. */
#define FAST_ENTRY_EMBEDDED 0x2 /* the entry inside the resource, which its exclusive owner holds. */
#define FAST_ENTRY_SHIM 0x40    /* from the pool, for an ERESOURCE routine that took the resource shared. */

#define FAST_ACQUIRE_EXCLUSIVE 0x1
#define FAST_ACQUIRE_SHARED 0x2
#define FAST_ACQUIRE_STARVE 0x4
#define FAST_ACQUIRE_WAIT 0x8

/* the entry a shared owner hands with each call, on its stack: windows' layout, the links aside. */
typedef struct _EX_FAST_OWNER_ENTRY {
    LIST_ENTRY Links; /* Flink: the next shared owner of the same resource. */
    ULONG_PTR Thread;
    struct _EX_FAST_RESOURCE *Resource;
    LONG Count;
    UCHAR AbIndex;
    UCHAR Flags;
    UCHAR Spare[2];
} EX_FAST_OWNER_ENTRY, *PEX_FAST_OWNER_ENTRY;
MIME_STATIC_ASSERT(sizeof(EX_FAST_OWNER_ENTRY) == 0x28, "EX_FAST_OWNER_ENTRY");

typedef struct _EX_FAST_RESOURCE {
    ULONG_PTR Lock; /* the exclusive bit, the waiting bit, the shared owners counted above them. */
    PEX_FAST_OWNER_ENTRY SharedOwners;
    PVOID Waiters;
    USHORT Spare18;
    USHORT Flags;
    ULONG Timeout;
    ULONG_PTR Spare20;
    ULONG_PTR CreatorBackTraceIndex;
    KSPIN_LOCK SpinLock;
    ULONG WaiterCount;
    ULONG Spare3C;
    EX_FAST_OWNER_ENTRY Exclusive;
} EX_FAST_RESOURCE, *PEX_FAST_RESOURCE;
MIME_STATIC_ASSERT(sizeof(EX_FAST_RESOURCE) == sizeof(ERESOURCE), "EX_FAST_RESOURCE");
MIME_STATIC_ASSERT(offsetof(EX_FAST_RESOURCE, Flags) == offsetof(ERESOURCE, Flag), "EX_FAST_RESOURCE Flags");
MIME_STATIC_ASSERT(offsetof(EX_FAST_RESOURCE, Exclusive.Thread) == 0x50, "EX_FAST_RESOURCE owner");
MIME_STATIC_ASSERT(offsetof(EX_FAST_RESOURCE, Exclusive.Count) == 0x60, "EX_FAST_RESOURCE count");

static void fast_check(PEX_FAST_RESOURCE r)
{
    if (!(r->Flags & RES_FAST))
        KeBugCheckEx(RESOURCE_BUGCHECK, 3, (ULONG_PTR)r, 0, 0);
}

static void fast_lock(PEX_FAST_RESOURCE r, PKLOCK_QUEUE_HANDLE h)
{
    KeAcquireInStackQueuedSpinLock(&r->SpinLock, h);
}

static void fast_unlock(PKLOCK_QUEUE_HANDLE h)
{
    KeReleaseInStackQueuedSpinLock(h);
}

static BOOLEAN fast_owned(PEX_FAST_RESOURCE r)
{
    return (r->Lock & FAST_EXCLUSIVE) || r->Lock >= FAST_SHARE;
}

static void fast_link(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e)
{
    e->Links.Flink = (PLIST_ENTRY)r->SharedOwners;
    r->SharedOwners = e;
}

static void fast_unlink(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e)
{
    for (PEX_FAST_OWNER_ENTRY *at = &r->SharedOwners; *at; at = (PEX_FAST_OWNER_ENTRY *)&(*at)->Links.Flink)
        if (*at == e) {
            *at = (PEX_FAST_OWNER_ENTRY)e->Links.Flink;
            e->Links.Flink = nullptr;
            return;
        }
}

static PEX_FAST_OWNER_ENTRY fast_find_shared(PEX_FAST_RESOURCE r, ULONG_PTR thread)
{
    for (PEX_FAST_OWNER_ENTRY e = r->SharedOwners; e; e = (PEX_FAST_OWNER_ENTRY)e->Links.Flink)
        if (e->Thread == thread)
            return e;
    return nullptr;
}

static void fast_grant_exclusive(PEX_FAST_RESOURCE r, PKTHREAD thread)
{
    r->Lock |= FAST_EXCLUSIVE;
    r->Exclusive.Thread = (ULONG_PTR)thread;
    r->Exclusive.Resource = r;
    r->Exclusive.Count = 1;
}

static void fast_grant_shared(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e, PKTHREAD thread)
{
    r->Lock += FAST_SHARE;
    e->Thread = (ULONG_PTR)thread;
    e->Resource = r;
    e->Count = 1;
    fast_link(r, e);
}

static void fast_pop_waiter(PEX_FAST_RESOURCE r)
{
    ring_pop(&r->Waiters);
    r->WaiterCount--;
    if (!r->Waiters)
        r->Lock &= ~(ULONG_PTR)FAST_WAITING;
}

/* the shared waiters in front come in while it is not held exclusive, a first exclusive one once nobody holds it. */
static void fast_wake(PEX_FAST_RESOURCE r)
{
    RES_WAITER *w;
    while ((w = r->Waiters)) {
        if (w->Kind & FAST_ACQUIRE_EXCLUSIVE) {
            if (fast_owned(r))
                return;
            fast_pop_waiter(r);
            fast_grant_exclusive(r, w->Thread);
            KeSetEvent(&w->Event, 0, FALSE);
            return;
        }
        if (r->Lock & FAST_EXCLUSIVE)
            return;
        fast_pop_waiter(r);
        fast_grant_shared(r, w->Entry, w->Thread);
        KeSetEvent(&w->Event, 0, FALSE);
    }
}

/*
 * the exclusive owner is granted any kind again, on its exclusive hold. a shared hold waits behind the waiters, unless
 * it starves them, and an entry that holds the resource already counts one more.
 */
static BOOLEAN fast_acquire(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e, ULONG flags)
{
    fast_check(r);
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    if ((r->Lock & FAST_EXCLUSIVE) && r->Exclusive.Thread == (ULONG_PTR)self) {
        r->Exclusive.Count++;
        fast_unlock(&h);
        return TRUE;
    }
    if (flags & FAST_ACQUIRE_EXCLUSIVE) {
        if (!fast_owned(r) && !r->Waiters) {
            fast_grant_exclusive(r, self);
            fast_unlock(&h);
            return TRUE;
        }
    } else {
        if (e->Thread != (ULONG_PTR)self)
            KeBugCheckEx(RESOURCE_BUGCHECK, 9, (ULONG_PTR)e, e->Thread & ~(ULONG_PTR)FAST_ENTRY_DISOWNED, 0);
        if (e->Count && e->Resource == r) {
            e->Count++;
            fast_unlock(&h);
            return TRUE;
        }
        if (!(r->Lock & FAST_EXCLUSIVE) && (!r->Waiters || (flags & FAST_ACQUIRE_STARVE))) {
            fast_grant_shared(r, e, self);
            fast_unlock(&h);
            return TRUE;
        }
    }
    if (!(flags & FAST_ACQUIRE_WAIT)) {
        fast_unlock(&h);
        return FALSE;
    }
    RES_WAITER w;
    prepare_waiter(&w, flags);
    w.Entry = e;
    ring_push(&r->Waiters, &w);
    r->WaiterCount++;
    r->Lock |= FAST_WAITING;
    fast_unlock(&h);
    wait_for_grant(&w);
    return TRUE;
}

/* one hold let go under the lock, the exclusive one when the resource is held so. */
static void fast_release(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e)
{
    if (r->Lock & FAST_EXCLUSIVE) {
        if (--r->Exclusive.Count)
            return;
        r->Exclusive.Thread = 0;
        r->Lock &= ~(ULONG_PTR)FAST_EXCLUSIVE;
    } else {
        if (!e || e->Resource != r || e->Count <= 0)
            KeBugCheckEx(RESOURCE_BUGCHECK, 0xC, (ULONG_PTR)r, (ULONG_PTR)e, e ? (ULONG_PTR)e->Resource : 0);
        if (--e->Count)
            return;
        fast_unlink(r, e);
        e->Resource = nullptr;
        r->Lock -= FAST_SHARE;
    }
    fast_wake(r);
}

static void fast_release_checked(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e)
{
    fast_check(r);
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    PEX_FAST_OWNER_ENTRY owner = (r->Lock & FAST_EXCLUSIVE) ? &r->Exclusive : e;
    if (!owner || owner->Thread != (ULONG_PTR)self)
        KeBugCheckEx(RESOURCE_BUGCHECK, 9, (ULONG_PTR)owner, owner ? owner->Thread : 0, 0);
    fast_release(r, e);
    fast_unlock(&h);
}

/* flag 1 lets the ERESOURCE routines take it too, flag 8 a special kernel apc. */
static void fast_initialize(PEX_FAST_RESOURCE r, ULONG flags, ULONG timeout_ms)
{
    if (flags & ~9u)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0x10, (ULONG_PTR)r, flags, 0);
    memset(r, 0, sizeof(*r));
    r->Exclusive.Flags = FAST_ENTRY_EMBEDDED;
    r->Flags = RES_FAST;
    if (flags & 1)
        r->Flags |= RES_LEGACY;
    if (flags & 8)
        r->Flags |= RES_FAST_ANY_APC;
    r->Timeout = timeout_ms == ~0u ? ~0u : (timeout_ms + 3999) / 4000;
}

void NTAPI ExInitializeFastResource2(PVOID resource, ULONG flags, ULONG timeout_ms)
{
    fast_initialize(resource, flags, timeout_ms);
}

void NTAPI ExInitializeFastResource(PVOID resource, ULONG flags)
{
    fast_initialize(resource, flags, ~0u);
}

/* initialized and already held by the caller: exclusive with flag 2, shared through the entry with flag 4. */
void NTAPI ExInitializeFastResourceAcquired(PVOID resource, ULONG flags, PVOID entry)
{
    PEX_FAST_RESOURCE r = resource;
    fast_initialize(r, flags & ~6u, ~0u);
    if (flags & 2)
        fast_grant_exclusive(r, KiCurrentThread());
    else if (flags & 4)
        fast_grant_shared(r, entry, KiCurrentThread());
}

void NTAPI ExInitializeFastOwnerEntry(PVOID entry)
{
    PEX_FAST_OWNER_ENTRY e = entry;
    memset(e, 0, sizeof(*e));
    e->Thread = (ULONG_PTR)KiCurrentThread();
}

void NTAPI ExDeleteFastResource(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    if (fast_owned(r))
        KeBugCheckEx(RESOURCE_BUGCHECK, 4, (ULONG_PTR)r, 0, 0);
    r->Flags &= ~(RES_FAST | RES_LEGACY);
}

void NTAPI ExReinitializeFastResource(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    if (fast_owned(r))
        KeBugCheckEx(RESOURCE_BUGCHECK, 4, (ULONG_PTR)r, 0, 0);
    USHORT flags = r->Flags & (RES_FAST | RES_FAST_ANY_APC | RES_LEGACY);
    ULONG timeout = r->Timeout;
    memset(r, 0, sizeof(*r));
    r->Exclusive.Flags = FAST_ENTRY_EMBEDDED;
    r->Flags = flags;
    r->Timeout = timeout;
}

BOOLEAN NTAPI ExAcquireFastResourceExclusive(PVOID resource, PVOID entry, BOOLEAN wait)
{
    return fast_acquire(resource, entry, FAST_ACQUIRE_EXCLUSIVE | (wait ? FAST_ACQUIRE_WAIT : 0));
}

BOOLEAN NTAPI ExAcquireFastResourceShared(PVOID resource, PVOID entry, BOOLEAN wait)
{
    return fast_acquire(resource, entry, FAST_ACQUIRE_SHARED | (wait ? FAST_ACQUIRE_WAIT : 0));
}

BOOLEAN NTAPI ExAcquireFastResourceSharedStarveExclusive(PVOID resource, PVOID entry, BOOLEAN wait)
{
    return fast_acquire(resource, entry, FAST_ACQUIRE_STARVE | (wait ? FAST_ACQUIRE_WAIT : 0));
}

BOOLEAN NTAPI ExAcquireFastResourceWithFlags(PVOID resource, PVOID entry, ULONG flags)
{
    if (!(flags & (FAST_ACQUIRE_EXCLUSIVE | FAST_ACQUIRE_SHARED | FAST_ACQUIRE_STARVE)))
        return FALSE;
    return fast_acquire(resource, entry, flags & 0xF);
}

void NTAPI ExReleaseFastResource(PVOID resource, PVOID entry)
{
    fast_release_checked(resource, entry);
}

void NTAPI ExReleaseFastResourceExclusive(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    if (!(r->Lock & FAST_EXCLUSIVE))
        KeBugCheckEx(RESOURCE_BUGCHECK, 0xB, (ULONG_PTR)&r->Exclusive, 1, 0);
    fast_release_checked(r, &r->Exclusive);
}

void NTAPI ExReleaseFastResourceShared(PVOID resource, PVOID entry)
{
    fast_release_checked(resource, entry);
}

/* the hold is no longer the thread's: any thread lets it go later, with ExReleaseDisownedFastResource. */
void NTAPI ExDisownFastResource(PVOID resource, PVOID entry)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    PEX_FAST_OWNER_ENTRY e = (r->Lock & FAST_EXCLUSIVE) ? &r->Exclusive : entry;
    if (!e || e->Thread != (ULONG_PTR)self)
        KeBugCheckEx(RESOURCE_BUGCHECK, 9, (ULONG_PTR)e, e ? e->Thread : 0, 0);
    if (e->Count > 1)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0x12, (ULONG_PTR)r, 0, 0);
    e->Thread |= FAST_ENTRY_DISOWNED;
    fast_unlock(&h);
    ObfReferenceObject(self);
}

static void release_disowned(PEX_FAST_RESOURCE r, PEX_FAST_OWNER_ENTRY e)
{
    fast_check(r);
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    if (r->Lock & FAST_EXCLUSIVE)
        e = &r->Exclusive;
    if (!e || !(e->Thread & FAST_ENTRY_DISOWNED))
        KeBugCheckEx(RESOURCE_BUGCHECK, 0xD, (ULONG_PTR)e, 0, 0);
    PVOID thread = (PVOID)(e->Thread & ~(ULONG_PTR)FAST_ENTRY_DISOWNED);
    fast_release(r, e);
    fast_unlock(&h);
    ObfDereferenceObject(thread);
}

void NTAPI ExReleaseDisownedFastResource(PVOID resource, PVOID entry)
{
    release_disowned(resource, entry);
}

void NTAPI ExReleaseDisownedFastResourceExclusive(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    release_disowned(r, &r->Exclusive);
}

void NTAPI ExReleaseDisownedFastResourceShared(PVOID resource, PVOID entry)
{
    release_disowned(resource, entry);
}

/* the shared hold of one entry moves to another, disowned with flag 1. an exclusive hold is only disowned. */
void NTAPI ExMoveFastResourceOwnershipWithFlags(PVOID resource, PVOID from, PVOID to, ULONG flags)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    if (r->Lock & FAST_EXCLUSIVE) {
        if (flags & 1)
            ExDisownFastResource(r, nullptr);
        return;
    }
    PEX_FAST_OWNER_ENTRY a = from, b = to;
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    if (a->Resource != r || a->Count <= 0)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0xC, (ULONG_PTR)r, (ULONG_PTR)a, (ULONG_PTR)a->Resource);
    fast_unlink(r, a);
    b->Resource = r;
    b->Count = a->Count;
    b->Thread = a->Thread;
    fast_link(r, b);
    a->Resource = nullptr;
    a->Count = 0;
    if (flags & 1)
        b->Thread |= FAST_ENTRY_DISOWNED;
    fast_unlock(&h);
    if (flags & 1)
        ObfReferenceObject(KiCurrentThread());
}

void NTAPI ExConvertFastResourceExclusiveToShared(PVOID resource, PVOID entry)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    PKTHREAD self = KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    if (!(r->Lock & FAST_EXCLUSIVE) || r->Exclusive.Thread != (ULONG_PTR)self)
        KeBugCheckEx(RESOURCE_BUGCHECK, 9, (ULONG_PTR)&r->Exclusive, r->Exclusive.Thread, 0);
    if (r->Exclusive.Count > 1)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0x13, (ULONG_PTR)r, 0, 0);
    r->Exclusive.Thread = 0;
    r->Exclusive.Count = 0;
    r->Lock &= ~(ULONG_PTR)FAST_EXCLUSIVE;
    fast_grant_shared(r, entry, self);
    fast_wake(r);
    fast_unlock(&h);
}

/* only the one shared owner with nobody waiting becomes the exclusive one. */
BOOLEAN NTAPI ExTryToConvertFastResourceSharedToExclusive(PVOID resource, PVOID entry)
{
    PEX_FAST_RESOURCE r = resource;
    PEX_FAST_OWNER_ENTRY e = entry;
    fast_check(r);
    PKTHREAD self = KiCurrentThread();
    if (e->Thread != (ULONG_PTR)self)
        KeBugCheckEx(RESOURCE_BUGCHECK, 9, (ULONG_PTR)e, e->Thread & ~(ULONG_PTR)FAST_ENTRY_DISOWNED, 0);
    if (e->Count > 1)
        KeBugCheckEx(RESOURCE_BUGCHECK, 0x13, (ULONG_PTR)r, 0, 0);
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    BOOLEAN converted = FALSE;
    if (r->Lock & FAST_EXCLUSIVE) {
        converted = r->Exclusive.Thread == (ULONG_PTR)self;
    } else if (r->Lock == FAST_SHARE && e->Resource == r) {
        fast_unlink(r, e);
        r->Lock = 0;
        fast_grant_exclusive(r, self);
        converted = TRUE;
    }
    if (converted) {
        e->Count = 0;
        e->Resource = nullptr;
    }
    fast_unlock(&h);
    return converted;
}

BOOLEAN NTAPI ExIsFastResourceHeldExclusive(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    return r->Exclusive.Thread == (ULONG_PTR)KiCurrentThread();
}

BOOLEAN NTAPI ExIsFastResourceHeld(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    if (!fast_owned(r))
        return FALSE;
    ULONG_PTR self = (ULONG_PTR)KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    BOOLEAN held = ((r->Lock & FAST_EXCLUSIVE) && r->Exclusive.Thread == self) || fast_find_shared(r, self);
    fast_unlock(&h);
    return held;
}

BOOLEAN NTAPI ExIsFastResourceContended(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    fast_check(r);
    return r->WaiterCount != 0 || r->Waiters != nullptr;
}

/*
 * a fast resource made with flag 1 is handed to the ERESOURCE routines too. a shared hold they take has an owner entry
 * from the pool, which the release by the same owner finds among the resource's shared owners.
 */
static BOOLEAN legacy_acquire_shared(PVOID resource, BOOLEAN wait, ULONG kind)
{
    PEX_FAST_RESOURCE r = resource;
    ULONG_PTR self = (ULONG_PTR)KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    PEX_FAST_OWNER_ENTRY e =
        (r->Lock & FAST_EXCLUSIVE) && r->Exclusive.Thread == self ? &r->Exclusive : fast_find_shared(r, self);
    if (e) {
        e->Count++;
        fast_unlock(&h);
        return TRUE;
    }
    fast_unlock(&h);
    e = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_RAISE_ON_FAILURE, sizeof(*e), KI_TAG('R', 'e', 's', 'L'));
    ExInitializeFastOwnerEntry(e);
    e->Flags = FAST_ENTRY_SHIM;
    ULONG flags = (kind == SHARED_STARVE ? FAST_ACQUIRE_STARVE : FAST_ACQUIRE_SHARED) | (wait ? FAST_ACQUIRE_WAIT : 0);
    BOOLEAN acquired = fast_acquire(r, e, flags);
    if (!e->Count)
        ExFreePoolWithTag(e, 0);
    return acquired;
}

static void legacy_release(PVOID resource, ULONG_PTR owner)
{
    PEX_FAST_RESOURCE r = resource;
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    PEX_FAST_OWNER_ENTRY e = (r->Lock & FAST_EXCLUSIVE) ? &r->Exclusive : fast_find_shared(r, owner);
    if (!e)
        KeBugCheckEx(RESOURCE_NOT_OWNED, (ULONG_PTR)r, owner, 0, 2);
    fast_release(r, e);
    BOOLEAN unused = (e->Flags & FAST_ENTRY_SHIM) && !e->Count;
    fast_unlock(&h);
    if (unused)
        ExFreePoolWithTag(e, 0);
}

static ULONG legacy_shared_count(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    ULONG_PTR self = (ULONG_PTR)KiCurrentThread();
    KLOCK_QUEUE_HANDLE h;
    fast_lock(r, &h);
    PEX_FAST_OWNER_ENTRY e =
        (r->Lock & FAST_EXCLUSIVE) && r->Exclusive.Thread == self ? &r->Exclusive : fast_find_shared(r, self);
    ULONG count = e ? (ULONG)e->Count : 0;
    fast_unlock(&h);
    return count;
}

static BOOLEAN legacy_is_exclusive(PVOID resource)
{
    PEX_FAST_RESOURCE r = resource;
    return (r->Lock & FAST_EXCLUSIVE) && r->Exclusive.Thread == (ULONG_PTR)KiCurrentThread();
}

static void legacy_convert(PVOID resource)
{
    PEX_FAST_OWNER_ENTRY e =
        ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_RAISE_ON_FAILURE, sizeof(*e), KI_TAG('R', 'e', 's', 'L'));
    ExInitializeFastOwnerEntry(e);
    e->Flags = FAST_ENTRY_SHIM;
    ExConvertFastResourceExclusiveToShared(resource, e);
}
