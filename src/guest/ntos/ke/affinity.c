#include "../ntos.h"

/*
 * the processor sets of the wdk over the one group mime has: a processor's index is its number in group 0, so the
 * index to group and bit table of windows is the index itself, split at 64.
 */
typedef struct _KI_GROUP_AFFINITY {
    KAFFINITY Mask;
    USHORT Group;
    USHORT Reserved[3];
} KI_GROUP_AFFINITY, *PKI_GROUP_AFFINITY;

/* KE_PROCESSOR_ENUMERATION_CONTEXT: the set walked, the bits of the group left, the group. */
typedef struct _KI_ENUMERATION_CONTEXT {
    PKAFFINITY_EX Affinity;
    KAFFINITY Mask;
    USHORT Group;
} KI_ENUMERATION_CONTEXT;
MIME_STATIC_ASSERT(sizeof(KI_ENUMERATION_CONTEXT) == 0x18, "KE_PROCESSOR_ENUMERATION_CONTEXT");

#define AFFINITY_EX_LEGACY_SIZE 20
#define INVALID_PROCESSOR_INDEX 0xFFFFFFFF
#define STATUS_NO_MORE_ENTRIES_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_CPU_SET_ ((NTSTATUS)0xC00001AFL)

static KAFFINITY active_mask(void)
{
    return KeNumberProcessors >= 64 ? ~0ull : (1ull << KeNumberProcessors) - 1;
}

static USHORT index_group(ULONG index)
{
    return (USHORT)(index >> 6);
}

static ULONG index_bit(ULONG index)
{
    return index & 63;
}

static ULONG group_index(USHORT group, ULONG bit)
{
    return (ULONG)group << 6 | bit;
}

/* ------------------------------------------------------------------ KAFFINITY_EX */

void NTAPI KeInitializeAffinityEx(PKAFFINITY_EX affinity)
{
    affinity->Count = 1;
    affinity->Size = AFFINITY_EX_LEGACY_SIZE;
    affinity->Reserved = 0;
    memset(affinity->Bitmap, 0, AFFINITY_EX_LEGACY_SIZE * sizeof(KAFFINITY));
}

void NTAPI KeInitializeAffinityEx2(PKAFFINITY_EX affinity, USHORT size)
{
    affinity->Size = size;
    affinity->Count = 1;
    affinity->Reserved = 0;
    memset(affinity->Bitmap, 0, size * sizeof(KAFFINITY));
}

void NTAPI KeReinitializeAffinityEx(PKAFFINITY_EX affinity)
{
    memset(affinity->Bitmap, 0, affinity->Count * sizeof(KAFFINITY));
    affinity->Count = 1;
}

ULONG NTAPI KeSizeOfAffinityEx(USHORT size)
{
    return size * sizeof(KAFFINITY) + 8;
}

static void copy_affinity(PKAFFINITY_EX to, USHORT size, const KAFFINITY_EX *from)
{
    USHORT count = from->Count < size ? from->Count : size;
    to->Size = size;
    to->Count = count;
    to->Reserved = 0;
    USHORT i = 0;
    for (; i < count; i++)
        to->Bitmap[i] = from->Bitmap[i];
    for (; i < size; i++)
        to->Bitmap[i] = 0;
}

void NTAPI KeCopyAffinityEx(PKAFFINITY_EX to, PKAFFINITY_EX from)
{
    copy_affinity(to, AFFINITY_EX_LEGACY_SIZE, from);
}

void NTAPI KeCopyAffinityEx2(PKAFFINITY_EX to, PKAFFINITY_EX from)
{
    copy_affinity(to, to->Size, from);
}

/* the and of two sets, TRUE when it is not empty; with no result only the answer. */
static BOOLEAN and_affinity(const KAFFINITY_EX *a, const KAFFINITY_EX *b, PKAFFINITY_EX result, USHORT size)
{
    USHORT count = a->Count < b->Count ? a->Count : b->Count;
    BOOLEAN any = FALSE;
    if (!result) {
        for (USHORT i = 0; i < count; i++)
            if (a->Bitmap[i] & b->Bitmap[i])
                return TRUE;
        return FALSE;
    }
    if (count > size)
        count = size;
    result->Size = size;
    result->Count = count;
    result->Reserved = 0;
    USHORT i = 0;
    for (; i < count; i++) {
        result->Bitmap[i] = a->Bitmap[i] & b->Bitmap[i];
        any |= result->Bitmap[i] != 0;
    }
    for (; i < size; i++)
        result->Bitmap[i] = 0;
    return any;
}

BOOLEAN NTAPI KeAndAffinityEx(PKAFFINITY_EX a, PKAFFINITY_EX b, PKAFFINITY_EX result)
{
    return and_affinity(a, b, result, AFFINITY_EX_LEGACY_SIZE);
}

BOOLEAN NTAPI KeAndAffinityEx2(PKAFFINITY_EX a, PKAFFINITY_EX b, PKAFFINITY_EX result)
{
    return and_affinity(a, b, result, result ? result->Size : 0);
}

static BOOLEAN or_affinity(const KAFFINITY_EX *a, const KAFFINITY_EX *b, PKAFFINITY_EX result, USHORT size)
{
    const KAFFINITY_EX *longer = a->Count >= b->Count ? a : b;
    USHORT common = a->Count < b->Count ? a->Count : b->Count;
    BOOLEAN any = FALSE;
    if (!result) {
        for (USHORT i = 0; i < longer->Count; i++)
            if ((i < common ? a->Bitmap[i] | b->Bitmap[i] : longer->Bitmap[i]) != 0)
                return TRUE;
        return FALSE;
    }
    USHORT count = longer->Count < size ? longer->Count : size;
    result->Size = size;
    result->Count = count;
    result->Reserved = 0;
    USHORT i = 0;
    for (; i < count; i++) {
        result->Bitmap[i] = i < common ? a->Bitmap[i] | b->Bitmap[i] : longer->Bitmap[i];
        any |= result->Bitmap[i] != 0;
    }
    for (; i < size; i++)
        result->Bitmap[i] = 0;
    return any;
}

BOOLEAN NTAPI KeOrAffinityEx(PKAFFINITY_EX a, PKAFFINITY_EX b, PKAFFINITY_EX result)
{
    return or_affinity(a, b, result, AFFINITY_EX_LEGACY_SIZE);
}

BOOLEAN NTAPI KeOrAffinityEx2(PKAFFINITY_EX a, PKAFFINITY_EX b, PKAFFINITY_EX result)
{
    return or_affinity(a, b, result, result ? result->Size : 0);
}

/* a without b, TRUE when something is left. */
static BOOLEAN subtract_affinity(const KAFFINITY_EX *a, const KAFFINITY_EX *b, PKAFFINITY_EX result, USHORT size)
{
    USHORT common = a->Count < b->Count ? a->Count : b->Count;
    BOOLEAN any = FALSE;
    if (!result) {
        for (USHORT i = 0; i < a->Count; i++)
            if ((i < common ? a->Bitmap[i] & ~b->Bitmap[i] : a->Bitmap[i]) != 0)
                return TRUE;
        return FALSE;
    }
    USHORT count = a->Count < size ? a->Count : size;
    result->Size = size;
    result->Count = count;
    result->Reserved = 0;
    USHORT i = 0;
    for (; i < count; i++) {
        result->Bitmap[i] = i < common ? a->Bitmap[i] & ~b->Bitmap[i] : a->Bitmap[i];
        any |= result->Bitmap[i] != 0;
    }
    for (; i < size; i++)
        result->Bitmap[i] = 0;
    return any;
}

BOOLEAN NTAPI KeSubtractAffinityEx(PKAFFINITY_EX a, PKAFFINITY_EX b, PKAFFINITY_EX result)
{
    return subtract_affinity(a, b, result, AFFINITY_EX_LEGACY_SIZE);
}

BOOLEAN NTAPI KeSubtractAffinityEx2(PKAFFINITY_EX a, PKAFFINITY_EX b, PKAFFINITY_EX result)
{
    return subtract_affinity(a, b, result, result ? result->Size : 0);
}

/* every group of the result is used, the groups past the source's all set. */
static void complement_affinity(PKAFFINITY_EX result, USHORT size, const KAFFINITY_EX *from)
{
    USHORT count = from->Count < size ? from->Count : size;
    USHORT i = 0;
    for (; i < count; i++)
        result->Bitmap[i] = ~from->Bitmap[i];
    result->Reserved = 0;
    result->Count = size;
    result->Size = size;
    for (; i < size; i++)
        result->Bitmap[i] = ~0ull;
}

void NTAPI KeComplementAffinityEx(PKAFFINITY_EX result, PKAFFINITY_EX from)
{
    complement_affinity(result, AFFINITY_EX_LEGACY_SIZE, from);
}

void NTAPI KeComplementAffinityEx2(PKAFFINITY_EX result, PKAFFINITY_EX from)
{
    complement_affinity(result, result->Size, from);
}

void NTAPI KeAddProcessorAffinityEx(PKAFFINITY_EX affinity, ULONG index)
{
    USHORT group = index_group(index);
    if (affinity->Count <= group) {
        if (affinity->Size <= group)
            return;
        affinity->Count = group + 1;
    }
    affinity->Bitmap[group] |= 1ull << index_bit(index);
}

void NTAPI KeRemoveProcessorAffinityEx(PKAFFINITY_EX affinity, ULONG index)
{
    USHORT group = index_group(index);
    if (affinity->Count > group)
        affinity->Bitmap[group] &= ~(1ull << index_bit(index));
}

BOOLEAN NTAPI KeCheckProcessorAffinityEx(PKAFFINITY_EX affinity, ULONG index)
{
    USHORT group = index_group(index);
    return group < affinity->Count && (affinity->Bitmap[group] >> index_bit(index) & 1);
}

/* the processor's bit set or cleared at once, TRUE when it was set before. */
BOOLEAN NTAPI KeInterlockedSetProcessorAffinityEx(PKAFFINITY_EX affinity, ULONG index)
{
    USHORT group = index_group(index);
    if (affinity->Size <= group)
        return FALSE;
    KAFFINITY bit = 1ull << index_bit(index);
    return (__atomic_fetch_or(&affinity->Bitmap[group], bit, __ATOMIC_SEQ_CST) & bit) != 0;
}

BOOLEAN NTAPI KeInterlockedClearProcessorAffinityEx(PKAFFINITY_EX affinity, ULONG index)
{
    USHORT group = index_group(index);
    if (affinity->Size <= group)
        return FALSE;
    KAFFINITY bit = 1ull << index_bit(index);
    return (__atomic_fetch_and(&affinity->Bitmap[group], ~bit, __ATOMIC_SEQ_CST) & bit) != 0;
}

void NTAPI KeAddGroupAffinityEx(PKAFFINITY_EX affinity, USHORT group, KAFFINITY mask)
{
    if (affinity->Count <= group) {
        if (affinity->Size <= group)
            return;
        affinity->Count = group + 1;
    }
    affinity->Bitmap[group] |= mask;
}

void NTAPI KeRemoveGroupAffinityEx(PKAFFINITY_EX affinity, USHORT group, KAFFINITY mask)
{
    if (affinity->Count > group)
        affinity->Bitmap[group] &= ~mask;
}

KAFFINITY NTAPI KeQueryGroupAffinityEx(PKAFFINITY_EX affinity, USHORT group)
{
    return group < affinity->Count ? affinity->Bitmap[group] : 0;
}

/* the group affinity of the set's group the other one names, ANDed with it; TRUE when not empty. */
BOOLEAN NTAPI KeAndGroupAffinityEx(PKAFFINITY_EX affinity, PKI_GROUP_AFFINITY group, PKI_GROUP_AFFINITY result)
{
    KI_GROUP_AFFINITY scratch;
    if (result) {
        memset(result->Reserved, 0, sizeof(result->Reserved));
        result->Group = group->Group;
    } else {
        result = &scratch;
    }
    result->Mask = group->Group < affinity->Count ? group->Mask & affinity->Bitmap[group->Group] : 0;
    return result->Mask != 0;
}

/* the first group with processors in it. */
NTSTATUS NTAPI KeFirstGroupAffinityEx(PKI_GROUP_AFFINITY result, PKAFFINITY_EX affinity)
{
    for (USHORT i = 0; i < affinity->Count; i++) {
        if (affinity->Bitmap[i]) {
            memset(result, 0, sizeof(*result));
            result->Group = i;
            result->Mask = affinity->Bitmap[i];
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NO_MORE_ENTRIES_;
}

ULONG NTAPI KeCountSetBitsAffinityEx(PKAFFINITY_EX affinity)
{
    ULONG count = 0;
    for (USHORT i = 0; i < affinity->Count; i++)
        count += (ULONG)__builtin_popcountll(affinity->Bitmap[i]);
    return count;
}

BOOLEAN NTAPI KeIsEmptyAffinityEx(PKAFFINITY_EX affinity)
{
    for (USHORT i = 0; i < affinity->Count; i++)
        if (affinity->Bitmap[i])
            return FALSE;
    return TRUE;
}

/* the groups both use are the same, and the rest of the longer one is empty. */
BOOLEAN NTAPI KeIsEqualAffinityEx(PKAFFINITY_EX a, PKAFFINITY_EX b)
{
    const KAFFINITY_EX *longer = a->Count >= b->Count ? a : b;
    USHORT common = a->Count < b->Count ? a->Count : b->Count, i = 0;
    for (; i < common; i++)
        if (a->Bitmap[i] != b->Bitmap[i])
            return FALSE;
    for (; i < longer->Count; i++)
        if (longer->Bitmap[i])
            return FALSE;
    return TRUE;
}

/* every processor of a is in b. */
BOOLEAN NTAPI KeIsSubsetAffinityEx(PKAFFINITY_EX a, PKAFFINITY_EX b)
{
    USHORT common = a->Count < b->Count ? a->Count : b->Count, i = 0;
    for (; i < common; i++)
        if ((a->Bitmap[i] & b->Bitmap[i]) != a->Bitmap[i])
            return FALSE;
    for (; i < a->Count; i++)
        if (a->Bitmap[i])
            return FALSE;
    return TRUE;
}

/* TRUE when the processors are all in one group, which is told; a set with none is not. */
BOOLEAN NTAPI KeIsSingleGroupAffinityEx(PKAFFINITY_EX affinity, PUSHORT group)
{
    USHORT found = 32;
    for (USHORT i = 0; i < affinity->Count; i++) {
        if (!affinity->Bitmap[i])
            continue;
        if (found != 32) {
            if (group)
                *group = found;
            return FALSE;
        }
        found = i;
    }
    if (group)
        *group = found;
    return found != 32;
}

ULONG NTAPI KeFindFirstSetRightAffinityEx(PKAFFINITY_EX affinity)
{
    for (USHORT i = 0; i < affinity->Count; i++)
        if (affinity->Bitmap[i])
            return group_index(i, (ULONG)__builtin_ctzll(affinity->Bitmap[i]));
    return INVALID_PROCESSOR_INDEX;
}

ULONG NTAPI KeFindFirstSetLeftAffinityEx(PKAFFINITY_EX affinity)
{
    for (LONG i = (LONG)affinity->Count - 1; i >= 0; i--)
        if (affinity->Bitmap[i])
            return group_index((USHORT)i, 63 - (ULONG)__builtin_clzll(affinity->Bitmap[i]));
    return INVALID_PROCESSOR_INDEX;
}

/* the active processors: one group, the count of processors the answer. */
ULONG NTAPI KeQueryActiveProcessorAffinity(PKAFFINITY_EX affinity)
{
    KeInitializeAffinityEx(affinity);
    affinity->Bitmap[0] = active_mask();
    return KeNumberProcessors;
}

ULONG NTAPI KeQueryActiveProcessorAffinity2(PKAFFINITY_EX affinity)
{
    USHORT size = affinity->Size;
    affinity->Count = size ? 1 : 0;
    affinity->Reserved = 0;
    for (USHORT i = 0; i < size; i++)
        affinity->Bitmap[i] = i == 0 ? active_mask() : 0;
    return KeNumberProcessors;
}

/* ------------------------------------------------------------------ GROUP_AFFINITY */

void NTAPI KeProcessorGroupAffinity(PKI_GROUP_AFFINITY affinity, ULONG index)
{
    memset(affinity->Reserved, 0, sizeof(affinity->Reserved));
    affinity->Group = index_group(index);
    affinity->Mask = 1ull << index_bit(index);
}

BOOLEAN NTAPI KeCheckProcessorGroupAffinity(PKI_GROUP_AFFINITY affinity, ULONG index)
{
    return affinity->Group == index_group(index) && (affinity->Mask >> index_bit(index) & 1);
}

void NTAPI KeAddProcessorGroupAffinity(PKI_GROUP_AFFINITY affinity, ULONG index)
{
    affinity->Mask |= 1ull << index_bit(index);
}

void NTAPI KeRemoveProcessorGroupAffinity(PKI_GROUP_AFFINITY affinity, ULONG index)
{
    affinity->Mask &= ~(1ull << index_bit(index));
}

ULONG NTAPI KeCountSetBitsGroupAffinity(PKI_GROUP_AFFINITY affinity)
{
    return (ULONG)__builtin_popcountll(affinity->Mask);
}

ULONG NTAPI KeFindFirstSetRightGroupAffinity(PKI_GROUP_AFFINITY affinity)
{
    if (!affinity->Mask)
        return INVALID_PROCESSOR_INDEX;
    return group_index(affinity->Group, (ULONG)__builtin_ctzll(affinity->Mask));
}

ULONG NTAPI KeFindFirstSetLeftGroupAffinity(PKI_GROUP_AFFINITY affinity)
{
    if (!affinity->Mask)
        return INVALID_PROCESSOR_INDEX;
    return group_index(affinity->Group, 63 - (ULONG)__builtin_clzll(affinity->Mask));
}

/* ------------------------------------------------------------------ enumeration */

void NTAPI KeInitializeEnumerationContext(KI_ENUMERATION_CONTEXT *context, PKAFFINITY_EX affinity)
{
    context->Group = 0;
    context->Mask = affinity->Bitmap[0];
    context->Affinity = affinity;
}

void NTAPI KeInitializeEnumerationContextFromGroup(KI_ENUMERATION_CONTEXT *context, PKI_GROUP_AFFINITY affinity)
{
    context->Affinity = nullptr;
    context->Group = affinity->Group;
    context->Mask = affinity->Mask;
}

void NTAPI KeInitializeEnumerationContextFromAffinity(KI_ENUMERATION_CONTEXT *context, USHORT group, KAFFINITY mask)
{
    context->Affinity = nullptr;
    context->Group = group;
    context->Mask = mask;
}

/* the next processor of the context, lowest first, group after group of a whole set. */
NTSTATUS NTAPI KeEnumerateNextProcessor(PULONG index, KI_ENUMERATION_CONTEXT *context)
{
    ULONG groups = context->Affinity ? context->Affinity->Count : (ULONG)context->Group + 1;
    for (;;) {
        KAFFINITY mask = context->Mask;
        if (mask) {
            ULONG bit = (ULONG)__builtin_ctzll(mask);
            context->Mask = mask & ~(1ull << bit);
            *index = group_index(context->Group, bit);
            return STATUS_SUCCESS;
        }
        USHORT next = context->Group + 1;
        context->Group = next;
        if (next >= groups)
            return STATUS_NO_MORE_ENTRIES_;
        context->Mask = context->Affinity->Bitmap[next];
    }
}

/* ------------------------------------------------------------------ nodes and partitions */

/* one node, which holds the group: the affinities of its groups, STATUS_BUFFER_TOO_SMALL when they do not fit. */
NTSTATUS NTAPI KeQueryNodeActiveAffinity2(USHORT node, PKI_GROUP_AFFINITY affinities, USHORT count, PUSHORT required)
{
    if (node != 0)
        return STATUS_INVALID_PARAMETER;
    *required = 1;
    if (count < 1)
        return STATUS_BUFFER_TOO_SMALL;
    if (affinities) {
        memset(affinities, 0, sizeof(*affinities));
        affinities->Mask = active_mask();
    }
    return STATUS_SUCCESS;
}

USHORT NTAPI KeQueryNodeActiveProcessorCount(USHORT node)
{
    return node == 0 ? (USHORT)KeNumberProcessors : 0;
}

USHORT NTAPI KeQueryNodeMaximumProcessorCount(USHORT node)
{
    return node == 0 ? (USHORT)KeNumberProcessors : 0;
}

/* the system cpu partition holds every active processor. */
NTSTATUS NTAPI KeQuerySystemCpuPartitionAffinity(PKI_GROUP_AFFINITY affinities, USHORT count, PUSHORT returned)
{
    USHORT groups = active_mask() ? 1 : 0;
    if (count < groups) {
        *returned = groups;
        return STATUS_BUFFER_TOO_SMALL;
    }
    memset(affinities, 0, count * sizeof(*affinities));
    if (groups)
        affinities->Mask = active_mask();
    *returned = groups;
    return STATUS_SUCCESS;
}

/* interrupt partitions are made when the firmware describes them; without, the kernel says it has none yet. */
NTSTATUS NTAPI KeQueryInterruptPartitionCount(USHORT group, PULONG count)
{
    *count = 0;
    return STATUS_PENDING;
}

NTSTATUS NTAPI KeQueryInterruptPartitionInformation(USHORT group, ULONG partition, PKI_GROUP_AFFINITY affinity)
{
    memset(affinity, 0, 16);
    return STATUS_PENDING;
}

/*
 * the cpu sets a thread is to run on, as masks by group, each of active processors. mime's scheduler keeps no soft
 * affinity, so the sets are checked and not kept.
 */
NTSTATUS NTAPI KeSetSelectedCpuSetsThread(PKTHREAD thread, ULONG groups, const KAFFINITY *masks)
{
    if (groups > 1)
        return STATUS_INVALID_CPU_SET_;
    for (ULONG i = 0; i < groups; i++)
        if (masks[i] & ~active_mask())
            return STATUS_INVALID_CPU_SET_;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeStartDynamicProcessor(PVOID context, ULONG apic_id,
                                       USHORT node, PULONG number)
{
  (void)context;
  (void)apic_id;
  if (!number || node > 0)
    return STATUS_INVALID_PARAMETER;
  *number = 0;
  return STATUS_INSUFFICIENT_RESOURCES;
}

PVOID NTAPI KeQueryPrcbAddress(ULONG index)
{
    return KiProcessorBlock[index];
}

/* ------------------------------------------------------------------ topology */

NTSTATUS NTAPI NtQuerySystemInformationEx(ULONG klass, PVOID input, ULONG input_length, PVOID info, ULONG length,
                                          PULONG returned);

/*
 * the records SystemLogicalProcessorInformationEx gives for the relationship, those of one processor only when it is
 * named: a record is the processor's when one of its group masks has it. the group record names every processor.
 */
NTSTATUS NTAPI KeQueryLogicalProcessorRelationship(PPROCESSOR_NUMBER number, ULONG relationship, PVOID information,
                                                   PULONG length)
{
    if (number && (number->Group != 0 || number->Number >= KeNumberProcessors))
        return STATUS_INVALID_PARAMETER;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE mode = thread->PreviousMode;
    ULONG need = 0;
    thread->PreviousMode = KernelMode;
    NTSTATUS status = NtQuerySystemInformationEx(107, &relationship, sizeof(relationship), nullptr, 0, &need);
    thread->PreviousMode = mode;
    if (status != STATUS_INFO_LENGTH_MISMATCH && !NT_SUCCESS(status))
        return status;
    PUCHAR all = need ? ExAllocatePool2(POOL_FLAG_NON_PAGED, need, KI_TAG('K', 'P', 'L', 'R')) : nullptr;
    if (need && !all)
        return STATUS_INSUFFICIENT_RESOURCES;
    thread->PreviousMode = KernelMode;
    status = NtQuerySystemInformationEx(107, &relationship, sizeof(relationship), all, need, &need);
    thread->PreviousMode = mode;
    if (!NT_SUCCESS(status)) {
        ExFreePool(all);
        return status;
    }
    ULONG room = *length, size = 0;
    for (ULONG at = 0; at < need;) {
        PUCHAR record = all + at;
        ULONG kind, record_size;
        memcpy(&kind, record, sizeof(kind));
        memcpy(&record_size, record + 4, sizeof(record_size));
        if (!record_size)
            break;
        at += record_size;
        /* where the count of group masks is: a processor, a node, or a cache; the group record has none. */
        ULONG count_at = kind == 2 ? 38 : kind == 4 ? 0 : 30;
        BOOLEAN keep = !number || !count_at;
        for (USHORT k = 0; !keep && count_at && k < *(USHORT *)(record + count_at); k++) {
            KI_GROUP_AFFINITY mask;
            memcpy(&mask, record + count_at + 2 + k * sizeof(mask), sizeof(mask));
            keep = mask.Group == number->Group && (mask.Mask >> number->Number & 1);
        }
        if (!keep)
            continue;
        if (size + record_size <= room)
            memcpy((PUCHAR)information + size, record, record_size);
        size += record_size;
    }
    ExFreePool(all);
    *length = size;
    return size > room ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ processor change callbacks */

typedef struct _CALLBACK_OBJECT *PCALLBACK_OBJECT;
typedef void(NTAPI *PCALLBACK_FUNCTION)(PVOID context, PVOID argument1, PVOID argument2);
NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *out, POBJECT_ATTRIBUTES attributes, BOOLEAN create,
                                BOOLEAN multiple);
PVOID NTAPI ExRegisterCallback(PCALLBACK_OBJECT callback, PCALLBACK_FUNCTION function, PVOID context);
void NTAPI ExUnregisterCallback(PVOID registration);

/* KE_PROCESSOR_CHANGE_NOTIFY_CONTEXT. */
typedef struct _KI_PROCESSOR_CHANGE {
    ULONG State;
    ULONG NtNumber;
    NTSTATUS Status;
    PROCESSOR_NUMBER ProcNumber;
} KI_PROCESSOR_CHANGE;

typedef void(NTAPI *PKI_PROCESSOR_CALLBACK)(PVOID context, KI_PROCESSOR_CHANGE *change, PNTSTATUS status);

#define KE_PROCESSOR_CHANGE_ADD_EXISTING 1
#define KE_PROCESSOR_ADD_START_NOTIFY 0
#define KE_PROCESSOR_ADD_COMPLETE_NOTIFY 1

static FAST_MUTEX g_processor_change_lock;
static BOOLEAN g_processor_change_ready;

/*
 * a registration on \Callback\ProcessorAdd. with KE_PROCESSOR_CHANGE_ADD_EXISTING the processors there are told as
 * if each was being added, first the start of every one and then its end.
 */
PVOID NTAPI KeRegisterProcessorChangeCallback(PKI_PROCESSOR_CALLBACK routine, PVOID context, ULONG flags)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Callback\\ProcessorAdd");
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    PCALLBACK_OBJECT callback;
    if (!NT_SUCCESS(ExCreateCallback(&callback, &attributes, FALSE, FALSE)))
        return nullptr;
    if (!g_processor_change_ready) {
        ExInitializeFastMutex(&g_processor_change_lock);
        g_processor_change_ready = TRUE;
    }
    ExAcquireFastMutex(&g_processor_change_lock);
    PVOID registration = ExRegisterCallback(callback, (PCALLBACK_FUNCTION)routine, context);
    ObDereferenceObject(callback);
    if (registration && (flags & KE_PROCESSOR_CHANGE_ADD_EXISTING)) {
        ULONG count = KeNumberProcessors;
        KI_PROCESSOR_CHANGE change = {};
        NTSTATUS status = STATUS_SUCCESS;
        for (ULONG i = 0; i < count; i++) {
            change.State = KE_PROCESSOR_ADD_START_NOTIFY;
            change.NtNumber = i;
            change.Status = STATUS_SUCCESS;
            change.ProcNumber.Group = index_group(i);
            change.ProcNumber.Number = (UCHAR)index_bit(i);
            status = STATUS_SUCCESS;
            routine(context, &change, &status);
        }
        change.State = KE_PROCESSOR_ADD_COMPLETE_NOTIFY;
        change.Status = STATUS_SUCCESS;
        for (ULONG i = 0; i < count; i++) {
            change.NtNumber = i;
            change.ProcNumber.Group = index_group(i);
            change.ProcNumber.Number = (UCHAR)index_bit(i);
            routine(context, &change, &status);
        }
    }
    ExReleaseFastMutex(&g_processor_change_lock);
    return registration;
}

void NTAPI KeDeregisterProcessorChangeCallback(PVOID registration)
{
    ExUnregisterCallback(registration);
}

/* ------------------------------------------------------------------ counts */

/* the idle and the whole time of the processor in clock ticks, as the idle thread and the prcb count them. */
static void processor_ticks(PKPRCB prcb, ULONG64 *idle, ULONG64 *total)
{
    ULONG64 now = KiQueryInterruptTime(), busy = prcb->KernelTime + prcb->UserTime;
    ULONG64 idle_time = now > busy ? now - busy : 0;
    *idle = idle_time / KI_CLOCK_TICK_HNS;
    *total = (busy + idle_time) / KI_CLOCK_TICK_HNS;
}

void NTAPI ExGetCurrentProcessorCounts(PULONG idle, PULONG kernel_and_user, PULONG number)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    ULONG64 idle_ticks, total;
    processor_ticks(prcb, &idle_ticks, &total);
    *idle = (ULONG)idle_ticks;
    *kernel_and_user = (ULONG)total;
    *number = prcb->Number;
}

void NTAPI ExGetCurrentProcessorCpuUsage(PULONG usage)
{
    ULONG64 idle, total;
    processor_ticks(KeGetCurrentPrcb(), &idle, &total);
    *usage = total ? (ULONG)(100 - 100 * idle / total) : 0;
}

/* the PF_ features of the shared page, which has the first 64; mime sets none past them. */
BOOLEAN NTAPI ExIsProcessorFeaturePresent(ULONG feature)
{
    return feature < 64 ? SharedUserData->ProcessorFeatures[feature] : FALSE;
}
