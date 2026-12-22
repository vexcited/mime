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
#define FOREIGN_RECORDS 16384
#define FOREIGN_HASH_SLOTS 32768u
#define FOREIGN_STUB 32
#define FOREIGN_IMAGES 8

#define FOREIGN_FREE 1

typedef struct _KI_FOREIGN_IMPORT {
    PVOID Target;  /* read by KiForeignCall at 0. */
    ULONG64 Flags; /* at 8. */
    PVOID Export;
    char Name[48];
} KI_FOREIGN_IMPORT;

extern char KiForeignCall[], KiForeignReturn[];
LONG_PTR FASTCALL KiForeignDereference(PVOID object);

/* exports that touch nothing the kernel lock guards: reads of a thread or a process, references, ids and strings. */
static ULONG foreign_name_hash(const char *name)
{
  ULONG h = 0x811C9DC5u;
  for (; *name; name++) {
    h ^= (UCHAR)*name;
    h *= 0x01000193u;
  }
  return h;
}

static const ULONG g_free_hashes[] = {
  0x0D69A65Au, 0x2E6C03B2u, 0x3D0659B8u, 0x5BC54B45u, 0x75677988u,
  0xAF31E1C7u, 0xB214C7B4u, 0x2DD638D8u, 0xAD9B1012u, 0xB57AB5A1u,
  0x79F53F8Fu, 0x59DBAB1Du, 0xE365486Au, 0xD1CCBF41u, 0xA3924DC0u,
  0x4E1F94A6u, 0x8CC59FCDu, 0xA225B020u, 0x2E30ACEEu, 0xF79675EBu,
  0x8925557Cu, 0x335F2AF9u, 0x2CB0ACA3u, 0x9C985749u, 0x3336E7A9u,
  0xBAD3EB5Fu, 0x8D311FCCu, 0xC473E0F2u, 0x9379037Fu, 0x5B7C5903u,
  0xFF157AC8u, 0x203D3EF9u, 0x53C4098Bu, 0x69626869u, 0x2F03D7E6u,
  0xAA3A46ABu, 0xF8CB1AC8u, 0x5EE697AFu, 0x40C80024u, 0xAC260CC3u,
  0x39620F0Fu, 0x3376500Fu, 0x30B8BF39u, 0xA45CEC64u, 0x01081B8Bu,
  0xCB80CC06u, 0xAF3CAA0Au, 0x58BA3D97u, 0x9D367094u, 0x9DE3C256u,
  0x2DDF3D9Cu, 0x3B2C5B30u, 0xA4E39B3Bu, 0x28976CE8u, 0x8FF437BAu,
};

/* exports with a calling convention of their own, or that work on their caller's frame: no stub between. */
static const char *const g_direct[] = {
    "__chkstk", "_chkstk", "_alloca_probe", "_setjmp", "_setjmpex", "setjmp", "longjmp", "RtlCaptureContext",
    "RtlCaptureContext2", "RtlRestoreContext", "RtlVirtualUnwind", "RtlLookupFunctionEntry",
};

static KI_FOREIGN_IMPORT *g_records;
static ULONG64 g_stub_pages[FOREIGN_RECORDS * FOREIGN_STUB / PAGE_SIZE];
static USHORT *g_export_hash;
static PUCHAR g_stubs;
static ULONG g_count;
static struct {
    ULONG_PTR Start, End;
} g_images[FOREIGN_IMAGES];
static ULONG g_image_count;
static BOOLEAN g_driver_loaded;

/* mime's own drivers that call back through the stubs are noted too. */
void KiNoteForeignImage(PVOID base, SIZE_T size, BOOLEAN rom_file)
{
    if (!rom_file && !g_driver_loaded) {
        g_driver_loaded = TRUE;
        KiCanonicalizeSleepingStacks();
    }
    if (g_image_count < FOREIGN_IMAGES) {
        g_images[g_image_count].Start = (ULONG_PTR)base;
        g_images[g_image_count].End = (ULONG_PTR)base + size;
        __atomic_store_n(&g_image_count, g_image_count + 1, __ATOMIC_RELEASE);
    }
}

BOOLEAN KiForeignDriverLoaded(void)
{
    return g_driver_loaded;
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
  KI_FOREIGN_IMPORT *records = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*records) * FOREIGN_RECORDS,
    KI_TAG('K', 'i', 'F', 'r'));
  USHORT *hash = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*hash) * FOREIGN_HASH_SLOTS,
    KI_TAG('K', 'i', 'F', 'r'));
  PUCHAR stubs = MmAllocateSystemVa(RTL_NUMBER_OF(g_stub_pages));
  if (!records || !hash || !stubs)
    return FALSE;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_stub_pages); i++) {
    g_stub_pages[i] = MmAllocatePage();
    if (!g_stub_pages[i])
      return FALSE;
    memset(HalPhysmap(g_stub_pages[i]), 0xCC, PAGE_SIZE);
    MiMapPage(MiKernelRoot(), (ULONG_PTR)stubs + i * PAGE_SIZE,
              g_stub_pages[i], MM_KERNEL_RX);
  }
  g_stubs = stubs;
  g_export_hash = hash;
  g_records = records;
  return TRUE;
}

static ULONG foreign_hash_slot(ULONG_PTR addr)
{
  return (ULONG)(((addr * 0x9E3779B97F4A7C15ull) >> 49) &
                 (FOREIGN_HASH_SLOTS - 1u));
}

PVOID KiForeignStubTarget(ULONG_PTR pc)
{
  if (!g_stubs || !g_records)
    return nullptr;
  ULONG count = __atomic_load_n(&g_count, __ATOMIC_ACQUIRE);
  ULONG_PTR start = (ULONG_PTR)g_stubs;
  ULONG_PTR end = start + (ULONG_PTR)count * FOREIGN_STUB;
  if (pc < start || pc >= end)
    return nullptr;
  ULONG idx = (ULONG)((pc - start) / FOREIGN_STUB);
  return g_records[idx].Export;
}

const char *KiForeignStubName(ULONG_PTR pc)
{
  if (!g_stubs || !g_records)
    return "";
  ULONG count = __atomic_load_n(&g_count, __ATOMIC_ACQUIRE);
  ULONG_PTR start = (ULONG_PTR)g_stubs;
  ULONG_PTR end = start + (ULONG_PTR)count * FOREIGN_STUB;
  if (pc < start || pc >= end)
    return "";
  ULONG idx = (ULONG)((pc - start) / FOREIGN_STUB);
  return g_records[idx].Name;
}

/* what a foreign driver calls for an export: its stub, or the export itself when it is data or there is no room. */
PVOID KiForeignImport(PVOID target, const char *name)
{
  if (!name)
    name = "";
  if (!target || !is_code(target) || !make_room())
    return target;
  for (ULONG k = 0; k < RTL_NUMBER_OF(g_direct); k++) {
    if (!strcmp(name, g_direct[k]))
      return target;
  }
  ULONG slot = foreign_hash_slot((ULONG_PTR)target);
  for (ULONG probe = 0; probe < FOREIGN_HASH_SLOTS; probe++) {
    USHORT idx = g_export_hash[slot];
    if (!idx)
      break;
    if (g_records[idx - 1u].Export == target)
      return g_stubs + (ULONG)(idx - 1u) * FOREIGN_STUB;
    slot = (slot + 1u) & (FOREIGN_HASH_SLOTS - 1u);
  }
  if (g_count == FOREIGN_RECORDS)
    return target;
  ULONG i = g_count;
  KI_FOREIGN_IMPORT *r = &g_records[i];
  r->Target = r->Export = target;
  r->Flags = 0;
  ULONG nlen = 0;
  while (name[nlen] && nlen + 1 < sizeof(r->Name)) {
    r->Name[nlen] = name[nlen];
    nlen++;
  }
  r->Name[nlen] = 0;
  ULONG nh = foreign_name_hash(name);
  for (ULONG k = 0; k < RTL_NUMBER_OF(g_free_hashes); k++) {
    if (nh == g_free_hashes[k]) {
      r->Flags = FOREIGN_FREE;
      break;
    }
  }
  if (!strcmp(name, "ObfDereferenceObject"))
    r->Target = (PVOID)KiForeignDereference;
  PUCHAR w = (PUCHAR)HalPhysmap(g_stub_pages[i * FOREIGN_STUB / PAGE_SIZE]) +
             i * FOREIGN_STUB % PAGE_SIZE;
  w[0] = 0x49;
  w[1] = 0xBB;
  *(ULONG64 *)(w + 2) = (ULONG64)r;
  w[10] = 0xFF;
  w[11] = 0x25;
  *(LONG *)(w + 12) = 0;
  *(ULONG64 *)(w + 16) = (ULONG64)KiForeignCall;
  __atomic_store_n(&g_count, i + 1, __ATOMIC_RELEASE);
  g_export_hash[slot] = (USHORT)(i + 1u);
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

/* interrupts off. UserMode is set before FlushPending is read, as in KiFastServiceExit. */
static void release_lock(PKPCR pcr)
{
  __atomic_store_n(&pcr->UserMode, 1, __ATOMIC_SEQ_CST);
  if (pcr->FlushPending)
    KiSettleTlbFlush();
  KiReleaseKernelLock();
}

/* the way out: the lock goes as on a return to user mode, unless the driver is at dispatch level or masked. */
void KiForeignLeave(ULONG64 took)
{
    if (!took)
        return;
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    PKTHREAD thread = pcr->Prcb.CurrentThread;
    pop_frame(thread);
    if (KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
        if (pcr->Irql >= DISPATCH_LEVEL || !(s & 0x200)) {
            /* any other thread lets go of the lock at the end of its service, and the mark would outlive it. */
            thread->ForeignKept = thread->ForeignUnlocked;
        } else {
            release_lock(pcr);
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
    release_lock(pcr);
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
            release_lock(pcr);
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
    release_lock(KeGetPcr());
    KiRestoreInterrupts(s);
    routine(context);
    KiForeignEnter(nullptr, nullptr);
    thread->ForeignUnlocked = FALSE;
    thread->ForeignKept = FALSE;
    thread->ForeignCount = 0;
}

/*
 * a routine a driver's thread handed to an export runs without the kernel lock,
 * as the thread does. for exports that hold nothing else across the call.
 */
BOOLEAN KiForeignUnlock(PVOID routine)
{
  PKTHREAD thread = KiCurrentThread();
  if (!thread || !thread->ForeignUnlocked ||
      !KiIsForeignCode((ULONG_PTR)routine))
    return FALSE;

  ULONG64 s = KiDisableInterrupts();
  PKPCR pcr = KeGetPcr();
  BOOLEAN unlock = (s & 0x200) && pcr->Irql < DISPATCH_LEVEL &&
    KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number;
  if (unlock)
    release_lock(pcr);
  KiRestoreInterrupts(s);
  return unlock;
}

/* the routine may have left the lock held, as with a fault it handled. */
void KiForeignRelock(BOOLEAN unlocked)
{
  if (!unlocked)
    return;

  ULONG64 s = KiDisableInterrupts();
  PKPCR pcr = KeGetPcr();
  if (KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
    pcr->UserMode = 0;
    KiAcquireKernelLock();
  }
  pcr->Prcb.CurrentThread->ForeignKept = FALSE;
  KiRestoreInterrupts(s);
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
        release_lock(pcr);
    }
    KiRestoreInterrupts(s);
}
