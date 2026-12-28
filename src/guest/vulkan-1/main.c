/*
 * the process's connection to the host vulkan driver: calls are encoded into
 * per thread scratch memory, then copied into the ring in order. queries wait
 * for their reply; everything else returns at once.
 */
#include "mvk_guest.h"

#include <stdarg.h>

NTSYSCALLAPI NTSTATUS NTAPI NtGdiMimeVkOpen(PVOID *base);
NTSYSCALLAPI NTSTATUS NTAPI NtGdiMimeVkAlloc(SIZE_T size, PVOID *base, PULONG64 pa);
NTSYSCALLAPI NTSTATUS NTAPI NtGdiMimeVkFree(PVOID base);
NTSYSCALLAPI NTSTATUS NTAPI NtGdiMimeVkKick(void);
NTSYSCALLAPI NTSTATUS NTAPI NtGdiMimeVkWait(ULONG64 serial, ULONG timeout_100ns);

#ifndef MVK_EMBEDDED
int _fltused = 0x9875;
#endif

static uint8_t *g_base;
static MvkHeader *g_header;
static uint8_t *g_ring, *g_reply;
static SRWLOCK g_connect_lock = SRWLOCK_INIT;
static SRWLOCK g_ring_lock = SRWLOCK_INIT;
static SRWLOCK g_reply_lock = SRWLOCK_INIT;
static uint64_t g_serial;
static uint64_t g_wait_flags;
static DWORD g_tls = TLS_OUT_OF_INDEXES;

void mvk_log(const char *fmt, ...)
{
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(text, sizeof(text) - 2, fmt, ap);
    va_end(ap);
    if (n < 0 || n > (int)sizeof(text) - 2)
        n = (int)sizeof(text) - 2;
    text[n++] = '\n';
    text[n] = 0;
    OutputDebugStringA(text);
}

BOOL mvk_connect(void)
{
    if (__atomic_load_n(&g_header, __ATOMIC_ACQUIRE))
        return TRUE;
    /* The ring and its object IDs live until process exit. */
    HMODULE self;
#ifdef MVK_EMBEDDED
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"dxgi.dll", &self))
#else
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_PIN,
                            (PCWSTR)mvk_connect, &self))
#endif
        return FALSE;
    AcquireSRWLockExclusive(&g_connect_lock);
    if (!g_header) {
        PVOID base = nullptr;
        if (NT_SUCCESS(NtGdiMimeVkOpen(&base)) && base) {
            g_base = base;
            g_ring = g_base + MVK_RING_OFFSET;
            g_reply = g_base + MVK_REPLY_OFFSET;
            if (((MvkHeader *)base)->secondary)
                g_wait_flags = MVK_WAIT_SECONDARY;
            ((MvkHeader *)base)->reader_slots = MVK_STREAM_READERS;
            g_tls = TlsAlloc();
            __atomic_store_n(&g_header, (MvkHeader *)g_base, __ATOMIC_RELEASE);
        }
    }
    ReleaseSRWLockExclusive(&g_connect_lock);
    return g_header != nullptr;
}

/* ------------------------------------------------------------------ ids */

/* ids are reused once their object is destroyed, safe since the host runs both in ring order. */
static SRWLOCK g_id_lock = SRWLOCK_INIT;
static uint64_t g_next_id = 1;
static uint64_t *g_free_ids;
static size_t g_free_count, g_free_capacity;

uint64_t mvk_new_id(void)
{
    AcquireSRWLockExclusive(&g_id_lock);
    uint64_t id = g_free_count ? g_free_ids[--g_free_count] : g_next_id++;
    ReleaseSRWLockExclusive(&g_id_lock);
    return id;
}

void mvk_free_id(uint64_t id)
{
    if (!id)
        return;
    AcquireSRWLockExclusive(&g_id_lock);
    if (g_free_count == g_free_capacity) {
        size_t n = g_free_capacity ? g_free_capacity * 2 : 4096;
        uint64_t *list = HeapAlloc(GetProcessHeap(), 0, n * sizeof(uint64_t));
        if (list) {
            if (g_free_ids) {
                memcpy(list, g_free_ids, g_free_count * sizeof(uint64_t));
                HeapFree(GetProcessHeap(), 0, g_free_ids);
            }
            g_free_ids = list;
            g_free_capacity = n;
        }
    }
    if (g_free_count < g_free_capacity)
        g_free_ids[g_free_count++] = id;
    ReleaseSRWLockExclusive(&g_id_lock);
}

uint64_t mvk_dispatch_id(const void *object)
{
    return object ? ((const MvkObject *)object)->id : 0;
}

/* ------------------------------------------------------------------ blocks */

typedef struct Deferred {
    struct Deferred *next;
    void *base;
    uint64_t serial;
} Deferred;

static SRWLOCK g_block_lock = SRWLOCK_INIT;
static Deferred *g_deferred;

void *mvk_block_alloc(SIZE_T size, ULONG64 *pa)
{
    PVOID base = nullptr;
    if (!mvk_connect() || !NT_SUCCESS(NtGdiMimeVkAlloc(size, &base, pa)))
        return nullptr;
    return base;
}

static void release_deferred(BOOL all)
{
    uint64_t done = g_header ? __atomic_load_n(&g_header->done, __ATOMIC_ACQUIRE) : ~0ull;
    AcquireSRWLockExclusive(&g_block_lock);
    for (Deferred **link = &g_deferred; *link;) {
        Deferred *d = *link;
        if (all || d->serial <= done) {
            *link = d->next;
            NtGdiMimeVkFree(d->base);
            HeapFree(GetProcessHeap(), 0, d);
        } else {
            link = &d->next;
        }
    }
    ReleaseSRWLockExclusive(&g_block_lock);
}

void mvk_block_free(void *base)
{
    if (base)
        NtGdiMimeVkFree(base);
}

/* frees the block once the host ran the call that stopped using it. */
void mvk_block_free_after(void *base, uint64_t serial)
{
    Deferred *d = HeapAlloc(GetProcessHeap(), 0, sizeof(*d));
    if (!d)
        return;
    d->base = base;
    d->serial = serial;
    AcquireSRWLockExclusive(&g_block_lock);
    d->next = g_deferred;
    g_deferred = d;
    ReleaseSRWLockExclusive(&g_block_lock);
}

/* ------------------------------------------------------------------ calls */

typedef struct Scratch {
    MvkEncoder enc;
    uint8_t *buffer;
    size_t size;
} Scratch;

static int grow(MvkEncoder *e, size_t n)
{
    Scratch *s = (Scratch *)e;
    size_t used = (size_t)(e->p - e->start);
    size_t want = s->size;
    while (want - used < n + 64)
        want *= 2;
    if (want > MVK_MAX_CALL)
        return 0;
    uint8_t *buffer = HeapAlloc(GetProcessHeap(), 0, want);
    if (!buffer)
        return 0;
    memcpy(buffer, s->buffer, used);
    HeapFree(GetProcessHeap(), 0, s->buffer);
    s->buffer = buffer;
    s->size = want;
    e->start = buffer;
    e->p = buffer + used;
    e->end = buffer + want;
    return 1;
}

static Scratch *scratch(void)
{
    Scratch *s = TlsGetValue(g_tls);
    if (!s) {
        s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
        if (!s)
            return nullptr;
        s->size = 64 << 10;
        s->buffer = HeapAlloc(GetProcessHeap(), 0, s->size);
        TlsSetValue(g_tls, s);
    }
    return s;
}

MvkEncoder *mvk_call_begin(uint32_t op)
{
    if (!mvk_connect())
        return nullptr;
    Scratch *s = scratch();
    if (!s || !s->buffer)
        return nullptr;
    s->enc = (MvkEncoder){s->buffer, s->buffer, s->buffer + s->size, 0, nullptr, grow};
    MvkCallHeader *h = mvk_reserve(&s->enc, sizeof(MvkCallHeader), 8);
    h->op = op;
    h->device = 0;
    return &s->enc;
}

/* waits for room in the ring, and wakes the host when it sleeps. */
static uint64_t submit(MvkEncoder *e, uint32_t reply)
{
    mvk_align(e, 8);
    uint32_t size = (uint32_t)(e->p - e->start);
    MvkCallHeader *h = (MvkCallHeader *)e->start;
    h->size = size;
    h->reply = reply;
    AcquireSRWLockExclusive(&g_ring_lock);
    uint64_t serial = ++g_serial;
    h->serial = serial;
    uint64_t put = g_header->put;
    uint32_t at = (uint32_t)(put % MVK_RING_SIZE);
    uint64_t needed = size;
    if (MVK_RING_SIZE - at < size)
        needed += MVK_RING_SIZE - at;
    unsigned round = 0;
    while (put + needed - __atomic_load_n(&g_header->get, __ATOMIC_ACQUIRE) > MVK_RING_SIZE) {
        if (g_header->lost)
            break;
        if (__atomic_load_n(&g_header->host_idle, __ATOMIC_SEQ_CST))
            NtGdiMimeVkKick();
        host_spin(round++);
    }
    if (MVK_RING_SIZE - at < size) {
        /* pad the end of the ring with a nop when one fits. */
        if (MVK_RING_SIZE - at >= sizeof(MvkCallHeader)) {
            MvkCallHeader nop = {MVK_OP_NOP, MVK_RING_SIZE - at, serial - 1, MVK_NO_REPLY, 0};
            memcpy(g_ring + at, &nop, sizeof(nop));
        }
        put += MVK_RING_SIZE - at;
        at = 0;
    }
    memcpy(g_ring + at, e->start, size);
#if defined(__x86_64__) || defined(__i386__)
    __atomic_store_n(&g_header->put, put + size, __ATOMIC_RELEASE);
    ReleaseSRWLockExclusive(&g_ring_lock);
#else
    __atomic_store_n(&g_header->put, put + size, __ATOMIC_SEQ_CST);
    ReleaseSRWLockExclusive(&g_ring_lock);
#endif
    if (__builtin_expect(__atomic_load_n(&g_header->host_idle, __ATOMIC_ACQUIRE) != 0, 0))
        NtGdiMimeVkKick();
    return serial;
}

uint64_t mvk_call_end(MvkEncoder *e)
{
  if (!e)
    return 0;
  if (e->overflow) {
    mvk_log("vulkan: call too large for the ring");
    return 0;
  }
  uint64_t serial = submit(e, MVK_NO_REPLY);
  if (g_deferred)
    release_deferred(FALSE);
  return serial;
}

uint64_t mvk_last_serial(void)
{
    return __atomic_load_n(&g_serial, __ATOMIC_ACQUIRE);
}

/* the host lists a creation before it counts the call as done. */
VkResult mvk_build_status(uint64_t before, uint64_t last)
{
  if (__atomic_load_n(&g_header->done, __ATOMIC_ACQUIRE) < last)
    return VK_NOT_READY;
  uint64_t building = __atomic_load_n(&g_header->building, __ATOMIC_ACQUIRE);
  if (building && building <= last)
    return VK_NOT_READY;
  return __atomic_load_n(&g_header->build_failed, __ATOMIC_ACQUIRE) > before ? VK_ERROR_UNKNOWN : VK_SUCCESS;
}

void mvk_wait_serial(uint64_t serial)
{
    /* a short spin catches a quick reply without sleeping. */
    for (unsigned i = 0; i < 16000; i++) {
        if (__atomic_load_n(&g_header->done, __ATOMIC_ACQUIRE) >= serial)
            return;
        host_spin(i);
    }
    while (__atomic_load_n(&g_header->done, __ATOMIC_ACQUIRE) < serial && !g_header->lost)
        NtGdiMimeVkWait(g_wait_flags | serial, 0xFFFFFFFF);
}

/* how many watched semaphores the host saw reach their values. */
uint64_t mvk_events(void)
{
    return g_header ? __atomic_load_n(&g_header->events, __ATOMIC_ACQUIRE) : 0;
}

void mvk_wait_events_enter(void)
{
    if (g_header)
        __atomic_add_fetch(&g_header->wait_events, 1, __ATOMIC_SEQ_CST);
}

void mvk_wait_events_leave(void)
{
    if (g_header)
        __atomic_sub_fetch(&g_header->wait_events, 1, __ATOMIC_RELEASE);
}

NTSTATUS mvk_signal_event_op(const MvkSignalRequest *req, ULONG op)
{
  if (!g_header)
    return STATUS_INVALID_DEVICE_STATE;
  ULONG64 arg = g_wait_flags | MVK_WAIT_SIGNAL | (ULONG64)(ULONG_PTR)req;
  return NtGdiMimeVkWait(arg, op);
}

/* GetTickCount64 can stay unchanged for an entire display frame. */
static uint64_t counter_100ns(void)
{
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  uint64_t ticks = now.QuadPart;
  uint64_t freq = USER_SHARED_DATA->QpcFrequency;
  if (freq == 10000000)
    return ticks;
  return ticks / freq * 10000000 + (ticks % freq) * 10000000 / freq;
}

uint64_t mvk_deadline(uint64_t timeout_ns)
{
  if (!timeout_ns || timeout_ns == UINT64_MAX)
    return timeout_ns;
  return counter_100ns() + timeout_ns / 100 + (timeout_ns % 100 != 0);
}

uint64_t mvk_remaining(uint64_t deadline)
{
  if (!deadline || deadline == UINT64_MAX)
    return deadline;
  uint64_t now = counter_100ns();
  return now < deadline ? deadline - now : 0;
}

BOOL mvk_wait_events(uint64_t seen, uint64_t deadline, ULONG max_ms, BOOL spin)
{
  for (unsigned i = 0;; i++) {
    if (g_header->lost)
      return FALSE;
    if (__atomic_load_n(&g_header->events, __ATOMIC_ACQUIRE) != seen)
      return TRUE;

    if (!(i & 31)) {
      uint64_t left = mvk_remaining(deadline);
      if (!left)
        return FALSE;
      /* Keep only very short tails here and recheck for a lost device. */
      if (left >= 500 && (!spin || i >= 20000)) {
        uint64_t cap = (uint64_t)max_ms * 10000;
        ULONG ticks = left > cap ? (ULONG)cap : (ULONG)left;
        uint64_t wait = g_wait_flags | MVK_WAIT_EVENTS | seen;
        return NtGdiMimeVkWait(wait, ticks) == STATUS_SUCCESS;
      }
    }
    host_spin(i);
  }
}

static MvkDecoder g_reply_decoder;

static MvkDecoder *read_reply(MvkEncoder *e)
{
    uint64_t serial = submit(e, 0);
    mvk_wait_serial(serial);
    uint32_t status = 1;
    memcpy(&status, g_reply, 4);
    if (g_header->lost || status != 0) {
        ReleaseSRWLockExclusive(&g_reply_lock);
        return nullptr;
    }
    g_reply_decoder = (MvkDecoder){g_reply, g_reply + 8, g_reply + MVK_REPLY_SIZE, 0, nullptr, nullptr, 0, 0};
    return &g_reply_decoder;
}

/* The caller holds the reply slot until it has read the reply. */
MvkDecoder *mvk_call_wait(MvkEncoder *e)
{
  if (!e || e->overflow)
    return nullptr;
  AcquireSRWLockExclusive(&g_reply_lock);
  return read_reply(e);
}

/* A fence poll must not queue behind a blocking device wait. */
MvkDecoder *mvk_call_try_wait(MvkEncoder *e)
{
  if (!e || e->overflow || !TryAcquireSRWLockExclusive(&g_reply_lock))
    return nullptr;
  return read_reply(e);
}

void mvk_call_done(MvkDecoder *d)
{
    if (d)
        ReleaseSRWLockExclusive(&g_reply_lock);
}

/* ------------------------------------------------------------------ chains */

void mvk_put_chain(MvkEncoder *e, const void *next)
{
    const VkBaseInStructure *s = next;
    while (s && !mvk_struct_size(s->sType))
        s = s->pNext;
    if (!s) {
        mvk_put_u32(e, 0);
        return;
    }
    mvk_put_u32(e, (uint32_t)s->sType);
    mvk_put_chain_struct(e, s);
}

/* the sType of an output struct and the known sTypes of its chain, ending with 0. */
void mvk_put_out_shape(MvkEncoder *e, const VkBaseOutStructure *s)
{
    mvk_put_u32(e, (uint32_t)s->sType);
    for (const VkBaseOutStructure *n = s->pNext; n; n = n->pNext)
        if (mvk_struct_size(n->sType))
            mvk_put_u32(e, (uint32_t)n->sType);
    mvk_put_u32(e, 0);
}

/* the reply chain holds the known structs in the caller's order. */
void mvk_out_chain(MvkDecoder *d, void *next)
{
    uint32_t type = mvk_get_u32(d);
    if (!type)
        return;
    VkBaseOutStructure *s = next;
    while (s && (uint32_t)s->sType != type)
        s = s->pNext;
    if (!s) {
        d->error = 1;
        d->p = d->end;
        return;
    }
    mvk_out_chain_struct(d, s);
}

void mvk_skip_pointer(MvkDecoder *d)
{
    mvk_get_u32(d);
}

/* input struct decoders only run on the host. */
void *mvk_get_chain(MvkDecoder *d)
{
    return nullptr;
}

uint64_t mvk_get_handle(MvkDecoder *d, int dispatchable)
{
    return mvk_get_u64(d);
}

void mvk_process_detach(void)
{
    if (g_header)
        release_deferred(TRUE);
}

#ifndef MVK_EMBEDDED
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_DETACH)
        mvk_process_detach();
    return TRUE;
}
#endif

volatile uint64_t *mvk_mirrors(void) { return g_header ? g_header->mirror : nullptr; }

uint64_t mvk_done_serial(void)
{
    return g_header ? __atomic_load_n(&g_header->done, __ATOMIC_ACQUIRE) : 0;
}

BOOL mvk_can_segment(void)
{
  return g_header->segmented_recording != 0;
}

BOOL mvk_stream_ready(uint64_t serial, uint64_t done)
{
  /* The host publishes the reader before acknowledging the ring call. */
  if (serial > done)
    return FALSE;
  volatile uint64_t *slot = &g_header->reading[serial % MVK_STREAM_READERS];
  return __atomic_load_n(slot, __ATOMIC_ACQUIRE) != serial;
}

BOOL mvk_lost(void)
{
    return g_header && g_header->lost;
}
