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
#define FOREIGN_FIRST_IMAGES 64u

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
  0x46B96C91u,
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
/* a free slot has no Base. g_image_count is the most slots ever in use. */
typedef struct _KI_FOREIGN_IMAGE {
  ULONG_PTR Base;
  SIZE_T Size;
} KI_FOREIGN_IMAGE;

static KI_FOREIGN_IMAGE g_first_images[FOREIGN_FIRST_IMAGES];
static KI_FOREIGN_IMAGE *g_images = g_first_images;
static ULONG g_image_room = FOREIGN_FIRST_IMAGES;
static ULONG g_image_count;
static volatile LONG g_images_lock;
static BOOLEAN g_driver_loaded;

/* g_images_lock held. FALSE when the table is full. */
static BOOLEAN place_image(ULONG_PTR base, SIZE_T size)
{
  ULONG count = g_image_count;
  ULONG slot = count;
  for (ULONG i = 0; i < count; i++) {
    if (g_images[i].Base == base) {
      slot = i;
      break;
    }
    if (!g_images[i].Base && slot == count)
      slot = i;
  }
  if (slot == g_image_room)
    return FALSE;
  __atomic_store_n(&g_images[slot].Size, size, __ATOMIC_RELEASE);
  __atomic_store_n(&g_images[slot].Base, base, __ATOMIC_RELEASE);
  if (slot == count)
    __atomic_store_n(&g_image_count, count + 1, __ATOMIC_RELEASE);
  return TRUE;
}

/*
 * a full table is copied into one twice its size. the one before is never
 * freed, as KiIsForeignCode may still read it without the lock.
 */
static void track_image(ULONG_PTR base, SIZE_T size)
{
  KI_FOREIGN_IMAGE *next = nullptr;
  ULONG next_room = 0;
  for (;;) {
    ULONG64 state = KiAcquireRawLock(&g_images_lock);
    BOOLEAN placed = place_image(base, size);
    if (!placed && next_room > g_image_room) {
      memcpy(next, g_images, g_image_count * sizeof(*next));
      __atomic_store_n(&g_images, next, __ATOMIC_RELEASE);
      g_image_room = next_room;
      next = nullptr;
      placed = place_image(base, size);
    }
    ULONG room = g_image_room;
    KiReleaseRawLock(&g_images_lock, state);
    if (next)
      ExFreePool(next);
    if (placed)
      return;
    next_room = room * 2u;
    next = ExAllocatePool2(POOL_FLAG_NON_PAGED, next_room * sizeof(*next),
                           KI_TAG('K', 'i', 'F', 'i'));
    /* code nobody knows for foreign would run with the lock in any state. */
    if (!next)
      KeBugCheckEx(0x0000009A, base, size, room, 0);
  }
}

/* mime's own drivers that call back through the stubs are noted too. */
void KiNoteForeignImage(PVOID base, SIZE_T size, BOOLEAN rom_file)
{
    if (!rom_file && !g_driver_loaded) {
        g_driver_loaded = TRUE;
        KiCanonicalizeSleepingStacks();
    }
    track_image((ULONG_PTR)base, size);
}

void KiForgetForeignImage(PVOID base, SIZE_T size)
{
  ULONG64 state = KiAcquireRawLock(&g_images_lock);
  for (ULONG i = 0; i < g_image_count; i++) {
    if (g_images[i].Base == (ULONG_PTR)base)
      __atomic_store_n(&g_images[i].Base, 0, __ATOMIC_RELEASE);
  }
  KiReleaseRawLock(&g_images_lock, state);
}

BOOLEAN KiForeignDriverLoaded(void)
{
  return g_driver_loaded;
}

/* takes no lock, as it is asked at any irql. */
BOOLEAN KiIsForeignCode(ULONG_PTR pc)
{
  /* the count first: the table read after it has room for as many. */
  ULONG n = __atomic_load_n(&g_image_count, __ATOMIC_ACQUIRE);
  KI_FOREIGN_IMAGE *images = __atomic_load_n(&g_images, __ATOMIC_ACQUIRE);
  for (ULONG i = 0; i < n; i++) {
    ULONG_PTR base = __atomic_load_n(&images[i].Base, __ATOMIC_ACQUIRE);
    SIZE_T size = __atomic_load_n(&images[i].Size, __ATOMIC_ACQUIRE);
    if (!base || pc - base >= size)
      continue;
    /* the slot may have gone to another image between the two reads. */
    if (__atomic_load_n(&images[i].Base, __ATOMIC_RELAXED) == base)
      return TRUE;
  }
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
    if ((pcr->GenericActive || KiCurrentIrql() > DISPATCH_LEVEL) &&
        KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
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
        KIRQL cur = KiCurrentIrql();
        if (cur >= DISPATCH_LEVEL || !(s & 0x200)) {
            /* any other thread lets go of the lock at the end of its service, and the mark would outlive it. */
            thread->ForeignKept = thread->ForeignUnlocked;
        } else {
            if (pcr->Irql > cur && pcr->Irql <= DISPATCH_LEVEL)
                pcr->Irql = cur;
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
 * a call into foreign code, on the stack of the caller, with the interrupt
 * table that was shown before it.
 */
typedef struct _KI_FOREIGN_SCOPE {
  struct _KI_FOREIGN_SCOPE *Next;
  BOOLEAN Shown;
  BOOLEAN Unlocked;
  BOOLEAN PrevUnlocked;
  BOOLEAN PrevKept;
  UCHAR PrevCount;
  ULONG_PTR PrevFrames[8];
} KI_FOREIGN_SCOPE;

static void enter_scope(KI_FOREIGN_SCOPE *scope, PVOID target)
{
  PKTHREAD thread = KiCurrentThread();
  scope->Shown = KiShowGenuineIdt(TRUE);
  scope->Unlocked = FALSE;
  scope->PrevUnlocked = FALSE;
  scope->PrevKept = FALSE;
  scope->PrevCount = 0;
  scope->Next = thread->ForeignScope;
  thread->ForeignScope = scope;

  if (!KiIsForeignCode((ULONG_PTR)target))
    return;

  ULONG64 s = KiDisableInterrupts();
  PKPCR pcr = KeGetPcr();
  if ((s & 0x200) && KiCurrentIrql() < DISPATCH_LEVEL &&
      !KiDispatcherLockHeld() &&
      KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
    scope->Unlocked = TRUE;
    scope->PrevUnlocked = thread->ForeignUnlocked;
    scope->PrevKept = thread->ForeignKept;
    scope->PrevCount = thread->ForeignCount;
    ULONG saved = thread->ForeignCount < RTL_NUMBER_OF(thread->ForeignFrames)
                    ? thread->ForeignCount
                    : RTL_NUMBER_OF(thread->ForeignFrames);
    if (saved)
      memcpy(scope->PrevFrames, thread->ForeignFrames,
             saved * sizeof(ULONG_PTR));
    thread->ForeignUnlocked = TRUE;
    thread->ForeignKept = FALSE;
    thread->ForeignCount = 0;
    release_lock(pcr);
  }
  KiRestoreInterrupts(s);
}

static void leave_scope(KI_FOREIGN_SCOPE *scope)
{
  PKTHREAD thread = KiCurrentThread();
  if (scope->Unlocked) {
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    if (KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
      pcr->UserMode = 0;
      KiAcquireKernelLock();
    }
    ULONG saved = scope->PrevCount < RTL_NUMBER_OF(thread->ForeignFrames)
                    ? scope->PrevCount
                    : RTL_NUMBER_OF(thread->ForeignFrames);
    if (saved)
      memcpy(thread->ForeignFrames, scope->PrevFrames,
             saved * sizeof(ULONG_PTR));
    thread->ForeignUnlocked = scope->PrevUnlocked;
    thread->ForeignKept = scope->PrevKept;
    thread->ForeignCount = scope->PrevCount;
    KiRestoreInterrupts(s);
  }
  thread->ForeignScope = scope->Next;
  KiShowGenuineIdt(scope->Shown);
}

static BOOLEAN on_thread_stack(PKTHREAD thread, ULONG_PTR sp)
{
  return sp >= (ULONG_PTR)thread->StackLimit &&
    sp < (ULONG_PTR)thread->InitialStack;
}

/* the calls an unwind leaves behind never return to leave_scope. */
static void unwind_scopes(PKTHREAD thread, ULONG_PTR sp)
{
  BOOLEAN to_thread = on_thread_stack(thread, sp);
  KI_FOREIGN_SCOPE *scope = thread->ForeignScope;
  while (scope) {
    /* one on another stack, as of an exception, is newer than the thread's. */
    BOOLEAN on_thread = on_thread_stack(thread, (ULONG_PTR)scope);
    if (on_thread == to_thread ? (ULONG_PTR)scope >= sp : on_thread)
      break;
    leave_scope(scope);
    scope = thread->ForeignScope;
  }
}

/*
 * an exception handled in a driver's code goes on in it from RtlRestoreContext, past the frames that took the lock
 * for the fault and for the calls between. with none of them left, the driver's code is back to running without it.
 */
void KiForeignRestore(PCONTEXT context)
{
    PKTHREAD thread = KiCurrentThread();
    if (!thread)
        return;
    unwind_scopes(thread, context->Rsp);
    if (!thread->ForeignUnlocked)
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
        KIRQL cur = KiCurrentIrql();
        if (cur < DISPATCH_LEVEL && (context->EFlags & 0x200)) {
            if (pcr->Irql > cur && pcr->Irql <= DISPATCH_LEVEL)
                pcr->Irql = cur;
            thread->ForeignKept = FALSE;
            release_lock(pcr);
        } else {
            thread->ForeignKept = TRUE;
        }
    }
    KiRestoreInterrupts(s);
}

/* a foreign driver's code sees windows' interrupt table and returns to an address of its kernel. */
ULONG_PTR KiRunForeignCallback(PVOID target, ULONG_PTR genuine_ret,
                               ULONG_PTR a1, ULONG_PTR a2, ULONG_PTR a3,
                               ULONG_PTR a4)
{
  KI_FOREIGN_SCOPE scope;
  enter_scope(&scope, target);
  ULONG_PTR result;
  if (genuine_ret) {
    result = KiCallForeign4(target, genuine_ret, a1, a2, a3, a4);
  }
  else {
    result = ((ULONG_PTR(NTAPI *)(ULONG_PTR, ULONG_PTR, ULONG_PTR,
                                  ULONG_PTR))target)(a1, a2, a3, a4);
  }
  leave_scope(&scope);
  return result;
}

ULONG_PTR KiRunForeignCallback5(PVOID target, ULONG_PTR genuine_ret,
                                ULONG_PTR a1, ULONG_PTR a2, ULONG_PTR a3,
                                ULONG_PTR a4, ULONG_PTR a5)
{
  KI_FOREIGN_SCOPE scope;
  enter_scope(&scope, target);
  ULONG_PTR result;
  if (genuine_ret) {
    result = KiCallForeign5(target, genuine_ret, a1, a2, a3, a4, a5);
  }
  else {
    result = ((ULONG_PTR(NTAPI *)(ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR,
                                  ULONG_PTR))target)(a1, a2, a3, a4, a5);
  }
  leave_scope(&scope);
  return result;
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
    KiInvokeCallback4((PVOID)routine, FALSE, (ULONG_PTR)context, 0, 0, 0);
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
  BOOLEAN unlock = (s & 0x200) && KiCurrentIrql() < DISPATCH_LEVEL &&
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

/* between the two, lowering the level does not let go of the lock. */
BOOLEAN KiForeignTakeKept(void)
{
    PKTHREAD thread = KiCurrentThread();
    BOOLEAN kept = thread->ForeignKept;
    thread->ForeignKept = FALSE;
    return kept;
}

void KiForeignGiveKept(BOOLEAN kept)
{
    if (!kept)
        return;
    ULONG64 s = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    if (KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number)
        pcr->Prcb.CurrentThread->ForeignKept = TRUE;
    KiRestoreInterrupts(s);
}

/*
 * a driver's code that raises the irql itself reaches the spin locks without a stub, as through a pointer it found by
 * name: the lock is taken with the raise and kept until the level is back below dispatch.
 */
void KiForeignRaiseIrql(void)
{
    PKPCR pcr = KeGetPcr();
    PKTHREAD thread = pcr->Prcb.CurrentThread;
    if (thread && thread->ForeignUnlocked && !pcr->GenericActive &&
        KiCurrentIrql() <= DISPATCH_LEVEL &&
        KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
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
    KIRQL cur = KiCurrentIrql();
    if (cur < DISPATCH_LEVEL && thread && thread->ForeignKept && !thread->ForeignCount && (s & 0x200) &&
        KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
        if (pcr->Irql > cur && pcr->Irql <= DISPATCH_LEVEL)
            pcr->Irql = cur;
        thread->ForeignKept = FALSE;
        release_lock(pcr);
    }
    KiRestoreInterrupts(s);
}

void KiForeignCheckKept(ULONG_PTR rip)
{
  ULONG64 s = KiDisableInterrupts();
  PKPCR pcr = KeGetPcr();
  PKTHREAD thread = pcr->Prcb.CurrentThread;
  KIRQL cur = KiCurrentIrql();
  if (cur < DISPATCH_LEVEL && thread && thread->ForeignKept &&
      !thread->ForeignCount && KiIsForeignCode(rip) &&
      KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number) {
    if (pcr->Irql > cur && pcr->Irql <= DISPATCH_LEVEL)
      pcr->Irql = cur;
    thread->ForeignKept = FALSE;
    release_lock(pcr);
  }
  KiRestoreInterrupts(s);
}
