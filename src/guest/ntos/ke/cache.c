#include "../ntos.h"

/* devices see memory through the caches of the processors until one reports it does not, see KeFlushIoBuffers. */
static volatile BOOLEAN g_fully_coherent = TRUE;

#define TOPO_MAX_CACHES 8

/* the smallest line, which a flush by address steps by, and the largest line and cache. */
static void cache_geometry(ULONG *smallest_line, ULONG *largest_line, ULONG *largest_size)
{
    KI_CACHE caches[TOPO_MAX_CACHES];
    ULONG count = KiQueryCaches(caches, TOPO_MAX_CACHES);
    ULONG small = 0, line = 0, size = 0;
    for (ULONG i = 0; i < count; i++) {
        if (!small || caches[i].LineSize < small)
            small = caches[i].LineSize;
        if (caches[i].LineSize > line)
            line = caches[i].LineSize;
        if (caches[i].Size > size)
            size = caches[i].Size;
    }
    if (smallest_line)
        *smallest_line = small ? small : 64;
    if (largest_line)
        *largest_line = line ? line : 64;
    if (largest_size)
        *largest_size = size;
}

ULONG NTAPI KeGetRecommendedSharedDataAlignment(void)
{
    ULONG line;
    cache_geometry(nullptr, &line, nullptr);
    return line;
}

void NTAPI KeReportCacheIncoherentDevice(void)
{
    g_fully_coherent = FALSE;
}

BOOLEAN NTAPI KeSystemFullyCacheCoherent(void)
{
    return g_fully_coherent;
}

/* the caches of this processor written back and emptied. */
static void sweep_local(void)
{
#ifdef __x86_64__
    __asm__ volatile("wbinvd" ::: "memory");
#else
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

void NTAPI KeSweepLocalCaches(void)
{
    sweep_local();
}

typedef ULONG_PTR(NTAPI *PKIPI_BROADCAST_WORKER)(ULONG_PTR argument);
ULONG_PTR NTAPI KeIpiGenericCall(PKIPI_BROADCAST_WORKER worker, ULONG_PTR argument);

static ULONG_PTR NTAPI sweep_worker(ULONG_PTR argument)
{
    sweep_local();
    return 0;
}

/* every processor sweeps its caches at once. */
BOOLEAN NTAPI KeInvalidateAllCaches(void)
{
    if (KeNumberProcessors <= 1)
        sweep_local();
    else
        KeIpiGenericCall(sweep_worker, 0);
    return TRUE;
}

/* the lines of the range written back and dropped from the caches of every processor, which see each other's. */
void NTAPI KeInvalidateRangeAllCachesNoIpi(PVOID base, ULONG length)
{
    ULONG line;
    cache_geometry(&line, nullptr, nullptr);
    ULONG_PTR at = (ULONG_PTR)base & ~(ULONG_PTR)(line - 1), end = (ULONG_PTR)base + length;
#ifdef __x86_64__
    __asm__ volatile("mfence" ::: "memory");
    for (; at < end; at += line)
        __asm__ volatile("clflush (%0)" ::"r"(at) : "memory");
    __asm__ volatile("mfence" ::: "memory");
#else
    for (; at < end; at += line)
        __asm__ volatile("dc civac, %0" ::"r"(at) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

void NTAPI KeInvalidateRangeAllCaches(PVOID base, ULONG length)
{
    ULONG largest;
    cache_geometry(nullptr, nullptr, &largest);
    if (length >= largest)
        KeInvalidateAllCaches();
    else
        KeInvalidateRangeAllCachesNoIpi(base, length);
}

/*
 * before a transfer: nothing while every device is coherent with the caches. otherwise the buffer is flushed by
 * address through its system mapping, or the caches swept whole for a dma transfer that has none.
 */
void NTAPI KeFlushIoBuffers(PMDL mdl, BOOLEAN read_operation, BOOLEAN dma_operation)
{
    if (g_fully_coherent || (!read_operation && !dma_operation))
        return;
    PVOID va;
    if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
        va = mdl->MappedSystemVa;
    else
        va = MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr, FALSE, 0x40000020);
    if (va)
        KeInvalidateRangeAllCaches(va, mdl->ByteCount);
    else if (dma_operation)
        KeInvalidateAllCaches();
}

/* ------------------------------------------------------------------ extended state */

/* XSTATE_SAVE of the x64 wdk, with its XSTATE_CONTEXT. */
typedef struct _KI_XSTATE_SAVE {
    struct _KI_XSTATE_SAVE *Prev;
    PKTHREAD Thread;
    UCHAR Level;
    ULONG64 Mask;
    ULONG Length;
    ULONG Reserved1;
    PVOID Area;
    PVOID Buffer;
} KI_XSTATE_SAVE;
MIME_STATIC_ASSERT(offsetof(KI_XSTATE_SAVE, Mask) == 0x18, "XSTATE_SAVE");
MIME_STATIC_ASSERT(offsetof(KI_XSTATE_SAVE, Area) == 0x28, "XSTATE_SAVE");
MIME_STATIC_ASSERT(sizeof(KI_XSTATE_SAVE) == 0x38, "XSTATE_SAVE");

#define INVALID_EXTENDED_PROCESSOR_STATE 0x131

/* the level a save is made at: 0 at passive, the irql above it otherwise. */
static UCHAR save_level(void)
{
    KIRQL irql = KeGetCurrentIrql();
    if (irql > DISPATCH_LEVEL)
        KeBugCheckEx(INVALID_EXTENDED_PROCESSOR_STATE, 1, irql, 0, 0);
    return irql ? (UCHAR)(irql + 1) : 0;
}

#ifdef __x86_64__
/*
 * the extended state beyond the legacy one the mask asks for is saved to an area of its own, with every feature the
 * processor has enabled as windows does, and loaded back by the restore.
 */
NTSTATUS NTAPI KeSaveExtendedProcessorState(ULONG64 mask, KI_XSTATE_SAVE *save)
{
    if (KiXsaveMask ? (mask & ~KiXsaveMask) != 0 : (mask & ~3ull) != 0)
        KeBugCheckEx(INVALID_EXTENDED_PROCESSOR_STATE, 0, KiXsaveMask != 0, (ULONG)mask, (ULONG)(mask >> 32));
    UCHAR level = save_level();
    ULONG64 saved = (mask | KiXsaveMask) & ~3ull;
    save->Length = 0;
    save->Reserved1 = 0;
    save->Area = nullptr;
    save->Buffer = nullptr;
    if (saved) {
        PUCHAR buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, KiXsaveSize + 64, KI_TAG('K', 'e', 'X', 's'));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        PUCHAR area = (PUCHAR)(((ULONG_PTR)buffer + 63) & ~(ULONG_PTR)63);
        memset(area, 0, KiXsaveSize);
        __asm__ volatile("xsave64 (%0)" ::"r"(area), "a"((ULONG)saved), "d"((ULONG)(saved >> 32)) : "memory");
        save->Buffer = buffer;
        save->Area = area;
        save->Length = KiXsaveSize;
    }
    save->Prev = nullptr;
    save->Thread = KiCurrentThread();
    save->Level = level;
    save->Mask = saved;
    return STATUS_SUCCESS;
}

void NTAPI KeRestoreExtendedProcessorState(KI_XSTATE_SAVE *save)
{
    UCHAR level = save_level();
    if (save->Level != level)
        KeBugCheckEx(INVALID_EXTENDED_PROCESSOR_STATE, 4, save->Level, level, 0);
    if (save->Thread != KiCurrentThread())
        KeBugCheckEx(INVALID_EXTENDED_PROCESSOR_STATE, 3, (ULONG_PTR)save->Thread, (ULONG_PTR)KiCurrentThread(), 0);
    ULONG64 mask = save->Mask;
    if (mask && save->Area) {
        PUCHAR area = save->Area;
        /* the avx state without sse keeps the control word the code that ran meanwhile set, as windows does. */
        if ((mask & 6) == 4) {
            ULONG csr, kept;
            memcpy(&kept, area + 24, sizeof(kept));
            __asm__ volatile("stmxcsr %0" : "=m"(csr));
            memcpy(area + 24, &csr, sizeof(csr));
            __asm__ volatile("xrstor64 (%0)" ::"r"(area), "a"((ULONG)mask), "d"((ULONG)(mask >> 32)) : "memory");
            memcpy(area + 24, &kept, sizeof(kept));
        } else {
            __asm__ volatile("xrstor64 (%0)" ::"r"(area), "a"((ULONG)mask), "d"((ULONG)(mask >> 32)) : "memory");
        }
    }
    if (save->Buffer)
        ExFreePool(save->Buffer);
    save->Buffer = nullptr;
    save->Area = nullptr;
}
#else
/* the floating point registers are the thread's on arm64, kept by the switch: there is no other state to save. */
NTSTATUS NTAPI KeSaveExtendedProcessorState(ULONG64 mask, KI_XSTATE_SAVE *save)
{
    memset(save, 0, sizeof(*save));
    save->Thread = KiCurrentThread();
    save->Level = save_level();
    return STATUS_SUCCESS;
}

void NTAPI KeRestoreExtendedProcessorState(KI_XSTATE_SAVE *save)
{
    UCHAR level = save_level();
    if (save->Level != level)
        KeBugCheckEx(INVALID_EXTENDED_PROCESSOR_STATE, 4, save->Level, level, 0);
    if (save->Thread != KiCurrentThread())
        KeBugCheckEx(INVALID_EXTENDED_PROCESSOR_STATE, 3, (ULONG_PTR)save->Thread, (ULONG_PTR)KiCurrentThread(), 0);
}
#endif

/*
 * what the root partition does before it runs a virtual processor, by the speculation controls it keeps. with none
 * of them on, as here, it has nothing to change; a process that asks is told its branch state is not separated.
 */
void NTAPI KePrepareToDispatchVirtualProcessor(BOOLEAN process, PBOOLEAN flushed, PBOOLEAN unseparated,
                                               PBOOLEAN pairing, PBOOLEAN spec_ctrl_changed, PULONG64 spec_ctrl)
{
    *flushed = FALSE;
    *unseparated = FALSE;
    *pairing = FALSE;
    *spec_ctrl_changed = FALSE;
    *spec_ctrl = 0;
    if (process)
        *unseparated = TRUE;
}

/* the auxiliary counter of the hal, through the routines of its private table. */
extern struct {
    ULONG Version;
    PVOID Routines[162];
} HalPrivateDispatchTable;

#define HAL_PERFORMANCE_TO_AUXILIARY 113
#define HAL_AUXILIARY_TO_PERFORMANCE 114
#define HAL_AUXILIARY_FREQUENCY 115

typedef NTSTATUS(NTAPI *PKI_CONVERT_COUNTER)(ULONG64 value, PULONG64 converted, PULONG64 error);

NTSTATUS NTAPI KeQueryAuxiliaryCounterFrequency(PULONG64 frequency)
{
    return ((NTSTATUS(NTAPI *)(PULONG64))HalPrivateDispatchTable.Routines[HAL_AUXILIARY_FREQUENCY])(frequency);
}

NTSTATUS NTAPI KeConvertAuxiliaryCounterToPerformanceCounter(ULONG64 value, PULONG64 converted, PULONG64 error)
{
    return ((PKI_CONVERT_COUNTER)HalPrivateDispatchTable.Routines[HAL_AUXILIARY_TO_PERFORMANCE])(value, converted,
                                                                                                 error);
}

NTSTATUS NTAPI KeConvertPerformanceCounterToAuxiliaryCounter(ULONG64 value, PULONG64 converted, PULONG64 error)
{
    return ((PKI_CONVERT_COUNTER)HalPrivateDispatchTable.Routines[HAL_PERFORMANCE_TO_AUXILIARY])(value, converted,
                                                                                                 error);
}
