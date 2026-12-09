#include "../../ntos.h"
#include "ktrap.h"

MIME_STATIC_ASSERT(offsetof(KTHREAD, ForeignKept) == KTHREAD_FOREIGN_KEPT, "KTHREAD_FOREIGN_KEPT");

/*
 * drivers mime did not build, those of other makers: their imports of mime's code go through a stub per export.
 *
 * the system threads such a driver starts run its code without the kernel lock. its calls take the lock on the way
 * in and let it go on the way out, but for the exports that touch nothing the lock guards. the lock is kept while the
 * driver is at dispatch level or has interrupts off, which keeps its spin locks the kernel lock's as everywhere else.
 * an interrupt or a fault in its code takes the lock to its end, see KiTrapCommon.
 */
#define FOREIGN_RECORDS 1024
#define FOREIGN_STUB 32
#define FOREIGN_IMAGES 8

#define FOREIGN_FREE 1

typedef struct _KI_FOREIGN_IMPORT {
    PVOID Target;  /* read by KiForeignCall at 0. */
    ULONG64 Flags; /* at 8. */
    PVOID Export;
} KI_FOREIGN_IMPORT;

extern char KiForeignCall[], KiForeignReturn[];
LONG_PTR FASTCALL KiForeignDereference(PVOID object);

/* exports that touch nothing the kernel lock guards: reads of a thread or a process, references, ids and strings. */
static const char *const g_free[] = {
    "PsLookupThreadByThreadId", "PsLookupProcessByProcessId", "ObfReferenceObject", "ObfDereferenceObject",
    "PsGetThreadProcessId", "PsGetCurrentProcessId", "PsGetCurrentThreadId", "PsGetProcessId",
    "PsGetProcessInheritedFromUniqueProcessId", "IoGetCurrentProcess", "PsGetProcessImageFileName",
    "PsGetThreadProcess", "_stricmp", "_strnicmp", "wcsncmp", "RtlInitUnicodeString", "RtlInitAnsiString",
};

/* exports with a calling convention of their own, or that work on their caller's frame: no stub between. */
static const char *const g_direct[] = {
    "__chkstk", "_chkstk", "_alloca_probe", "_setjmp", "_setjmpex", "setjmp", "longjmp", "RtlCaptureContext",
    "RtlCaptureContext2", "RtlRestoreContext", "RtlVirtualUnwind", "RtlLookupFunctionEntry",
};

static KI_FOREIGN_IMPORT *g_records;
static ULONG64 g_stub_pages[FOREIGN_RECORDS * FOREIGN_STUB / PAGE_SIZE];
static PUCHAR g_stubs;
static ULONG g_count;
static struct {
    ULONG_PTR Start, End;
} g_images[FOREIGN_IMAGES];
static ULONG g_image_count;

void KiNoteForeignImage(PVOID base, SIZE_T size)
{
    if (g_image_count < FOREIGN_IMAGES) {
        g_images[g_image_count].Start = (ULONG_PTR)base;
        g_images[g_image_count].End = (ULONG_PTR)base + size;
        __atomic_store_n(&g_image_count, g_image_count + 1, __ATOMIC_RELEASE);
    }
}

BOOLEAN KiIsForeignCode(ULONG_PTR pc)
{
    ULONG n = __atomic_load_n(&g_image_count, __ATOMIC_ACQUIRE);
    for (ULONG i = 0; i < n; i++)
        if (pc >= g_images[i].Start && pc < g_images[i].End)
            return TRUE;
    return FALSE;
}

/* an export may be data, as PsProcessType is: only code gets a stub. */
static BOOLEAN is_code(PVOID target)
{
    PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)target);
    if (!m)
        return FALSE;
    PUCHAR base = m->DllBase;
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(base + ((PIMAGE_DOS_HEADER)base)->e_lfanew);
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    ULONG rva = (ULONG)((PUCHAR)target - base);
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        ULONG size = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (rva >= sec[i].VirtualAddress && rva - sec[i].VirtualAddress < size)
            return (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
    }
    return FALSE;
}

static BOOLEAN make_room(void)
{
    if (g_records)
        return TRUE;
    KI_FOREIGN_IMPORT *records =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*records) * FOREIGN_RECORDS, KI_TAG('K', 'i', 'F', 'r'));
    PUCHAR stubs = MmAllocateSystemVa(RTL_NUMBER_OF(g_stub_pages));
    if (!records || !stubs)
        return FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_stub_pages); i++) {
        g_stub_pages[i] = MmAllocatePage();
        if (!g_stub_pages[i])
            return FALSE;
        memset(HalPhysmap(g_stub_pages[i]), 0xCC, PAGE_SIZE);
        MiMapPage(MiKernelRoot(), (ULONG_PTR)stubs + i * PAGE_SIZE, g_stub_pages[i], MM_KERNEL_RX);
    }
    g_stubs = stubs;
    g_records = records;
    return TRUE;
}

/* what a foreign driver calls for an export: its stub, or the export itself when it is data or there is no room. */
PVOID KiForeignImport(PVOID target, const char *name)
{
    if (!target || !is_code(target) || !make_room())
        return target;
    for (ULONG k = 0; k < RTL_NUMBER_OF(g_direct); k++)
        if (!strcmp(name, g_direct[k]))
            return target;
    for (ULONG i = 0; i < g_count; i++)
        if (g_records[i].Export == target)
            return g_stubs + i * FOREIGN_STUB;
    if (g_count == FOREIGN_RECORDS)
        return target;
    ULONG i = g_count;
    KI_FOREIGN_IMPORT *r = &g_records[i];
    r->Target = r->Export = target;
    r->Flags = 0;
    for (ULONG k = 0; k < RTL_NUMBER_OF(g_free); k++)
        if (!strcmp(name, g_free[k]))
            r->Flags = FOREIGN_FREE;
    /* the last reference ends the object, which is the kernel lock's work. */
    if (!strcmp(name, "ObfDereferenceObject"))
        r->Target = (PVOID)KiForeignDereference;
    /* mov r11, record; jmp [rip]; the address of KiForeignCall. the stub page is written through the physmap. */
    PUCHAR w = (PUCHAR)HalPhysmap(g_stub_pages[i * FOREIGN_STUB / PAGE_SIZE]) + i * FOREIGN_STUB % PAGE_SIZE;
    w[0] = 0x49;
    w[1] = 0xBB;
    *(ULONG64 *)(w + 2) = (ULONG64)r;
    w[10] = 0xFF;
    w[11] = 0x25;
    *(LONG *)(w + 12) = 0;
    *(ULONG64 *)(w + 16) = (ULONG64)KiForeignCall;
    __atomic_store_n(&g_count, i + 1, __ATOMIC_RELEASE);
    return g_stubs + i * FOREIGN_STUB;
}

/*
 * the way into an export for a driver's code that runs without the kernel lock, from KiForeignCallLocked: the
 * arguments past the fourth are copied into its frame, and the lock is taken. TRUE when the call is to let it go.
 * a call made at dispatch level or with interrupts off left it held, and this call takes it over.
 */
/* a frame that holds the lock for a thread without it, newest last. those past eight are counted only. */
static void push_frame(PKTHREAD thread, ULONG_PTR frame)
{
    if (thread->ForeignCount < RTL_NUMBER_OF(thread->ForeignFrames))
        thread->ForeignFrames[thread->ForeignCount] = frame;
    if (thread->ForeignCount < 0xFF)
        thread->ForeignCount++;
}

static void pop_frame(PKTHREAD thread)
{
    if (thread->ForeignCount)
        thread->ForeignCount--;
}

ULONG64 KiForeignEnter(ULONG64 *to, const ULONG64 *from)
{
    PKTHREAD thread = KiCurrentThread();
    if (to) {
        ULONG64 top = (ULONG64)thread->InitialStack;
        for (ULONG i = 0; i < 16 && ((ULONG64)from >= top || (ULONG64)(from + i + 1) <= top); i++)
            to[i] = from[i];
    }
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    ULONG64 took = 0;
    /* a routine of a generic call runs above dispatch level on every processor while its caller holds the lock. */
    if (pcr->Irql > DISPATCH_LEVEL && KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
        KiRestoreInterrupts(s);
        return 0;
    }
    if (KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
        pcr->UserMode = 0;
        KiAcquireKernelLock();
        took = 1;
    } else if (thread->ForeignKept) {
        thread->ForeignKept = FALSE;
        took = 1;
    }
    if (took)
        push_frame(thread, to ? (ULONG_PTR)to : (ULONG_PTR)__builtin_frame_address(0));
    KiRestoreInterrupts(s);
    return took;
}

/* the way out: the lock goes as on a return to user mode, unless the driver is at dispatch level or masked. */
void KiForeignLeave(ULONG64 took)
{
    if (!took)
        return;
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    pop_frame(pcr->Prcb.CurrentThread);
    if (KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
        if (pcr->Irql >= DISPATCH_LEVEL || !(s & 0x200)) {
            pcr->Prcb.CurrentThread->ForeignKept = TRUE;
        } else {
            if (pcr->FlushPending)
                KiSettleTlbFlush();
            __atomic_store_n(&pcr->UserMode, 1, __ATOMIC_SEQ_CST);
            KiReleaseKernelLock();
        }
    }
    KiRestoreInterrupts(s);
}

/* the end of an interrupt or a fault taken in a driver's code without the lock, from KiExceptionExit. */
void KiForeignTrapTaken(PKTRAP_FRAME frame)
{
    push_frame(KiCurrentThread(), (ULONG_PTR)frame);
}

void KiForeignTrapExit(void)
{
    PKPCR pcr = KeGetPcr();
    pop_frame(pcr->Prcb.CurrentThread);
    if (KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number)
        return;
    if (pcr->FlushPending)
        KiSettleTlbFlush();
    __atomic_store_n(&pcr->UserMode, 1, __ATOMIC_SEQ_CST);
    KiReleaseKernelLock();
}

LONG_PTR FASTCALL KiForeignDereference(PVOID object)
{
    if (ObDereferenceObjectFast(object))
        return 1;
    ULONG64 took = KiForeignEnter(nullptr, nullptr);
    LONG_PTR count = ObfDereferenceObject(object);
    KiForeignLeave(took);
    return count;
}

/*
 * an exception handled in a driver's code goes on in it from RtlRestoreContext, past the frames that took the lock
 * for the fault and for the calls between. with none of them left, the driver's code is back to running without it.
 */
void KiForeignRestore(PCONTEXT context)
{
    PKTHREAD thread = KiCurrentThread();
    if (!thread || !thread->ForeignUnlocked)
        return;
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    ULONG recorded = thread->ForeignCount < RTL_NUMBER_OF(thread->ForeignFrames) ? thread->ForeignCount
                                                                                 : RTL_NUMBER_OF(thread->ForeignFrames);
    /* frames are pushed going down the stack: those below the resumed one are being unwound. */
    if (recorded && thread->ForeignFrames[recorded - 1] < context->Rsp)
        thread->ForeignCount = (UCHAR)recorded;
    while (thread->ForeignCount && thread->ForeignCount <= RTL_NUMBER_OF(thread->ForeignFrames) &&
           thread->ForeignFrames[thread->ForeignCount - 1] < context->Rsp)
        thread->ForeignCount--;
    if (!thread->ForeignCount && KiIsForeignCode(context->Rip) && KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
        if (pcr->Irql < DISPATCH_LEVEL && (context->EFlags & 0x200)) {
            thread->ForeignKept = FALSE;
            if (pcr->FlushPending)
                KiSettleTlbFlush();
            __atomic_store_n(&pcr->UserMode, 1, __ATOMIC_SEQ_CST);
            KiReleaseKernelLock();
        } else {
            thread->ForeignKept = TRUE;
        }
    }
    KiRestoreInterrupts(s);
}

/* a system thread of a foreign driver, from KiThreadStartupC: its code runs without the kernel lock. */
void KiForeignRun(PKSTART_ROUTINE routine, PVOID context)
{
    PKTHREAD thread = KiCurrentThread();
    thread->ForeignCount = 0;
    thread->ForeignUnlocked = TRUE;
    ULONG64 s = KiDisableInterrupts();
    if (KeGetPcr()->FlushPending)
        KiSettleTlbFlush();
    __atomic_store_n(&KeGetPcr()->UserMode, 1, __ATOMIC_SEQ_CST);
    KiReleaseKernelLock();
    KiRestoreInterrupts(s);
    routine(context);
    KiForeignEnter(nullptr, nullptr);
    thread->ForeignUnlocked = FALSE;
    thread->ForeignKept = FALSE;
    thread->ForeignCount = 0;
}

/* the caller of an export is a foreign driver when the export was reached through KiForeignCallLocked. */
BOOLEAN KiIsForeignCaller(ULONG_PTR return_address)
{
    return KiIsForeignCode(return_address) || return_address == (ULONG_PTR)KiForeignReturn;
}

/*
 * a driver's code that raises the irql itself reaches the spin locks without a stub, as through a pointer it found by
 * name: the lock is taken with the raise and kept until the level is back below dispatch.
 */
void KiForeignRaiseIrql(void)
{
    PKPCR pcr = KeGetPcr();
    PKTHREAD thread = pcr->Prcb.CurrentThread;
    if (thread && thread->ForeignUnlocked && KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
        pcr->UserMode = 0;
        KiAcquireKernelLock();
        thread->ForeignKept = TRUE;
    }
}

void KiForeignLowerIrql(void)
{
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    PKTHREAD thread = pcr->Prcb.CurrentThread;
    if (pcr->Irql < DISPATCH_LEVEL && thread && thread->ForeignKept && !thread->ForeignCount && (s & 0x200) &&
        KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
        thread->ForeignKept = FALSE;
        if (pcr->FlushPending)
            KiSettleTlbFlush();
        __atomic_store_n(&pcr->UserMode, 1, __ATOMIC_SEQ_CST);
        KiReleaseKernelLock();
    }
    KiRestoreInterrupts(s);
}
