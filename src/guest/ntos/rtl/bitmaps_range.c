#include "../ntos.h"

/*
 * a range list keeps its entries sorted by start. ranges that overlap, shared or added in conflict, live together
 * under one merged entry spanning them all. the iterator and the RTL_RANGE drivers see point into these entries.
 */
typedef struct _RANGE_ENTRY {
    ULONGLONG Start;
    ULONGLONG End;
    union {
        struct {
            PVOID UserData;
            PVOID Owner;
        } Allocated;
        LIST_ENTRY MergedHead;
    };
    UCHAR Attributes;
    UCHAR PublicFlags;
    USHORT PrivateFlags;
    LIST_ENTRY ListEntry;
} RANGE_ENTRY;
MIME_STATIC_ASSERT(sizeof(RANGE_ENTRY) == 0x38, "RANGE_ENTRY");
MIME_FIELD_AT(RANGE_ENTRY, PrivateFlags, 0x22);

#define RANGE_MERGED 0x0001
/* user data points to a pool reference count that each copy of the entry holds. */
#define RANGE_COUNTED 0x10
#define RANGE_TAG KI_TAG('R', 'R', 'l', 'e')

#define STATUS_RANGE_LIST_CONFLICT ((NTSTATUS)0xC0000182L)
#define STATUS_RANGE_NOT_FOUND ((NTSTATUS)0xC000028CL)

#define ENTRY_OF(link) CONTAINING_RECORD(link, RANGE_ENTRY, ListEntry)

static BOOLEAN is_merged(const RANGE_ENTRY *e)
{
    return e->PrivateFlags & RANGE_MERGED;
}

static BOOLEAN overlaps(const RANGE_ENTRY *a, const RANGE_ENTRY *b)
{
    return a->End >= b->Start && b->End >= a->Start;
}

static BOOLEAN both_shared(const RANGE_ENTRY *a, const RANGE_ENTRY *b)
{
    return (a->PublicFlags & RTL_RANGE_SHARED) && (b->PublicFlags & RTL_RANGE_SHARED);
}

static RANGE_ENTRY *alloc_entry(void)
{
    return ExAllocatePoolWithTag(PagedPool, sizeof(RANGE_ENTRY), RANGE_TAG);
}

static void free_entry(RANGE_ENTRY *e)
{
    if (!is_merged(e) && (e->PublicFlags & RANGE_COUNTED) && !--*(PULONG)e->Allocated.UserData)
        ExFreePoolWithTag(e->Allocated.UserData, 0);
    ExFreePoolWithTag(e, RANGE_TAG);
}

static void delete_entry(RANGE_ENTRY *e)
{
    if (is_merged(e)) {
        while (!IsListEmpty(&e->MergedHead))
            free_entry(ENTRY_OF(RemoveHeadList(&e->MergedHead)));
    }
    free_entry(e);
}

static RANGE_ENTRY *copy_entry(const RANGE_ENTRY *from)
{
    RANGE_ENTRY *e = alloc_entry();
    if (!e)
        return nullptr;
    *e = *from;
    if (e->PublicFlags & RANGE_COUNTED)
        ++*(PULONG)e->Allocated.UserData;
    if (is_merged(from)) {
        InitializeListHead(&e->MergedHead);
        for (PLIST_ENTRY l = from->MergedHead.Flink; l != &from->MergedHead; l = l->Flink) {
            RANGE_ENTRY *sub = alloc_entry();
            if (!sub) {
                delete_entry(e);
                return nullptr;
            }
            *sub = *ENTRY_OF(l);
            if (sub->PublicFlags & RANGE_COUNTED)
                ++*(PULONG)sub->Allocated.UserData;
            InsertTailList(&e->MergedHead, &sub->ListEntry);
        }
    }
    return e;
}

/* sorted by start, after the ranges of the same start; overlaps unshared are conflicts, or marked when allowed. */
static NTSTATUS add_to_merged(RANGE_ENTRY *merged, RANGE_ENTRY *e, ULONG flags)
{
    PLIST_ENTRY before = nullptr;
    for (PLIST_ENTRY l = merged->MergedHead.Flink; l != &merged->MergedHead; l = l->Flink) {
        RANGE_ENTRY *sub = ENTRY_OF(l);
        if (overlaps(sub, e) && !both_shared(sub, e)) {
            if (!(flags & RTL_RANGE_LIST_ADD_IF_CONFLICT))
                return STATUS_RANGE_LIST_CONFLICT;
            sub->PublicFlags |= RTL_RANGE_CONFLICT;
            e->PublicFlags |= RTL_RANGE_CONFLICT;
        }
        if (!before && sub->Start > e->Start)
            before = l;
    }
    InsertTailList(before ? before : &merged->MergedHead, &e->ListEntry);
    if (e->Start < merged->Start)
        merged->Start = e->Start;
    if (e->End > merged->End)
        merged->End = e->End;
    if ((merged->PublicFlags & RTL_RANGE_SHARED) && !(e->PublicFlags & RTL_RANGE_SHARED))
        merged->PublicFlags &= ~RTL_RANGE_SHARED;
    return STATUS_SUCCESS;
}

static NTSTATUS add_intersecting(PLIST_ENTRY head, RANGE_ENTRY *first, RANGE_ENTRY *e, ULONG flags)
{
    if (!(flags & RTL_RANGE_LIST_ADD_IF_CONFLICT)) {
        for (PLIST_ENTRY l = &first->ListEntry; l != head && ENTRY_OF(l)->Start <= e->End; l = l->Flink) {
            RANGE_ENTRY *cur = ENTRY_OF(l);
            if (!is_merged(cur)) {
                if (!both_shared(cur, e))
                    return STATUS_RANGE_LIST_CONFLICT;
                continue;
            }
            for (PLIST_ENTRY s = cur->MergedHead.Flink; s != &cur->MergedHead; s = s->Flink)
                if (overlaps(ENTRY_OF(s), e) && !both_shared(ENTRY_OF(s), e))
                    return STATUS_RANGE_LIST_CONFLICT;
        }
    }
    if (!is_merged(first)) {
        /* the copy takes the place of first under it, first becomes the merged entry and gives up its user data. */
        RANGE_ENTRY *copy = copy_entry(first);
        if (!copy)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (first->PublicFlags & RANGE_COUNTED) {
            --*(PULONG)first->Allocated.UserData;
            first->PublicFlags &= ~RANGE_COUNTED;
        }
        InitializeListHead(&first->MergedHead);
        first->PrivateFlags = RANGE_MERGED;
        InsertTailList(&first->MergedHead, &copy->ListEntry);
    }
    for (PLIST_ENTRY l = first->ListEntry.Flink; l != head && ENTRY_OF(l)->Start <= e->End;) {
        RANGE_ENTRY *cur = ENTRY_OF(l);
        l = l->Flink;
        RemoveEntryList(&cur->ListEntry);
        if (is_merged(cur)) {
            while (!IsListEmpty(&cur->MergedHead))
                add_to_merged(first, ENTRY_OF(RemoveHeadList(&cur->MergedHead)), flags);
            free_entry(cur);
        } else {
            add_to_merged(first, cur, flags);
        }
    }
    return add_to_merged(first, e, flags);
}

static NTSTATUS add_entry(PLIST_ENTRY head, RANGE_ENTRY *e, ULONG flags)
{
    e->PublicFlags &= ~RTL_RANGE_CONFLICT;
    if (!IsListEmpty(head) && e->Start <= ENTRY_OF(head->Blink)->End) {
        for (PLIST_ENTRY l = head->Flink; l != head; l = l->Flink) {
            RANGE_ENTRY *cur = ENTRY_OF(l);
            if (e->End < cur->Start) {
                InsertTailList(l, &e->ListEntry);
                return STATUS_SUCCESS;
            }
            if (cur->Start >= e->Start || cur->End >= e->Start)
                return add_intersecting(head, cur, e, flags);
        }
    }
    InsertTailList(head, &e->ListEntry);
    return STATUS_SUCCESS;
}

/* takes e out of merged and lays the rest out again, as merged entries where they still overlap. */
static NTSTATUS delete_from_merged(RANGE_ENTRY *e, RANGE_ENTRY *merged)
{
    LIST_ENTRY rest;
    NTSTATUS status = STATUS_SUCCESS;
    RemoveEntryList(&e->ListEntry);
    InitializeListHead(&rest);
    while (!IsListEmpty(&merged->MergedHead)) {
        RANGE_ENTRY *sub = ENTRY_OF(RemoveHeadList(&merged->MergedHead));
        sub->PublicFlags &= ~RTL_RANGE_CONFLICT;
        status = add_entry(&rest, sub, RTL_RANGE_LIST_ADD_IF_CONFLICT);
        if (!NT_SUCCESS(status)) {
            add_to_merged(merged, sub, RTL_RANGE_LIST_ADD_IF_CONFLICT);
            break;
        }
    }
    if (!NT_SUCCESS(status)) {
        while (!IsListEmpty(&rest)) {
            RANGE_ENTRY *cur = ENTRY_OF(RemoveHeadList(&rest));
            if (!is_merged(cur)) {
                add_to_merged(merged, cur, RTL_RANGE_LIST_ADD_IF_CONFLICT);
                continue;
            }
            while (!IsListEmpty(&cur->MergedHead))
                add_to_merged(merged, ENTRY_OF(RemoveHeadList(&cur->MergedHead)), RTL_RANGE_LIST_ADD_IF_CONFLICT);
            free_entry(cur);
        }
        add_to_merged(merged, e, RTL_RANGE_LIST_ADD_IF_CONFLICT);
        return status;
    }
    if (!IsListEmpty(&rest)) {
        PLIST_ENTRY prev = merged->ListEntry.Blink, next = merged->ListEntry.Flink;
        prev->Flink = rest.Flink;
        rest.Flink->Blink = prev;
        next->Blink = rest.Blink;
        rest.Blink->Flink = next;
    } else {
        RemoveEntryList(&merged->ListEntry);
    }
    free_entry(e);
    free_entry(merged);
    return STATUS_SUCCESS;
}

void NTAPI RtlInitializeRangeList(PRTL_RANGE_LIST list)
{
    InitializeListHead(&list->ListHead);
    list->Flags = 0;
    list->Count = 0;
    list->Stamp = 0;
}

void NTAPI RtlFreeRangeList(PRTL_RANGE_LIST list)
{
    list->Flags = 0;
    list->Count = 0;
    while (!IsListEmpty(&list->ListHead))
        delete_entry(ENTRY_OF(RemoveHeadList(&list->ListHead)));
}

NTSTATUS NTAPI RtlCopyRangeList(PRTL_RANGE_LIST copy, PRTL_RANGE_LIST list)
{
    if (copy->Count)
        return STATUS_INVALID_PARAMETER;
    copy->Flags = list->Flags;
    copy->Count = list->Count;
    copy->Stamp = list->Stamp;
    for (PLIST_ENTRY l = list->ListHead.Flink; l != &list->ListHead; l = l->Flink) {
        RANGE_ENTRY *e = copy_entry(ENTRY_OF(l));
        if (!e) {
            RtlFreeRangeList(copy);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        InsertTailList(&copy->ListHead, &e->ListEntry);
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlAddRange(PRTL_RANGE_LIST list, ULONGLONG start, ULONGLONG end, UCHAR attributes, ULONG flags,
                           PVOID user_data, PVOID owner)
{
    if (end < start)
        return STATUS_INVALID_PARAMETER;
    RANGE_ENTRY *e = alloc_entry();
    if (!e)
        return STATUS_UNSUCCESSFUL;
    e->Start = start;
    e->End = end;
    e->Allocated.UserData = user_data;
    e->Allocated.Owner = owner;
    e->Attributes = attributes;
    e->PublicFlags = 0;
    e->PrivateFlags = 0;
    if (flags & RTL_RANGE_LIST_ADD_SHARED)
        e->PublicFlags |= RTL_RANGE_SHARED;
    if (flags & RANGE_COUNTED)
        e->PublicFlags |= RANGE_COUNTED;
    NTSTATUS status = add_entry(&list->ListHead, e, flags);
    if (!NT_SUCCESS(status)) {
        free_entry(e);
        return status;
    }
    list->Count++;
    list->Stamp++;
    return status;
}

NTSTATUS NTAPI RtlDeleteRange(PRTL_RANGE_LIST list, ULONGLONG start, ULONGLONG end, PVOID owner)
{
    for (PLIST_ENTRY l = list->ListHead.Flink; l != &list->ListHead; l = l->Flink) {
        RANGE_ENTRY *cur = ENTRY_OF(l);
        if (end < cur->Start)
            break;
        if (!is_merged(cur)) {
            if (cur->Start != start || cur->End != end || cur->Allocated.Owner != owner)
                continue;
            RemoveEntryList(&cur->ListEntry);
            free_entry(cur);
        } else {
            if (start < cur->Start || end > cur->End)
                continue;
            RANGE_ENTRY *found = nullptr;
            for (PLIST_ENTRY s = cur->MergedHead.Flink; s != &cur->MergedHead && !found; s = s->Flink) {
                RANGE_ENTRY *sub = ENTRY_OF(s);
                if (sub->Start == start && sub->End == end && sub->Allocated.Owner == owner)
                    found = sub;
            }
            if (!found)
                continue;
            NTSTATUS status = delete_from_merged(found, cur);
            if (!NT_SUCCESS(status))
                return status;
        }
        list->Count--;
        list->Stamp++;
        return STATUS_SUCCESS;
    }
    return STATUS_RANGE_NOT_FOUND;
}

NTSTATUS NTAPI RtlDeleteOwnersRanges(PRTL_RANGE_LIST list, PVOID owner)
{
    NTSTATUS status = STATUS_SUCCESS;
restart:
    for (PLIST_ENTRY l = list->ListHead.Flink; l != &list->ListHead;) {
        RANGE_ENTRY *cur = ENTRY_OF(l);
        l = l->Flink;
        if (!is_merged(cur)) {
            if (cur->Allocated.Owner != owner)
                continue;
            RemoveEntryList(&cur->ListEntry);
            free_entry(cur);
            list->Count--;
            list->Stamp++;
            status = STATUS_SUCCESS;
            continue;
        }
        for (PLIST_ENTRY s = cur->MergedHead.Flink; s != &cur->MergedHead; s = s->Flink) {
            if (ENTRY_OF(s)->Allocated.Owner != owner)
                continue;
            status = delete_from_merged(ENTRY_OF(s), cur);
            if (!NT_SUCCESS(status))
                return status;
            list->Count--;
            list->Stamp++;
            goto restart;
        }
    }
    return status;
}

static PRTL_RANGE iterator_start(PRTL_RANGE_LIST list, PRTL_RANGE_LIST_ITERATOR it, PLIST_ENTRY link, BOOLEAN first)
{
    RANGE_ENTRY *e = ENTRY_OF(link);
    it->RangeListHead = &list->ListHead;
    it->Stamp = list->Stamp;
    it->MergedHead = nullptr;
    if (is_merged(e)) {
        it->MergedHead = &e->MergedHead;
        e = ENTRY_OF(first ? e->MergedHead.Flink : e->MergedHead.Blink);
    }
    it->Current = e;
    return (PRTL_RANGE)e;
}

NTSTATUS NTAPI RtlGetFirstRange(PRTL_RANGE_LIST list, PRTL_RANGE_LIST_ITERATOR it, PRTL_RANGE *range)
{
    if (IsListEmpty(&list->ListHead)) {
        it->RangeListHead = &list->ListHead;
        it->Stamp = list->Stamp;
        it->MergedHead = nullptr;
        it->Current = nullptr;
        *range = nullptr;
        return STATUS_NO_MORE_ENTRIES;
    }
    *range = iterator_start(list, it, list->ListHead.Flink, TRUE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlGetLastRange(PRTL_RANGE_LIST list, PRTL_RANGE_LIST_ITERATOR it, PRTL_RANGE *range)
{
    if (IsListEmpty(&list->ListHead)) {
        it->RangeListHead = &list->ListHead;
        it->Stamp = list->Stamp;
        it->MergedHead = nullptr;
        it->Current = nullptr;
        *range = nullptr;
        return STATUS_NO_MORE_ENTRIES;
    }
    *range = iterator_start(list, it, list->ListHead.Blink, FALSE);
    return STATUS_SUCCESS;
}

/* the stamp of the list must still be the one the iterator started with. */
NTSTATUS NTAPI RtlGetNextRange(PRTL_RANGE_LIST_ITERATOR it, PRTL_RANGE *range, BOOLEAN forward)
{
    PLIST_ENTRY head = it->RangeListHead;
    if (CONTAINING_RECORD(head, RTL_RANGE_LIST, ListHead)->Stamp != it->Stamp)
        return STATUS_INVALID_PARAMETER;
    if (it->Current) {
        RANGE_ENTRY *cur = it->Current;
        PLIST_ENTRY next = forward ? cur->ListEntry.Flink : cur->ListEntry.Blink;
        if (it->MergedHead) {
            if (next != it->MergedHead) {
                it->Current = *range = (PRTL_RANGE)ENTRY_OF(next);
                return STATUS_SUCCESS;
            }
            RANGE_ENTRY *merged = CONTAINING_RECORD(it->MergedHead, RANGE_ENTRY, MergedHead);
            next = forward ? merged->ListEntry.Flink : merged->ListEntry.Blink;
            it->MergedHead = nullptr;
        }
        if (next != head) {
            RANGE_ENTRY *e = ENTRY_OF(next);
            if (is_merged(e)) {
                it->MergedHead = &e->MergedHead;
                e = ENTRY_OF(forward ? e->MergedHead.Flink : e->MergedHead.Blink);
            }
            it->Current = *range = (PRTL_RANGE)e;
            return STATUS_SUCCESS;
        }
        it->Current = nullptr;
    }
    *range = nullptr;
    return STATUS_NO_MORE_ENTRIES;
}

/*
 * walks from the iterator, forward or back, and answers whether start..end meets no range that counts: shared ones
 * with shared_ok, ones without an owner with null_ok, ones with an attribute of the mask, ones the callback lets go.
 * the outer list is sorted, so the walk stops at the first entry past the range.
 */
static BOOLEAN range_available(PRTL_RANGE_LIST_ITERATOR it, ULONGLONG start, ULONGLONG end, UCHAR mask,
                               BOOLEAN shared_ok, BOOLEAN null_ok, BOOLEAN forward, PVOID context,
                               PRTL_CONFLICT_RANGE_CALLBACK callback)
{
    PRTL_RANGE r = it->Current;
    while (r) {
        if (!it->MergedHead) {
            if (forward ? end < r->Start : start > r->End)
                return TRUE;
        }
        if (r->End >= start && end >= r->Start && (!shared_ok || !(r->Flags & RTL_RANGE_SHARED)) &&
            !(mask & r->Attributes) && (!null_ok || r->Owner) && (!callback || !callback(context, r)))
            return FALSE;
        RtlGetNextRange(it, &r, forward);
    }
    return TRUE;
}

NTSTATUS NTAPI RtlIsRangeAvailable(PRTL_RANGE_LIST list, ULONGLONG start, ULONGLONG end, ULONG flags, UCHAR mask,
                                   PVOID context, PRTL_CONFLICT_RANGE_CALLBACK callback, PBOOLEAN available)
{
    RTL_RANGE_LIST_ITERATOR it;
    if (IsListEmpty(&list->ListHead)) {
        *available = TRUE;
        return STATUS_SUCCESS;
    }
    iterator_start(list, &it, list->ListHead.Flink, TRUE);
    *available = range_available(&it, start, end, mask, flags & RTL_RANGE_LIST_SHARED_OK,
                                 (flags & RTL_RANGE_LIST_NULL_CONFLICT_OK) != 0, TRUE, context, callback);
    return STATUS_SUCCESS;
}

/*
 * the highest aligned start of length bits between minimum and maximum: tries the top, then below each range in the
 * way, walking the list from its end.
 */
NTSTATUS NTAPI RtlFindRange(PRTL_RANGE_LIST list, ULONGLONG minimum, ULONGLONG maximum, ULONG length,
                            ULONG alignment, ULONG flags, UCHAR mask, PVOID context,
                            PRTL_CONFLICT_RANGE_CALLBACK callback, PULONGLONG found)
{
    RTL_RANGE_LIST_ITERATOR it = {};
    ULONGLONG start = maximum - length + 1;
    if (alignment)
        start -= start % alignment;
    if (minimum > maximum || maximum - minimum < (ULONGLONG)length - 1 || minimum + alignment < minimum ||
        start < minimum || !length || !alignment)
        return STATUS_INVALID_PARAMETER;
    if (IsListEmpty(&list->ListHead)) {
        it.RangeListHead = &list->ListHead;
        it.Stamp = list->Stamp;
    } else {
        iterator_start(list, &it, list->ListHead.Blink, FALSE);
    }
    for (;;) {
        if (range_available(&it, start, start + length - 1, mask, flags & RTL_RANGE_LIST_SHARED_OK,
                            (flags & RTL_RANGE_LIST_NULL_CONFLICT_OK) != 0, FALSE, context, callback)) {
            *found = start;
            return STATUS_SUCCESS;
        }
        ULONGLONG below = ((PRTL_RANGE)it.Current)->Start - length;
        if (below > ((PRTL_RANGE)it.Current)->Start)
            return STATUS_UNSUCCESSFUL;
        start = below - below % alignment;
        if (start < minimum)
            return STATUS_UNSUCCESSFUL;
    }
}

NTSTATUS NTAPI RtlMergeRangeLists(PRTL_RANGE_LIST merged, PRTL_RANGE_LIST list1, PRTL_RANGE_LIST list2, ULONG flags)
{
    NTSTATUS status = RtlCopyRangeList(merged, list1);
    if (!NT_SUCCESS(status)) {
        RtlFreeRangeList(merged);
        return status;
    }
    for (PLIST_ENTRY l = list2->ListHead.Flink; l != &list2->ListHead; l = l->Flink) {
        RANGE_ENTRY *cur = ENTRY_OF(l);
        PLIST_ENTRY first = is_merged(cur) ? cur->MergedHead.Flink : l;
        PLIST_ENTRY stop = is_merged(cur) ? &cur->MergedHead : l->Flink;
        for (PLIST_ENTRY s = first; s != stop; s = s->Flink) {
            RANGE_ENTRY *from = ENTRY_OF(s);
            RANGE_ENTRY *e = copy_entry(from);
            if (!e) {
                RtlFreeRangeList(merged);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            status = add_entry(&merged->ListHead, e,
                               from->PublicFlags & RTL_RANGE_CONFLICT ? flags | RTL_RANGE_LIST_ADD_IF_CONFLICT : flags);
            if (!NT_SUCCESS(status)) {
                free_entry(e);
                /* a conflict of a lone range ends the merge, one inside a merged range is passed over. */
                if (!is_merged(cur)) {
                    RtlFreeRangeList(merged);
                    return status;
                }
            }
        }
    }
    merged->Count += list2->Count;
    merged->Stamp += list2->Count;
    return status;
}

NTSTATUS NTAPI RtlInvertRangeListEx(PRTL_RANGE_LIST inverted, PRTL_RANGE_LIST list, UCHAR attributes, PVOID user_data,
                                    PVOID owner)
{
    ULONGLONG next = 0;
    if (!list->Count)
        return RtlAddRange(inverted, 0, ~0ull, attributes, 0, user_data, owner);
    for (PLIST_ENTRY l = list->ListHead.Flink; l != &list->ListHead; l = l->Flink) {
        RANGE_ENTRY *e = ENTRY_OF(l);
        if (e->Start > next) {
            NTSTATUS status = RtlAddRange(inverted, next, e->Start - 1, attributes, 0, user_data, owner);
            if (!NT_SUCCESS(status))
                return status;
        }
        next = e->End + 1;
    }
    if (!next)
        return STATUS_SUCCESS;
    return RtlAddRange(inverted, next, ~0ull, attributes, 0, user_data, owner);
}

NTSTATUS NTAPI RtlInvertRangeList(PRTL_RANGE_LIST inverted, PRTL_RANGE_LIST list)
{
    return RtlInvertRangeListEx(inverted, list, 0, nullptr, nullptr);
}
