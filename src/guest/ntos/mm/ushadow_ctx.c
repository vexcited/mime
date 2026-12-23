#include "../ntos.h"

#ifdef __x86_64__

extern ULONG_PTR MiUserShadowBackingToGenuine(PEPROCESS process, ULONG_PTR va);
extern ULONG_PTR MiUserShadowGenuineToBacking(PEPROCESS process, ULONG_PTR va);
extern BOOLEAN MiUserShadowIsBackingVa(PEPROCESS process, ULONG_PTR va);

#define USHADOW_CTX_CACHE_SLOTS 128u

typedef struct _MI_SHADOW_CTX_SLOT {
  PETHREAD Thread;
  PEPROCESS Process;
  HANDLE Tid;
  ULONG_PTR OriginalBackingRip;
  ULONG_PTR SanitizedGenuineRip;
  ULONG OriginalBackingEip;
  ULONG SanitizedGenuineEip;
  ULONG64 Generation;
  BOOLEAN Valid64;
  BOOLEAN Valid32;
} MI_SHADOW_CTX_SLOT;

static volatile LONG g_ctx_cache_lock;
static volatile LONG g_ctx_cache_valid_count;
static ULONG64 g_ctx_cache_gen;
static MI_SHADOW_CTX_SLOT g_ctx_cache[USHADOW_CTX_CACHE_SLOTS];

static ULONG64 ctx_cache_lock(void)
{
  ULONG64 state = KiDisableInterrupts();
  while (__atomic_exchange_n(&g_ctx_cache_lock, 1, __ATOMIC_ACQUIRE))
    KiPause();
  return state;
}

static void ctx_cache_unlock(ULONG64 state)
{
  __atomic_store_n(&g_ctx_cache_lock, 0, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);
}

static BOOLEAN process_has_shadow(PEPROCESS process)
{
  if (!process || process->SystemProcess)
    return FALSE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  return as->ShadowModules != nullptr || as->ShadowStubVa != 0 ||
         as->ShadowThunkVa != 0;
}

static MI_SHADOW_CTX_SLOT *find_slot_locked(PETHREAD thread, PEPROCESS process)
{
  HANDLE tid = thread->Cid.UniqueThread;
  for (ULONG i = 0; i < USHADOW_CTX_CACHE_SLOTS; i++) {
    MI_SHADOW_CTX_SLOT *s = &g_ctx_cache[i];
    if ((s->Valid64 || s->Valid32) && s->Thread == thread &&
        s->Process == process && s->Tid == tid) {
      return s;
    }
  }
  return nullptr;
}

static MI_SHADOW_CTX_SLOT *alloc_slot_locked(PETHREAD thread,
                                             PEPROCESS process)
{
  MI_SHADOW_CTX_SLOT *existing = find_slot_locked(thread, process);
  if (existing)
    return existing;

  MI_SHADOW_CTX_SLOT *victim = &g_ctx_cache[0];
  for (ULONG i = 0; i < USHADOW_CTX_CACHE_SLOTS; i++) {
    MI_SHADOW_CTX_SLOT *s = &g_ctx_cache[i];
    if (!s->Valid64 && !s->Valid32) {
      victim = s;
      break;
    }
    if (s->Generation < victim->Generation)
      victim = s;
  }

  if (victim->Valid64) {
    victim->Valid64 = FALSE;
    __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count - 1,
                     __ATOMIC_RELEASE);
  }
  if (victim->Valid32) {
    victim->Valid32 = FALSE;
    __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count - 1,
                     __ATOMIC_RELEASE);
  }
  victim->Thread = thread;
  victim->Process = process;
  victim->Tid = thread->Cid.UniqueThread;
  victim->OriginalBackingRip = 0;
  victim->SanitizedGenuineRip = 0;
  victim->OriginalBackingEip = 0;
  victim->SanitizedGenuineEip = 0;
  return victim;
}

static void ctx_cache_record_64(PETHREAD thread, PEPROCESS process,
                                ULONG_PTR orig_rip, ULONG_PTR genuine_rip)
{
  ULONG64 state = ctx_cache_lock();
  MI_SHADOW_CTX_SLOT *s = alloc_slot_locked(thread, process);
  if (!s->Valid64) {
    s->Valid64 = TRUE;
    __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count + 1,
                     __ATOMIC_RELEASE);
  }
  s->OriginalBackingRip = orig_rip;
  s->SanitizedGenuineRip = genuine_rip;
  s->Generation = ++g_ctx_cache_gen;
  ctx_cache_unlock(state);
}

static void ctx_cache_clear_64(PETHREAD thread, PEPROCESS process)
{
  if (!__atomic_load_n(&g_ctx_cache_valid_count, __ATOMIC_ACQUIRE))
    return;
  ULONG64 state = ctx_cache_lock();
  MI_SHADOW_CTX_SLOT *s = find_slot_locked(thread, process);
  if (s && s->Valid64) {
    s->Valid64 = FALSE;
    s->OriginalBackingRip = 0;
    s->SanitizedGenuineRip = 0;
    __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count - 1,
                     __ATOMIC_RELEASE);
  }
  ctx_cache_unlock(state);
}

static void ctx_cache_record_32(PETHREAD thread, PEPROCESS process,
                                ULONG orig_eip, ULONG genuine_eip)
{
  ULONG64 state = ctx_cache_lock();
  MI_SHADOW_CTX_SLOT *s = alloc_slot_locked(thread, process);
  if (!s->Valid32) {
    s->Valid32 = TRUE;
    __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count + 1,
                     __ATOMIC_RELEASE);
  }
  s->OriginalBackingEip = orig_eip;
  s->SanitizedGenuineEip = genuine_eip;
  s->Generation = ++g_ctx_cache_gen;
  ctx_cache_unlock(state);
}

static void ctx_cache_clear_32(PETHREAD thread, PEPROCESS process)
{
  if (!__atomic_load_n(&g_ctx_cache_valid_count, __ATOMIC_ACQUIRE))
    return;
  ULONG64 state = ctx_cache_lock();
  MI_SHADOW_CTX_SLOT *s = find_slot_locked(thread, process);
  if (s && s->Valid32) {
    s->Valid32 = FALSE;
    s->OriginalBackingEip = 0;
    s->SanitizedGenuineEip = 0;
    __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count - 1,
                     __ATOMIC_RELEASE);
  }
  ctx_cache_unlock(state);
}

ULONG_PTR MiUserShadowSanitizeRip64(PEPROCESS process, ULONG_PTR rip)
{
  if (!process_has_shadow(process) || !rip)
    return rip;
  if (!MiUserShadowIsBackingVa(process, rip))
    return rip;
  ULONG_PTR gen = MiUserShadowBackingToGenuine(process, rip);
  return (gen && gen != rip) ? gen : rip;
}

void MiUserShadowSanitizeContext64(PEPROCESS process, PCONTEXT ctx)
{
  if (!process_has_shadow(process) || !ctx)
    return;
  if ((ctx->ContextFlags & CONTEXT_CONTROL) != CONTEXT_CONTROL)
    return;
  ULONG_PTR orig_rip = (ULONG_PTR)ctx->Rip;
  if (!MiUserShadowIsBackingVa(process, orig_rip))
    return;
  ULONG_PTR gen = MiUserShadowBackingToGenuine(process, orig_rip);
  if (gen && gen != orig_rip)
    ctx->Rip = (ULONG64)gen;
}

void MiUserShadowSanitizeThreadContext64(PETHREAD thread, PCONTEXT ctx)
{
  if (!thread || !ctx)
    return;
  if ((ctx->ContextFlags & CONTEXT_CONTROL) != CONTEXT_CONTROL)
    return;
  PEPROCESS process = (PEPROCESS)thread->Tcb.Process;
  if (!process_has_shadow(process)) {
    if (process)
      ctx_cache_clear_64(thread, process);
    return;
  }
  ULONG_PTR orig_rip = (ULONG_PTR)ctx->Rip;
  if (MiUserShadowIsBackingVa(process, orig_rip)) {
    ULONG_PTR gen = MiUserShadowBackingToGenuine(process, orig_rip);
    if (gen && gen != orig_rip) {
      ctx->Rip = (ULONG64)gen;
      ctx_cache_record_64(thread, process, orig_rip, gen);
      return;
    }
  }
  ctx_cache_clear_64(thread, process);
}

ULONG_PTR MiUserShadowRestoreRip64(PETHREAD thread, ULONG_PTR current_rip,
                                   ULONG_PTR requested_rip)
{
  if (!thread || !__atomic_load_n(&g_ctx_cache_valid_count, __ATOMIC_ACQUIRE))
    return 0;
  PEPROCESS process = (PEPROCESS)thread->Tcb.Process;
  if (!process)
    return 0;

  ULONG_PTR restored = 0;
  ULONG_PTR candidate = 0;
  ULONG64 state = ctx_cache_lock();
  MI_SHADOW_CTX_SLOT *s = find_slot_locked(thread, process);
  if (s && s->Valid64) {
    if (s->SanitizedGenuineRip == requested_rip) {
      if (s->OriginalBackingRip == current_rip) {
        restored = s->OriginalBackingRip;
        s->Generation = ++g_ctx_cache_gen;
      }
      else {
        candidate = s->OriginalBackingRip;
        s->Generation = ++g_ctx_cache_gen;
      }
    }
    else {
      s->Valid64 = FALSE;
      s->OriginalBackingRip = 0;
      s->SanitizedGenuineRip = 0;
      __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count - 1,
                       __ATOMIC_RELEASE);
    }
  }
  ctx_cache_unlock(state);

  if (!restored && candidate && MiUserShadowIsBackingVa(process, candidate))
    restored = candidate;
  return restored;
}

void MiUserShadowSanitizeContext32(PEPROCESS process, PETHREAD thread,
                                   PVOID wow64_ctx)
{
  if (!process || !wow64_ctx)
    return;
  I386_CONTEXT *ctx = (I386_CONTEXT *)wow64_ctx;
  if ((ctx->ContextFlags & CONTEXT_I386_CONTROL) != CONTEXT_I386_CONTROL)
    return;
  if (!process_has_shadow(process)) {
    if (thread)
      ctx_cache_clear_32(thread, process);
    return;
  }
  ULONG orig_eip = ctx->Eip;
  if (MiUserShadowIsBackingVa(process, (ULONG_PTR)orig_eip)) {
    ULONG_PTR gen = MiUserShadowBackingToGenuine(process, (ULONG_PTR)orig_eip);
    if (gen && gen <= 0xFFFFFFFFull && (ULONG)gen != orig_eip) {
      ctx->Eip = (ULONG)gen;
      if (thread)
        ctx_cache_record_32(thread, process, orig_eip, (ULONG)gen);
      return;
    }
  }
  if (thread)
    ctx_cache_clear_32(thread, process);
}

ULONG MiUserShadowRestoreEip32(PETHREAD thread, ULONG current_eip,
                               ULONG requested_eip)
{
  if (!thread || !__atomic_load_n(&g_ctx_cache_valid_count, __ATOMIC_ACQUIRE))
    return 0;
  PEPROCESS process = (PEPROCESS)thread->Tcb.Process;
  if (!process)
    return 0;

  ULONG restored = 0;
  ULONG64 state = ctx_cache_lock();
  MI_SHADOW_CTX_SLOT *s = find_slot_locked(thread, process);
  if (s && s->Valid32) {
    if (s->SanitizedGenuineEip == requested_eip &&
        s->OriginalBackingEip == current_eip) {
      restored = s->OriginalBackingEip;
      s->Generation = ++g_ctx_cache_gen;
    }
    else if (s->SanitizedGenuineEip != requested_eip) {
      s->Valid32 = FALSE;
      s->OriginalBackingEip = 0;
      s->SanitizedGenuineEip = 0;
      __atomic_store_n(&g_ctx_cache_valid_count, g_ctx_cache_valid_count - 1,
                       __ATOMIC_RELEASE);
    }
  }
  ctx_cache_unlock(state);
  return restored;
}

BOOLEAN MiUserShadowIsHiddenVa(PEPROCESS process, ULONG_PTR va)
{
  if (!process_has_shadow(process) || va > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MiLockAddressSpace(as);
  PMMVAD vad = MiFindVad(as, va);
  BOOLEAN hidden = vad != nullptr && (vad->Flags & MM_VAD_SHADOW_BACKING) != 0;
  MiUnlockAddressSpace(as);
  return hidden;
}

static BOOLEAN find_user_stack_range(PEPROCESS process, ULONG_PTR start,
                                     ULONG_PTR end, ULONG_PTR *stack_lo,
                                     ULONG_PTR *stack_hi)
{
  BOOLEAN found = FALSE;
  ULONG64 state = KiAcquireDispatcherLock();
  for (PLIST_ENTRY e = process->ThreadListHead.Flink;
       e != &process->ThreadListHead; e = e->Flink) {
    PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
    if (t->UserStackAllocation && t->UserStackSize) {
      ULONG_PTR lo = (ULONG_PTR)t->UserStackAllocation;
      ULONG_PTR hi = lo + t->UserStackSize;
      if (hi > lo && start < hi && end > lo) {
        *stack_lo = lo;
        *stack_hi = hi;
        found = TRUE;
        break;
      }
    }
    if (t->NativeStackAllocation && t->NativeStackSize) {
      ULONG_PTR lo = (ULONG_PTR)t->NativeStackAllocation;
      ULONG_PTR hi = lo + t->NativeStackSize;
      if (hi > lo && start < hi && end > lo) {
        *stack_lo = lo;
        *stack_hi = hi;
        found = TRUE;
        break;
      }
    }
  }
  KiReleaseDispatcherLock(state);
  return found;
}

void MiUserShadowSanitizeUserStackRead(PEPROCESS process, ULONG_PTR base_va,
                                       PVOID kernel_buf, SIZE_T size)
{
  if (!process_has_shadow(process) || !kernel_buf || size < sizeof(ULONG))
    return;
  ULONG_PTR end_va = base_va + size;
  if (end_va < base_va || base_va > MIME_USER_ADDRESS_LIMIT)
    return;

  ULONG_PTR stack_lo = 0;
  ULONG_PTR stack_hi = 0;
  if (!find_user_stack_range(process, base_va, end_va, &stack_lo, &stack_hi))
    return;

  PUCHAR buf = (PUCHAR)kernel_buf;
  BOOLEAN is_wow32 = PspIsWow64Process(process) && stack_hi <= 0x100000000ull;

  if (is_wow32) {
    SIZE_T off = (4u - (base_va & 3u)) & 3u;
    for (; off + 4u <= size; off += 4u) {
      ULONG val = 0;
      memcpy(&val, buf + off, sizeof(val));
      if (val < 0x10000u || val >= 0xFFFF0000u)
        continue;
      if ((ULONG_PTR)val >= stack_lo && (ULONG_PTR)val < stack_hi)
        continue;
      if (!MiUserShadowIsBackingVa(process, (ULONG_PTR)val))
        continue;
      ULONG_PTR gen = MiUserShadowBackingToGenuine(process, (ULONG_PTR)val);
      if (gen && gen <= 0xFFFFFFFFull && (ULONG)gen != val) {
        ULONG g32 = (ULONG)gen;
        memcpy(buf + off, &g32, sizeof(g32));
      }
    }
    return;
  }

  SIZE_T off = (8u - (base_va & 7u)) & 7u;
  for (; off + 8u <= size; off += 8u) {
    ULONG64 val = 0;
    memcpy(&val, buf + off, sizeof(val));
    if (val < 0x10000ull || val > MIME_USER_ADDRESS_LIMIT)
      continue;
    if ((ULONG_PTR)val >= stack_lo && (ULONG_PTR)val < stack_hi)
      continue;
    if (!MiUserShadowIsBackingVa(process, (ULONG_PTR)val))
      continue;
    ULONG_PTR gen = MiUserShadowBackingToGenuine(process, (ULONG_PTR)val);
    if (gen && gen != (ULONG_PTR)val) {
      ULONG64 g64 = (ULONG64)gen;
      memcpy(buf + off, &g64, sizeof(g64));
    }
  }
}

#else

ULONG_PTR MiUserShadowSanitizeRip64(PEPROCESS process, ULONG_PTR rip)
{
  (void)process;
  return rip;
}

void MiUserShadowSanitizeContext64(PEPROCESS process, PCONTEXT ctx)
{
  (void)process;
  (void)ctx;
}

void MiUserShadowSanitizeThreadContext64(PETHREAD thread, PCONTEXT ctx)
{
  (void)thread;
  (void)ctx;
}

ULONG_PTR MiUserShadowRestoreRip64(PETHREAD thread, ULONG_PTR current_rip,
                                   ULONG_PTR requested_rip)
{
  (void)thread;
  (void)current_rip;
  (void)requested_rip;
  return 0;
}

void MiUserShadowSanitizeContext32(PEPROCESS process, PETHREAD thread,
                                   PVOID wow64_ctx)
{
  (void)process;
  (void)thread;
  (void)wow64_ctx;
}

ULONG MiUserShadowRestoreEip32(PETHREAD thread, ULONG current_eip,
                               ULONG requested_eip)
{
  (void)thread;
  (void)current_eip;
  (void)requested_eip;
  return 0;
}

BOOLEAN MiUserShadowIsHiddenVa(PEPROCESS process, ULONG_PTR va)
{
  (void)process;
  (void)va;
  return FALSE;
}

void MiUserShadowSanitizeUserStackRead(PEPROCESS process, ULONG_PTR base_va,
                                       PVOID kernel_buf, SIZE_T size)
{
  (void)process;
  (void)base_va;
  (void)kernel_buf;
  (void)size;
}

#endif
