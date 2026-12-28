/*
 * Vulkan connections use physically contiguous blocks shared with the host. the call block follows mime/mvk_wire.h;
 * mapped memory and command streams use additional blocks that the host reads or imports directly.
 */
#include "win32k.h"

#include <mime/mvk_wire.h>

typedef struct VK_BLOCK {
    struct VK_BLOCK *Next;
    PVOID Kernel;
    ULONG64 Pa;
    SIZE_T Size;
    PVOID Section;
    PVOID User;
    BOOLEAN Vram; /* Pa is a range of the host's for video memory. */
} VK_BLOCK;

/* how many processes hold a connection, so the screen need not look for presenting windows when none does. */
ULONG VkProcessCount;

typedef struct W32VK {
    ULONG Connection;
    MvkHeader *Header;
    VK_BLOCK Main;
    VK_BLOCK *Blocks;
    struct W32VK *Secondary;
} W32VK;

typedef struct VK_EVENT_WAIT {
  struct VK_EVENT_WAIT *Next;
  W32VK *Vk;
  PKEVENT Event;
  ULONG64 DeviceTag;
  ULONG Count;
  BOOLEAN Any;
  MvkSignalEntry Entries[];
} VK_EVENT_WAIT;

static KSPIN_LOCK g_vk_wait_lock;
static VK_EVENT_WAIT *g_vk_waits;
static volatile LONG g_vk_wait_count;

void VkInitialize(void)
{
  KeInitializeSpinLock(&g_vk_wait_lock);
}

static BOOLEAN vk_wait_satisfied(
  MvkHeader *h,
  const MvkSignalEntry *entries,
  ULONG count,
  BOOLEAN any
)
{
  if (__atomic_load_n(&h->lost, __ATOMIC_ACQUIRE))
    return TRUE;

  for (ULONG i = 0; i < count; i++) {
    ULONG64 val = __atomic_load_n(&h->mirror[entries[i].slot],
                                  __ATOMIC_SEQ_CST);
    BOOLEAN done = val >= entries[i].target;
    if (any && done)
      return TRUE;
    if (!any && !done)
      return FALSE;
  }

  return !any;
}

void NTAPI VkGpuInterrupt(void)
{
  if (!__atomic_load_n(&g_vk_wait_count, __ATOMIC_ACQUIRE))
    return;

  VK_EVENT_WAIT *done = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_vk_wait_lock, &irql);
  for (VK_EVENT_WAIT **link = &g_vk_waits; *link;) {
    VK_EVENT_WAIT *w = *link;
    MvkHeader *h = w->Vk->Header;
    if (vk_wait_satisfied(h, w->Entries, w->Count, w->Any)) {
      *link = w->Next;
      __atomic_sub_fetch(&h->wait_events, 1, __ATOMIC_SEQ_CST);
      __atomic_sub_fetch(&g_vk_wait_count, 1, __ATOMIC_RELEASE);
      w->Next = done;
      done = w;
    }
    else {
      link = &w->Next;
    }
  }
  KeReleaseSpinLock(&g_vk_wait_lock, irql);

  while (done) {
    VK_EVENT_WAIT *w = done;
    done = w->Next;
    KeSetEvent(w->Event, IO_NO_INCREMENT, FALSE);
    ObDereferenceObjectDeferDelete(w->Event);
    W32Free(w);
  }
}

static void vk_cancel_waits(W32VK *v, ULONG64 device_tag, BOOLEAN signal)
{
  if (!__atomic_load_n(&g_vk_wait_count, __ATOMIC_ACQUIRE))
    return;

  VK_EVENT_WAIT *removed = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_vk_wait_lock, &irql);
  for (VK_EVENT_WAIT **link = &g_vk_waits; *link;) {
    VK_EVENT_WAIT *w = *link;
    if (w->Vk == v && (!device_tag || w->DeviceTag == device_tag)) {
      *link = w->Next;
      __atomic_sub_fetch(&v->Header->wait_events, 1, __ATOMIC_SEQ_CST);
      __atomic_sub_fetch(&g_vk_wait_count, 1, __ATOMIC_RELEASE);
      w->Next = removed;
      removed = w;
    }
    else {
      link = &w->Next;
    }
  }
  KeReleaseSpinLock(&g_vk_wait_lock, irql);

  while (removed) {
    VK_EVENT_WAIT *w = removed;
    removed = w->Next;
    if (signal)
      KeSetEvent(w->Event, IO_NO_INCREMENT, FALSE);
    ObDereferenceObject(w->Event);
    W32Free(w);
  }
}

static NTSTATUS vk_signal_wait(W32VK *v, PVOID user_req)
{
  MvkSignalRequest req;
  SIZE_T head = offsetof(MvkSignalRequest, entries);
  NTSTATUS status = MimeCopyFromUser(&req, user_req, head);
  if (!NT_SUCCESS(status))
    return status;

  if (!req.count || req.count > MVK_SIGNAL_MAX)
    return STATUS_INVALID_PARAMETER;

  SIZE_T entries_bytes = (SIZE_T)req.count * sizeof(MvkSignalEntry);
  status = MimeCopyFromUser(
    req.entries,
    (PUCHAR)user_req + head,
    entries_bytes
  );
  if (!NT_SUCCESS(status))
    return status;

  for (ULONG i = 0; i < req.count; i++) {
    if (req.entries[i].slot >= MVK_MIRRORS)
      return STATUS_INVALID_PARAMETER;
  }

  PVOID obj = nullptr;
  status = ObReferenceObjectByHandle(
    (HANDLE)(ULONG_PTR)req.event_handle,
    EVENT_MODIFY_STATE,
    ExEventObjectType,
    UserMode,
    &obj,
    nullptr
  );
  if (!NT_SUCCESS(status))
    return status;

  VK_EVENT_WAIT *w = W32Alloc(sizeof(*w) + entries_bytes);
  if (!w) {
    ObDereferenceObject(obj);
    return STATUS_NO_MEMORY;
  }

  w->Vk = v;
  w->Event = (PKEVENT)obj;
  w->DeviceTag = req.device_tag;
  w->Count = req.count;
  w->Any = (req.flags & MVK_SIGNAL_FLAG_ANY) != 0;
  memcpy(w->Entries, req.entries, entries_bytes);

  MvkHeader *h = v->Header;
  BOOLEAN immediate = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_vk_wait_lock, &irql);
  __atomic_add_fetch(&h->wait_events, 1, __ATOMIC_SEQ_CST);
  if (vk_wait_satisfied(h, w->Entries, w->Count, w->Any)) {
    __atomic_sub_fetch(&h->wait_events, 1, __ATOMIC_SEQ_CST);
    immediate = TRUE;
  }
  else {
    w->Next = g_vk_waits;
    g_vk_waits = w;
    __atomic_add_fetch(&g_vk_wait_count, 1, __ATOMIC_RELEASE);
  }
  KeReleaseSpinLock(&g_vk_wait_lock, irql);

  if (immediate) {
    KeSetEvent(w->Event, IO_NO_INCREMENT, FALSE);
    ObDereferenceObject(w->Event);
    W32Free(w);
  }
  return STATUS_SUCCESS;
}

static NTSTATUS vk_signal_op(W32VK *v, PVOID user_req, ULONG op)
{
  if (!user_req)
    return STATUS_INVALID_PARAMETER;

  if (op == MVK_SIGNAL_WAIT)
    return vk_signal_wait(v, user_req);

  if (op == MVK_SIGNAL_CANCEL) {
    MvkSignalRequest req;
    SIZE_T head = offsetof(MvkSignalRequest, entries);
    NTSTATUS status = MimeCopyFromUser(&req, user_req, head);
    if (!NT_SUCCESS(status))
      return status;
    vk_cancel_waits(v, req.device_tag, (req.flags & MVK_SIGNAL_FLAG_SIGNAL) != 0);
    return STATUS_SUCCESS;
  }

  return STATUS_INVALID_PARAMETER;
}

/* skip unmapping after the process address space is gone. */
static void free_block(VK_BLOCK *b, BOOLEAN unmap)
{
    if (b->User && unmap)
        ZwUnmapViewOfSection(NtCurrentProcess(), b->User);
    if (b->Section)
        ObDereferenceObject(b->Section);
    if (b->Kernel)
        MmFreeContiguousPages(b->Kernel, b->Size);
    if (b->Vram)
        HalMimeHypercallUnlocked(MIME_HC_VK_RELEASE, b->Pa, 0, 0, 0, 0, 0, nullptr);
    b->User = b->Section = b->Kernel = nullptr;
    b->Vram = FALSE;
}

/*
 * made before the user lock is taken: clearing tens of megabytes takes a tenth of a second while the host backs the
 * pages again, which no other thread waits for.
 */
static NTSTATUS alloc_block(VK_BLOCK *b, SIZE_T size, BOOLEAN vram)
{
    memset(b, 0, sizeof(*b));
    b->Size = size;
    if (vram) {
        if (HalMimeHypercallUnlocked(MIME_HC_VK_RESERVE, size, 0, 0, 0, 0, 0, &b->Pa) != MIME_HC_STATUS_OK)
            return STATUS_NO_MEMORY;
        b->Vram = TRUE;
    } else {
        b->Kernel = MmAllocateContiguousPagesUnlocked(size);
        if (!b->Kernel)
            return STATUS_NO_MEMORY;
        b->Pa = (ULONG64)MmGetPhysicalAddress(b->Kernel).QuadPart;
    }
    NTSTATUS status = MmCreatePhysicalSection(b->Pa, size, &b->Section);
    if (NT_SUCCESS(status))
        status = MmMapSharedSectionUser(b->Section, PsGetCurrentProcess(), &b->User, TRUE);
    if (!NT_SUCCESS(status))
        free_block(b, TRUE);
    return status;
}

static W32VK *process_vk(void)
{
    W32PROCESS *p = PsGetProcessWin32Process(PsGetCurrentProcess());
    return p ? __atomic_load_n(&p->Vk, __ATOMIC_ACQUIRE) : nullptr;
}

static NTSTATUS copy_user_ptr(PVOID *dst, PVOID value)
{
    if (PsGetProcessWow64Process(PsGetCurrentProcess())) {
        ULONG v32 = (ULONG)(ULONG_PTR)value;
        return MimeCopyToUser(dst, &v32, sizeof(v32));
    }
    return MimeCopyToUser(dst, &value, sizeof(value));
}

/* DXGI embeds a second Vulkan driver with its own serials and object IDs. */
NTSTATUS NTAPI NtGdiMimeVkOpen(PVOID *base)
{
  NTSTATUS status = copy_user_ptr(base, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  W32VK *v = W32Alloc(sizeof(W32VK));
  if (!v)
    return STATUS_NO_MEMORY;

  status = alloc_block(&v->Main, MVK_CONNECTION_SIZE, FALSE);
  if (!NT_SUCCESS(status)) {
    W32Free(v);
    return status;
  }

  PVOID user = v->Main.User;
  UserEnter();
  W32PROCESS *p = W32GetProcess();
  W32VK *first = p ? p->Vk : nullptr;
  ULONG64 connection = 0;
  if (!p)
    status = STATUS_NO_MEMORY;
  else if (first && first->Secondary)
    status = STATUS_INVALID_DEVICE_STATE;
  else if (HalMimeHypercall(MIME_HC_VK_OPEN, v->Main.Pa, MVK_CONNECTION_SIZE,
                            0, 0, 0, 0, &connection) != MIME_HC_STATUS_OK)
    status = STATUS_DEVICE_NOT_READY;

  if (NT_SUCCESS(status)) {
    v->Connection = (ULONG)connection;
    v->Header = v->Main.Kernel;
    v->Header->secondary = first != nullptr;
    if (first)
      __atomic_store_n(&first->Secondary, v, __ATOMIC_RELEASE);
    else {
      __atomic_store_n(&p->Vk, v, __ATOMIC_RELEASE);
      __atomic_add_fetch(&VkProcessCount, 1, __ATOMIC_RELAXED);
    }
  }
  UserLeave();

  if (!NT_SUCCESS(status)) {
    free_block(&v->Main, TRUE);
    W32Free(v);
    return status;
  }
  return copy_user_ptr(base, user);
}

/* shared process memory for mapped buffers or command streams, or a place for video memory with MVK_BLOCK_VRAM. */
NTSTATUS NTAPI NtGdiMimeVkAlloc(SIZE_T size, PVOID *base, PULONG64 pa)
{
    BOOLEAN vram = (size & MVK_BLOCK_VRAM) != 0;
    size &= ~(SIZE_T)MVK_BLOCK_VRAM;
    if (size < 0x1000 || size > (vram ? 2048u << 20 : 256u << 20))
        return STATUS_INVALID_PARAMETER;
    size = (size + 0xFFFF) & ~(SIZE_T)0xFFFF;
    if (!process_vk())
        return STATUS_INVALID_DEVICE_STATE;
    VK_BLOCK *b = W32Alloc(sizeof(VK_BLOCK));
    NTSTATUS status = b ? alloc_block(b, size, vram) : STATUS_NO_MEMORY;
    UserEnter();
    W32VK *v = process_vk();
    if (NT_SUCCESS(status) && v) {
        b->Next = v->Blocks;
        v->Blocks = b;
    } else if (b) {
        if (NT_SUCCESS(status))
            free_block(b, TRUE);
        W32Free(b);
        b = nullptr;
        if (NT_SUCCESS(status))
            status = STATUS_INVALID_DEVICE_STATE;
    }
    PVOID user = b ? b->User : nullptr;
    ULONG64 phys = b ? b->Pa : 0;
    UserLeave();
    if (!NT_SUCCESS(status))
        return status;
    if (!NT_SUCCESS(copy_user_ptr(base, user)) || !NT_SUCCESS(MimeCopyToUser(pa, &phys, sizeof(phys))))
        return STATUS_ACCESS_VIOLATION;
    return STATUS_SUCCESS;
}

/*
 * memory of the guest is freed only after the host stops using the block, as required by Vulkan-1.dll. video memory
 * goes from the process ahead of the call that frees it, the host keeps the range until then.
 */
NTSTATUS NTAPI NtGdiMimeVkFree(PVOID base)
{
    UserEnter();
    W32VK *v = process_vk();
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    for (VK_BLOCK **link = v ? &v->Blocks : nullptr; link && *link; link = &(*link)->Next) {
        VK_BLOCK *b = *link;
        if (b->User == base) {
            *link = b->Next;
            free_block(b, TRUE);
            W32Free(b);
            status = STATUS_SUCCESS;
            break;
        }
    }
    UserLeave();
    return status;
}

/* Both connections outlive every thread in the process. */
static void kick(W32VK *v, BOOLEAN fast)
{
  for (; v; v = __atomic_load_n(&v->Secondary, __ATOMIC_ACQUIRE)) {
    MvkHeader *h = v->Header;
    if (!__atomic_load_n(&h->host_idle, __ATOMIC_ACQUIRE))
      continue;
    if (__atomic_load_n(&h->put, __ATOMIC_ACQUIRE) ==
        __atomic_load_n(&h->get, __ATOMIC_ACQUIRE))
      continue;
    if (fast)
      HalMimeHypercall(MIME_HC_VK_KICK, v->Connection, 0, 0, 0, 0, 0, nullptr);
    else
      HalMimeHypercallUnlocked(MIME_HC_VK_KICK, v->Connection, 0, 0, 0, 0, 0,
                               nullptr);
  }
}

BOOLEAN VkFastKick(ULONG64 *result)
{
  W32VK *v = process_vk();
  if (!v)
    return FALSE;
  kick(v, TRUE);
  *result = STATUS_SUCCESS;
  return TRUE;
}

NTSTATUS NTAPI NtGdiMimeVkKick(void)
{
  W32VK *v = process_vk();
  if (!v)
    return STATUS_INVALID_DEVICE_STATE;
  kick(v, FALSE);
  return STATUS_SUCCESS;
}

/* wait for the host count of reached semaphore values to change. */
static NTSTATUS wait_events(MvkHeader *h, ULONG64 seen, ULONG timeout_100ns)
{
  PKEVENT event = HalMimeGetGpuEvent();
  ULONG64 deadline = timeout_100ns == 0xFFFFFFFF ? UINT64_MAX
    : W32InterruptTime() + timeout_100ns;
  ULONG sleeps = 0;
  for (;;) {
    if (__atomic_load_n(&h->events, __ATOMIC_ACQUIRE) != seen)
      return STATUS_SUCCESS;
    if (h->lost)
      return STATUS_DEVICE_REMOVED;
    KeClearEvent(event);
    if (__atomic_load_n(&h->events, __ATOMIC_SEQ_CST) != seen)
      return STATUS_SUCCESS;

    NTSTATUS s = GpuWaitEvent(event, deadline, &sleeps);
    if (s != STATUS_SUCCESS)
      return s;
  }
}

/*
 * Wait for the host to execute serial. It interrupts when done passes
 * wait_serial. MVK_WAIT_EVENTS waits for the reached-semaphore count.
 */
NTSTATUS NTAPI NtGdiMimeVkWait(ULONG64 serial, ULONG timeout_100ns)
{
  W32VK *v = process_vk();
  if (v && (serial & MVK_WAIT_SECONDARY)) {
    v = __atomic_load_n(&v->Secondary, __ATOMIC_ACQUIRE);
    serial &= ~MVK_WAIT_SECONDARY;
  }
  if (!v)
    return STATUS_INVALID_DEVICE_STATE;

  if (serial & MVK_WAIT_SIGNAL)
    return vk_signal_op(v, (PVOID)(ULONG_PTR)(serial & ~MVK_WAIT_SIGNAL),
                        timeout_100ns);

  MvkHeader *h = v->Header;
  if (serial & MVK_WAIT_EVENTS)
    return wait_events(h, serial & ~MVK_WAIT_EVENTS, timeout_100ns);

  PKEVENT event = HalMimeGetGpuEvent();
  ULONG64 deadline = timeout_100ns == 0xFFFFFFFF ? UINT64_MAX
    : W32InterruptTime() + timeout_100ns;
  ULONG sleeps = 0;
  NTSTATUS status = STATUS_SUCCESS;
  for (;;) {
    if (__atomic_load_n(&h->done, __ATOMIC_ACQUIRE) >= serial)
      break;
    if (h->lost) {
      status = STATUS_DEVICE_REMOVED;
      break;
    }
    KeClearEvent(event);
    __atomic_store_n(&h->wait_serial, serial, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&h->done, __ATOMIC_SEQ_CST) >= serial)
      break;

    status = GpuWaitEvent(event, deadline, &sleeps);
    if (status != STATUS_SUCCESS)
      break;
  }
  ULONG64 expected = serial;
  __atomic_compare_exchange_n(&h->wait_serial, &expected, 0, FALSE,
                              __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
  return status;
}

/* close returns only after the host stops using the memory. */
void VkFreeProcess(W32PROCESS *p)
{
    W32VK *v = p->Vk;
    if (!v)
        return;
    if (v->Secondary) {
        W32VK *other = v->Secondary;
        vk_cancel_waits(other, 0, FALSE);
        HalMimeHypercallUnlocked(MIME_HC_VK_CLOSE, other->Connection,
                                 0, 0, 0, 0, 0, nullptr);
        free_block(&other->Main, FALSE);
        W32Free(other);
    }
    vk_cancel_waits(v, 0, FALSE);
    HalMimeHypercallUnlocked(MIME_HC_VK_CLOSE, v->Connection, 0, 0, 0, 0, 0, nullptr);
    while (v->Blocks) {
        VK_BLOCK *b = v->Blocks;
        v->Blocks = b->Next;
        free_block(b, FALSE);
        W32Free(b);
    }
    free_block(&v->Main, FALSE);
    p->Vk = nullptr;
    __atomic_sub_fetch(&VkProcessCount, 1, __ATOMIC_RELAXED);
    W32Free(v);
}
