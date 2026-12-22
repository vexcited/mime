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
        HalMimeHypercallUnlocked(MIME_HC_VK_CLOSE, other->Connection,
                                 0, 0, 0, 0, 0, nullptr);
        free_block(&other->Main, FALSE);
        W32Free(other);
    }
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
