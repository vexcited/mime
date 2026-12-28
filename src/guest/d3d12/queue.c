/*
 * command queues and fences. a queue submits to one of the device's Vulkan queues and a fence is a timeline
 * semaphore. cpu waits are Vulkan's, which the host's watcher serves without blocking the process's other calls,
 * even for values no submission signals yet.
 */
#include "d3d12_private.h"

/* ------------------------------------------------------------------ fences */

#define FENCE_POLL_LIMIT 3u
#define FENCE_STREAM_US 80u

static D12QueueOp *release_held(D12Device *device, D12QueueOp *done);
static void free_ops(D12QueueOp *op);

static D12Fence *fence_impl(ID3D12Fence1 *iface) { return CONTAINING_RECORD(iface, D12Fence, iface); }

D12Fence *D12FenceFrom(ID3D12Fence *iface) { return iface ? CONTAINING_RECORD(iface, D12Fence, iface) : nullptr; }

static UINT64 fence_advance_completed(D12Fence *fence, UINT64 value)
{
  UINT64 cur = __atomic_load_n(&fence->completed, __ATOMIC_ACQUIRE);

  while (value > cur) {
    if (__atomic_compare_exchange_n(
      &fence->completed,
      &cur,
      value,
      0,
      __ATOMIC_ACQ_REL,
      __ATOMIC_ACQUIRE
    )) {
      return value;
    }
  }

  return cur;
}

UINT64 D12FenceValue(D12Fence *fence)
{
  D12Device *device = fence->child.device;

  if (__atomic_load_n(&device->removed, __ATOMIC_ACQUIRE) != S_OK)
    return UINT64_MAX;

  /* Only a shared fence can be advanced by another device. */
  if (!(fence->flags & D3D12_FENCE_FLAG_SHARED)) {
    UINT64 known = __atomic_load_n(&fence->completed, __ATOMIC_ACQUIRE);
    if (known >= __atomic_load_n(&fence->queued, __ATOMIC_ACQUIRE))
      return known;
  }

  UINT64 value;
  VkResult r = device->vk.vkGetSemaphoreCounterValue(
    device->vk.device, fence->semaphore, &value
  );
  if (r == VK_SUCCESS)
    return fence_advance_completed(fence, value);

  D12DeviceLost(device, r);
  if (r == VK_ERROR_DEVICE_LOST)
    return UINT64_MAX;

  return __atomic_load_n(&fence->completed, __ATOMIC_ACQUIRE);
}

static VkResult fences_block(D12Device *device, UINT count, ID3D12Fence *const *fences, const UINT64 *values, BOOL any)
{
    VkSemaphore semaphores[64];
    count = D12_MIN(count, (UINT)RTL_NUMBER_OF(semaphores));
    for (UINT i = 0; i < count; i++)
        semaphores[i] = D12FenceFrom(fences[i])->semaphore;
    VkSemaphoreWaitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.flags = any ? VK_SEMAPHORE_WAIT_ANY_BIT : 0;
    wait.semaphoreCount = count;
    wait.pSemaphores = semaphores;
    wait.pValues = values;
    VkResult r = device->vk.vkWaitSemaphores(device->vk.device, &wait, UINT64_MAX);
    D12DeviceLost(device, r);
    return r;
}

static VkResult fence_block(D12Fence *fence, UINT64 value)
{
  ID3D12Fence *iface = (ID3D12Fence *)&fence->iface;
  VkResult r = fences_block(fence->child.device, 1, &iface, &value, FALSE);
  if (r == VK_SUCCESS)
    fence_advance_completed(fence, value);
  return r;
}

static BOOL grow_array(void **array, UINT *capacity, UINT count, SIZE_T size)
{
    if (count < *capacity)
        return TRUE;
    UINT grown = *capacity ? *capacity * 2 : 8;
    void *larger = *array ? HeapReAlloc(GetProcessHeap(), 0, *array, grown * size) : HeapAlloc(GetProcessHeap(), 0, grown * size);
    if (!larger)
        return FALSE;
    *array = larger;
    *capacity = grown;
    return TRUE;
}

static void wait_group_release(D12WaitGroup *g)
{
  if (g && InterlockedDecrement(&g->refs) == 0)
    HeapFree(GetProcessHeap(), 0, g);
}

/*
 * sets the events of satisfied waits, then waits for any waiting fence's next value or for the wake semaphore,
 * which a new wait signals. A fence nobody waits on any more is let go before the events are set, so a program that
 * wakes on its event and releases its objects finds nothing of the device still held by this thread.
 */
static DWORD WINAPI waiter_main(void *param)
{
    D12Device *device = param;
    VkSemaphore *semaphores = nullptr;
    UINT64 *values = nullptr;
    UINT capacity = 0;
    HANDLE *fired = nullptr;
    D12Fence **done = nullptr;
    UINT fired_count = 0, fired_capacity = 0, done_count = 0, done_capacity = 0;
    BOOL gone = FALSE;
    device->waiter_id = GetCurrentThreadId();
    device->waiter_exit = &gone;
    while (!__atomic_load_n(&device->waiter_stop, __ATOMIC_ACQUIRE)) {
        UINT n = 0;
        UINT64 wakes = 0;
        BOOL stopping = FALSE;
        AcquireSRWLockExclusive(&device->fence_lock);
        BOOL any_group_done = FALSE;
        for (D12Fence **link = &device->waiting_fences; *link;) {
            D12Fence *fence = *link;
            UINT64 value = D12FenceValue(fence);
            AcquireSRWLockExclusive(&fence->lock);
            for (UINT i = 0; i < fence->wait_count;) {
                D12FenceWait w = fence->waits[i];
                if (w.group && __atomic_load_n(&w.group->done, __ATOMIC_ACQUIRE)) {
                    fence->waits[i] = fence->waits[--fence->wait_count];
                    wait_group_release(w.group);
                } else if (w.value <= value) {
                    fence->waits[i] = fence->waits[--fence->wait_count];
                    if (w.group) {
                        if (InterlockedDecrement(&w.group->remaining) == 0) {
                            __atomic_store_n(&w.group->done, 1, __ATOMIC_RELEASE);
                            any_group_done = TRUE;
                            if (grow_array((void **)&fired, &fired_capacity, fired_count, sizeof(*fired)))
                                fired[fired_count++] = w.group->event;
                            else
                                SetEvent(w.group->event);
                        }
                        wait_group_release(w.group);
                    } else {
                        if (grow_array((void **)&fired, &fired_capacity, fired_count, sizeof(*fired)))
                            fired[fired_count++] = w.event;
                        else
                            SetEvent(w.event);
                    }
                } else {
                    i++;
                }
            }
            BOOL empty = !fence->wait_count;
            ReleaseSRWLockExclusive(&fence->lock);
            if (empty) {
                *link = fence->next_waiting;
                fence->next_waiting = nullptr;
                fence->waiter_target = 0;
                if (grow_array((void **)&done, &done_capacity, done_count, sizeof(*done)))
                    done[done_count++] = fence;
                else
                    fence->iface.lpVtbl->Release(&fence->iface);
                continue;
            }
            link = &fence->next_waiting;
        }
        /* Prune sibling waits of any multi-fence group that just completed. */
        if (any_group_done) {
            for (D12Fence **link = &device->waiting_fences; *link;) {
                D12Fence *fence = *link;
                AcquireSRWLockExclusive(&fence->lock);
                for (UINT i = 0; i < fence->wait_count;) {
                    D12WaitGroup *g = fence->waits[i].group;
                    if (g && __atomic_load_n(&g->done, __ATOMIC_ACQUIRE)) {
                        fence->waits[i] = fence->waits[--fence->wait_count];
                        wait_group_release(g);
                    } else {
                        i++;
                    }
                }
                BOOL empty = !fence->wait_count;
                ReleaseSRWLockExclusive(&fence->lock);
                if (empty) {
                    *link = fence->next_waiting;
                    fence->next_waiting = nullptr;
                    fence->waiter_target = 0;
                    if (grow_array((void **)&done, &done_capacity, done_count, sizeof(*done)))
                        done[done_count++] = fence;
                    else
                        fence->iface.lpVtbl->Release(&fence->iface);
                    continue;
                }
                link = &fence->next_waiting;
            }
        }
        for (D12Fence *fence = device->waiting_fences; fence; fence = fence->next_waiting) {
            UINT64 next = UINT64_MAX;
            AcquireSRWLockShared(&fence->lock);
            for (UINT i = 0; i < fence->wait_count; i++)
                next = D12_MIN(next, fence->waits[i].value);
            ReleaseSRWLockShared(&fence->lock);
            if (n + 2 > capacity) {
                UINT grown = capacity ? capacity * 2 : 16;
                VkSemaphore *s = HeapAlloc(GetProcessHeap(), 0, grown * sizeof(*s));
                UINT64 *v = HeapAlloc(GetProcessHeap(), 0, grown * sizeof(*v));
                if (s && v) {
                    if (n) {
                        memcpy(s, semaphores, n * sizeof(*s));
                        memcpy(v, values, n * sizeof(*v));
                    }
                    HeapFree(GetProcessHeap(), 0, semaphores);
                    HeapFree(GetProcessHeap(), 0, values);
                    semaphores = s, values = v, capacity = grown;
                } else {
                    HeapFree(GetProcessHeap(), 0, s);
                    HeapFree(GetProcessHeap(), 0, v);
                }
            }
            if (n + 1 < capacity) {
                semaphores[n] = fence->semaphore;
                values[n++] = next;
                fence->waiter_target = next;
            }
            else {
                fence->waiter_target = 0;
            }
        }
        BOOL removed = __atomic_load_n(&device->removed, __ATOMIC_ACQUIRE)
                       != S_OK;
        stopping = __atomic_load_n(&device->waiter_stop, __ATOMIC_ACQUIRE) != 0;
        if (n && !stopping && !removed) {
            wakes = (UINT64)device->waiter_wakes;
            device->waiter_in_vk = TRUE;
            device->waiter_woke = FALSE;
        }
        ReleaseSRWLockExclusive(&device->fence_lock);
        /* the last reference of a program that has let go of everything is this one, and ends the device here. */
        for (UINT i = 0; i < done_count; i++)
            done[i]->iface.lpVtbl->Release(&done[i]->iface);
        for (UINT i = 0; i < fired_count; i++)
            SetEvent(fired[i]);
        done_count = fired_count = 0;
        if (gone || stopping)
            break;
        if (!n && !removed) {
            AcquireSRWLockExclusive(&device->fence_lock);
            while (
              !device->waiting_fences &&
              !__atomic_load_n(&device->waiter_stop, __ATOMIC_ACQUIRE) &&
              InterlockedCompareExchange(
                (volatile LONG *)&device->removed, 0, 0
              ) == S_OK
            ) {
                SleepConditionVariableSRW(
                  &device->waiter_cv, &device->fence_lock, INFINITE, 0
                );
            }
            ReleaseSRWLockExclusive(&device->fence_lock);
            if (
              InterlockedCompareExchange(
                (volatile LONG *)&device->removed, 0, 0
              ) == S_OK
            ) {
                continue;
            }
        }
        VkResult wr = VK_SUCCESS;
        if (n && !removed) {
            VkSemaphore wake = device->waiter_wake;
            UINT64 woken = wakes + 1;
            VkSemaphoreWaitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.flags = VK_SEMAPHORE_WAIT_ANY_BIT;
            wait.semaphoreCount = n + 1;
            semaphores[n] = wake;
            values[n] = woken;
            wait.pSemaphores = semaphores;
            wait.pValues = values;
            wr = device->vk.vkWaitSemaphores(device->vk.device, &wait, UINT64_MAX);
            AcquireSRWLockExclusive(&device->fence_lock);
            device->waiter_in_vk = FALSE;
            ReleaseSRWLockExclusive(&device->fence_lock);
        }
        if (wr == VK_ERROR_DEVICE_LOST)
            D12DeviceLost(device, wr);
        if (wr == VK_ERROR_DEVICE_LOST ||
            __atomic_load_n(&device->removed, __ATOMIC_ACQUIRE) != S_OK) {
            AcquireSRWLockExclusive(&device->fence_lock);
            while (device->waiting_fences) {
                D12Fence *fence = device->waiting_fences;
                device->waiting_fences = fence->next_waiting;
                fence->next_waiting = nullptr;
                fence->waiter_target = 0;
                AcquireSRWLockExclusive(&fence->lock);
                for (UINT i = 0; i < fence->wait_count; i++) {
                    D12FenceWait w = fence->waits[i];
                    if (w.group) {
                        if (InterlockedExchange(&w.group->done, 1) == 0)
                            SetEvent(w.group->event);
                        wait_group_release(w.group);
                    } else {
                        SetEvent(w.event);
                    }
                }
                fence->wait_count = 0;
                ReleaseSRWLockExclusive(&fence->lock);
                if (grow_array((void **)&done, &done_capacity, done_count, sizeof(*done)))
                    done[done_count++] = fence;
                else
                    fence->iface.lpVtbl->Release(&fence->iface);
            }
            ReleaseSRWLockExclusive(&device->fence_lock);
            for (UINT i = 0; i < done_count; i++)
                done[i]->iface.lpVtbl->Release(&done[i]->iface);
            break;
        }
    }
    HeapFree(GetProcessHeap(), 0, semaphores);
    HeapFree(GetProcessHeap(), 0, values);
    HeapFree(GetProcessHeap(), 0, fired);
    HeapFree(GetProcessHeap(), 0, done);
    return 0;
}

void D12FenceWake(D12Device *device)
{
  if (!device->waiter || GetCurrentThreadId() == device->waiter_id)
    return;

  AcquireSRWLockExclusive(&device->fence_lock);
  BOOL in_vk = device->waiter_in_vk;
  if (in_vk && !device->waiter_woke) {
    device->waiter_woke = TRUE;
    VkSemaphoreSignalInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    signal.semaphore = device->waiter_wake;
    signal.value = (UINT64)++device->waiter_wakes;
    device->vk.vkSignalSemaphore(device->vk.device, &signal);
  }
  ReleaseSRWLockExclusive(&device->fence_lock);
  if (!in_vk)
    WakeAllConditionVariable(&device->waiter_cv);
}

static void fence_destroy_now(D12Fence *fence)
{
  D12Device *device = fence->child.device;
  if (fence->entry)
    device->shared.adapter->lpVtbl->ReleaseSemaphore(
      device->shared.adapter, device->shared.vk, fence->entry
    );
  else
    device->vk.vkDestroySemaphore(device->vk.device, fence->semaphore, nullptr);
  MimeShareClose(&fence->share);
  HeapFree(GetProcessHeap(), 0, fence->gpu_signals);
  HeapFree(GetProcessHeap(), 0, fence->waits);
  D12ChildRelease(&fence->child);
  HeapFree(GetProcessHeap(), 0, fence);
}

static void fence_note_kernel_wait(D12Fence *fence, UINT64 value)
{
  UINT64 cur = __atomic_load_n(&fence->kernel_wait_max, __ATOMIC_ACQUIRE);
  while (value > cur) {
    if (__atomic_compare_exchange_n(
      &fence->kernel_wait_max, &cur, value, 0,
      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE
    ))
      break;
  }
}

static void fence_sweep_deferred(D12Device *device, BOOL all)
{
  if (!__atomic_load_n(&device->deferred_fences, __ATOMIC_ACQUIRE))
    return;

  D12Fence *ready = nullptr;
  AcquireSRWLockExclusive(&device->fence_lock);
  for (D12Fence **link = &device->deferred_fences; *link;) {
    D12Fence *f = *link;
    UINT64 target = __atomic_load_n(&f->kernel_wait_max, __ATOMIC_ACQUIRE);
    if (all || D12FenceValue(f) >= target) {
      *link = f->next_deferred;
      f->next_deferred = ready;
      ready = f;
    }
    else {
      link = &f->next_deferred;
    }
  }
  ReleaseSRWLockExclusive(&device->fence_lock);

  while (ready) {
    D12Fence *f = ready;
    ready = f->next_deferred;
    fence_destroy_now(f);
  }
}

void D12FenceWaiterStop(D12Device *device)
{
    if (device->vk.vkMxCancelEvents)
        device->vk.vkMxCancelEvents(device->vk.device, (uint64_t)(uintptr_t)device, 0);
    fence_sweep_deferred(device, TRUE);
    if (!device->waiter)
        return;
    __atomic_store_n(&device->waiter_stop, TRUE, __ATOMIC_RELEASE);
    if (GetCurrentThreadId() == device->waiter_id) {
        /* the waiter let go of the last reference itself, and leaves its loop when this returns. */
        *device->waiter_exit = TRUE;
        CloseHandle(device->waiter);
        device->waiter = nullptr;
        return;
    }
    D12FenceWake(device);
    WaitForSingleObject(device->waiter, INFINITE);
    CloseHandle(device->waiter);
    device->waiter = nullptr;
}

static HRESULT add_wait_locked(D12Device *device, D12Fence *fence, UINT64 value, HANDLE event,
                               D12WaitGroup *group, BOOL *need_vk_wake_out)
{
    AcquireSRWLockExclusive(&fence->lock);
    if (fence->wait_count == fence->wait_capacity) {
        UINT capacity = fence->wait_capacity ? fence->wait_capacity * 2 : 8;
        D12FenceWait *waits = fence->waits ? HeapReAlloc(GetProcessHeap(), 0, fence->waits, capacity * sizeof(*waits))
                                           : HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(*waits));
        if (!waits) {
            ReleaseSRWLockExclusive(&fence->lock);
            return E_OUTOFMEMORY;
        }
        fence->waits = waits;
        fence->wait_capacity = capacity;
    }
    fence->waits[fence->wait_count++] = (D12FenceWait){value, event, group};
    BOOL listed = fence->wait_count > 1 || fence->next_waiting || device->waiting_fences == fence;
    ReleaseSRWLockExclusive(&fence->lock);
    if (!listed) {
        fence->iface.lpVtbl->AddRef(&fence->iface);
        fence->next_waiting = device->waiting_fences;
        device->waiting_fences = fence;
        fence->waiter_target = 0;
    }
    if (!listed || !fence->waiter_target || value < fence->waiter_target)
        *need_vk_wake_out = TRUE;
    return S_OK;
}

static HRESULT add_wait(D12Fence *fence, UINT64 value, HANDLE event)
{
    D12Device *device = fence->child.device;
    AcquireSRWLockExclusive(&device->fence_lock);
    if (!device->waiter && !(device->waiter = CreateThread(nullptr, 0, waiter_main, device, 0, nullptr))) {
        ReleaseSRWLockExclusive(&device->fence_lock);
        return E_OUTOFMEMORY;
    }
    BOOL need_vk_wake = FALSE;
    HRESULT hr = add_wait_locked(device, fence, value, event, nullptr, &need_vk_wake);
    BOOL in_vk = device->waiter_in_vk;
    if (SUCCEEDED(hr) && need_vk_wake && in_vk && !device->waiter_woke &&
        GetCurrentThreadId() != device->waiter_id) {
      device->waiter_woke = TRUE;
      VkSemaphoreSignalInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      signal.semaphore = device->waiter_wake;
      signal.value = (UINT64)++device->waiter_wakes;
      device->vk.vkSignalSemaphore(device->vk.device, &signal);
    }
    ReleaseSRWLockExclusive(&device->fence_lock);
    if (SUCCEEDED(hr) && !in_vk)
      WakeAllConditionVariable(&device->waiter_cv);
    return hr;
}

static HRESULT STDMETHODCALLTYPE fence_query(ID3D12Fence1 *iface, REFIID riid, void **out)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ID3D12Object) ||
        IsEqualGUID(riid, &IID_ID3D12DeviceChild) || IsEqualGUID(riid, &IID_ID3D12Pageable) ||
        IsEqualGUID(riid, &IID_ID3D12Fence) || IsEqualGUID(riid, &IID_ID3D12Fence1)) {
        iface->lpVtbl->AddRef(iface);
        *out = iface;
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE fence_add_ref(ID3D12Fence1 *iface) { return InterlockedIncrement(&fence_impl(iface)->child.refs); }

static ULONG STDMETHODCALLTYPE fence_release(ID3D12Fence1 *iface)
{
  D12Fence *fence = fence_impl(iface);
  ULONG refs = InterlockedDecrement(&fence->child.refs);
  if (!refs) {
    D12Device *device = fence->child.device;
    UINT64 target = __atomic_load_n(&fence->kernel_wait_max, __ATOMIC_ACQUIRE);
    BOOL pending = target > 0 &&
      __atomic_load_n(&device->removed, __ATOMIC_ACQUIRE) == S_OK &&
      (__atomic_load_n(&fence->queued, __ATOMIC_ACQUIRE) >= target ||
       (fence->flags & D3D12_FENCE_FLAG_SHARED)) &&
      D12FenceValue(fence) < target;
    if (pending) {
      AcquireSRWLockExclusive(&device->fence_lock);
      fence->next_deferred = device->deferred_fences;
      device->deferred_fences = fence;
      ReleaseSRWLockExclusive(&device->fence_lock);
      return 0;
    }
    fence_destroy_now(fence);
  }
  return refs;
}

static HRESULT STDMETHODCALLTYPE fence_get_private_data(ID3D12Fence1 *iface, REFGUID guid, UINT *size, void *data)
{
    return MimePrivateGet(&fence_impl(iface)->child.data, guid, size, data);
}

static HRESULT STDMETHODCALLTYPE fence_set_private_data(ID3D12Fence1 *iface, REFGUID guid, UINT size, const void *data)
{
    return MimePrivateSet(&fence_impl(iface)->child.data, guid, size, data);
}

static HRESULT STDMETHODCALLTYPE fence_set_private_data_interface(ID3D12Fence1 *iface, REFGUID guid,
                                                                  const IUnknown *data)
{
    return MimePrivateSetInterface(&fence_impl(iface)->child.data, guid, data);
}

static HRESULT STDMETHODCALLTYPE fence_set_name(ID3D12Fence1 *iface, LPCWSTR name) { return S_OK; }

static HRESULT STDMETHODCALLTYPE fence_get_device(ID3D12Fence1 *iface, REFIID riid, void **device)
{
    return D12ChildGetDevice(&fence_impl(iface)->child, riid, device);
}

static UINT64 fence_poll(D12Fence *fence, UINT64 wait)
{
  D12Device *device = fence->child.device;
  UINT64 value = D12FenceValue(fence);
  UINT64 target = __atomic_load_n(&fence->queued, __ATOMIC_ACQUIRE);
  UINT64 goal = wait ? wait : target;
  if (value >= goal || goal > target || !device->vk.vkMxPollSemaphore)
    return value;

  UINT left = __atomic_load_n(&fence->remaining_queries, __ATOMIC_RELAXED);
  if (!left || (wait && wait != target))
    return value;

  /* A stream of small submissions should not drain the queue on every
   * check. Remember the first check in case an event wait follows it. */
  BOOL streaming = __atomic_load_n(&fence->streaming, __ATOMIC_RELAXED);
  if (wait && streaming && left != FENCE_POLL_LIMIT - 1)
    return value;
  BOOL defer = !wait && streaming;
  if (defer && left != FENCE_POLL_LIMIT)
    return value;

  UINT next = wait ? 0 : left - 1;
  BOOL claimed = __atomic_compare_exchange_n(
    &fence->remaining_queries,
    &left,
    next,
    FALSE,
    __ATOMIC_RELAXED,
    __ATOMIC_RELAXED
  );
  if (!claimed || defer)
    return value;

  UINT64 observed;
  VkResult r = device->vk.vkMxPollSemaphore(
    device->vk.device, fence->semaphore,
    wait || left < FENCE_POLL_LIMIT ? goal : 0, &observed
  );
  if (r == VK_SUCCESS)
    return fence_advance_completed(fence, observed);
  if (r == VK_ERROR_DEVICE_LOST) {
    D12DeviceLost(device, r);
    return UINT64_MAX;
  }
  return value;
}

static UINT64 STDMETHODCALLTYPE fence_get_completed_value(ID3D12Fence1 *iface)
{
  return fence_poll(fence_impl(iface), 0);
}

static HRESULT STDMETHODCALLTYPE fence_set_event_on_completion(
  ID3D12Fence1 *iface, UINT64 value, HANDLE event
)
{
  D12Fence *fence = fence_impl(iface);
  D12Device *device = fence->child.device;
  fence_sweep_deferred(device, FALSE);
  if (!value || fence_poll(fence, value) >= value) {
    if (event)
      SetEvent(event);
    return S_OK;
  }
  if (!event) {
    fence_block(fence, value);
    return S_OK;
  }
  if (device->vk.vkMxSignalEvent) {
    UINT32 kflags = (fence->flags & D3D12_FENCE_FLAG_SHARED)
      ? MVK_SIGNAL_FLAG_SHARED : 0;
    VkResult r = device->vk.vkMxSignalEvent(
      device->vk.device, (uint64_t)(uintptr_t)device,
      1, &fence->semaphore, &value, kflags, event
    );
    if (r == VK_SUCCESS) {
      fence_note_kernel_wait(fence, value);
      return S_OK;
    }
    if (r == VK_ERROR_INVALID_EXTERNAL_HANDLE)
      return E_INVALIDARG;
  }
  return add_wait(fence, value, event);
}

/*
 * Vulkan timelines only go up: a value at or below the current one is not signalled again. queues holding back a
 * wait for the value go on, after the signal so a submission that waits for it under the lock is not held up.
 */
static void fence_prune_gpu_signals(D12Fence *fence, UINT64 completed)
{
  UINT keep = 0;

  while (keep < fence->gpu_signal_count && fence->gpu_signals[keep] <= completed)
    keep++;

  if (keep) {
    fence->gpu_signal_count -= keep;
    if (fence->gpu_signal_count) {
      memmove(
        fence->gpu_signals,
        fence->gpu_signals + keep,
        fence->gpu_signal_count * sizeof(*fence->gpu_signals)
      );
    }
  }

  if (fence->gpu_overflow <= completed)
    fence->gpu_overflow = 0;
  if (!fence->gpu_signal_count && !fence->gpu_overflow && fence->gpu_queued <= completed)
    fence->last_signal_queue = VK_NULL_HANDLE;
}

static void fence_record_gpu_signal(D12Fence *fence, UINT64 value)
{
  UINT64 completed = __atomic_load_n(&fence->completed, __ATOMIC_ACQUIRE);
  fence_prune_gpu_signals(fence, completed);

  if (fence->gpu_signal_count == fence->gpu_signal_capacity) {
    completed = D12FenceValue(fence);
    fence_prune_gpu_signals(fence, completed);
  }

  if (grow_array(
    (void **)&fence->gpu_signals,
    &fence->gpu_signal_capacity,
    fence->gpu_signal_count,
    sizeof(*fence->gpu_signals)
  )) {
    fence->gpu_signals[fence->gpu_signal_count++] = value;
  }
  else {
    fence->gpu_overflow = value;
  }
}

static HRESULT STDMETHODCALLTYPE fence_signal(ID3D12Fence1 *iface, UINT64 value)
{
  D12Fence *fence = fence_impl(iface);
  D12Device *device = fence->child.device;
  BOOL higher = FALSE;
  D12QueueOp *done = nullptr;

  for (;;) {
    AcquireSRWLockExclusive(&device->submit_lock);
    UINT64 completed = D12FenceValue(fence);
    fence_prune_gpu_signals(fence, completed);

    if (value <= completed) {
      if (value > fence->queued)
        __atomic_store_n(&fence->queued, value, __ATOMIC_RELEASE);
      done = release_held(device, nullptr);
      ReleaseSRWLockExclusive(&device->submit_lock);
      break;
    }

    UINT64 wait_target = 0;
    for (UINT i = 0; i < fence->gpu_signal_count; i++) {
      if (fence->gpu_signals[i] <= value)
        wait_target = fence->gpu_signals[i];
      else
        break;
    }
    if (fence->gpu_overflow > wait_target && fence->gpu_overflow <= value)
      wait_target = fence->gpu_overflow;

    if (wait_target > completed) {
      /* Wait only for in-flight GPU signals <= value so higher waits cannot deadlock. */
      ReleaseSRWLockExclusive(&device->submit_lock);
      VkResult wr = fence_block(fence, wait_target);
      if (wr != VK_SUCCESS)
        return wr == VK_ERROR_DEVICE_LOST ? DXGI_ERROR_DEVICE_REMOVED : E_FAIL;
      continue;
    }

    VkSemaphoreSignalInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    info.semaphore = fence->semaphore;
    info.value = value;
    VkResult sr = device->vk.vkSignalSemaphore(device->vk.device, &info);
    if (sr != VK_SUCCESS) {
      D12DeviceLost(device, sr);
      ReleaseSRWLockExclusive(&device->submit_lock);
      return sr == VK_ERROR_DEVICE_LOST ? DXGI_ERROR_DEVICE_REMOVED : E_FAIL;
    }

    fence_advance_completed(fence, value);
    if (value > fence->queued)
      __atomic_store_n(&fence->queued, value, __ATOMIC_RELEASE);
    if (!fence->gpu_signal_count && !fence->gpu_overflow)
      fence->last_signal_queue = VK_NULL_HANDLE;
    higher = TRUE;
    done = release_held(device, nullptr);
    ReleaseSRWLockExclusive(&device->submit_lock);
    break;
  }

  free_ops(done);
  if (higher && device->waiter) {
    AcquireSRWLockShared(&device->fence_lock);
    BOOL need_wake = FALSE;
    if (device->waiter_in_vk && !fence->waiter_target) {
      AcquireSRWLockShared(&fence->lock);
      need_wake = fence->wait_count != 0;
      ReleaseSRWLockShared(&fence->lock);
    }
    ReleaseSRWLockShared(&device->fence_lock);
    if (need_wake)
      D12FenceWake(device);
  }
  return S_OK;
}

static D3D12_FENCE_FLAGS STDMETHODCALLTYPE fence_get_creation_flags(ID3D12Fence1 *iface)
{
    return fence_impl(iface)->flags;
}

static const struct ID3D12Fence1Vtbl g_fence_vtbl = {
    fence_query,
    fence_add_ref,
    fence_release,
    fence_get_private_data,
    fence_set_private_data,
    fence_set_private_data_interface,
    fence_set_name,
    fence_get_device,
    fence_get_completed_value,
    fence_set_event_on_completion,
    fence_signal,
    fence_get_creation_flags,
};

static D12Fence *alloc_fence(D12Device *device, UINT64 value, D3D12_FENCE_FLAGS flags)
{
    D12Fence *fence = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*fence));
    if (!fence)
        return nullptr;
    fence->iface.lpVtbl = &g_fence_vtbl;
    fence->flags = flags;
    fence->completed = fence->queued = value;
    InitializeSRWLock(&fence->lock);
    fence->child.refs = 1;
    D12ChildInit(&fence->child, device);
    return fence;
}

HRESULT D12CreateFence(D12Device *device, UINT64 value, D3D12_FENCE_FLAGS flags, D12Fence **out)
{
    fence_sweep_deferred(device, FALSE);
    D12Fence *fence = alloc_fence(device, value, flags);
    if (!fence)
        return E_OUTOFMEMORY;
    /* a shared fence's payload is exported to other devices as a descriptor. */
    VkExportSemaphoreCreateInfo export = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, nullptr,
                                          VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = value;
    if (flags & D3D12_FENCE_FLAG_SHARED)
        type.pNext = &export;
    VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    if (device->vk.vkCreateSemaphore(device->vk.device, &info, nullptr, &fence->semaphore) != VK_SUCCESS) {
        D12ChildRelease(&fence->child);
        HeapFree(GetProcessHeap(), 0, fence);
        return E_OUTOFMEMORY;
    }
    *out = fence;
    return S_OK;
}

/* SetEventOnMultipleFenceCompletion: registers a grouped wait for all or any fences. */
HRESULT D12SetEventOnFences(D12Device *device, ID3D12Fence *const *fences, const UINT64 *values, UINT count,
                            UINT flags, HANDLE event)
{
    if (!count || !fences || !values)
        return E_INVALIDARG;
    BOOL any = (flags & 1) != 0;
    D12Fence *local_f[64];
    UINT64 local_v[64];
    D12Fence **pending_f = count <= RTL_NUMBER_OF(local_f)
      ? local_f
      : HeapAlloc(GetProcessHeap(), 0, count * sizeof(*pending_f));
    UINT64 *pending_v = count <= RTL_NUMBER_OF(local_v)
      ? local_v
      : HeapAlloc(GetProcessHeap(), 0, count * sizeof(*pending_v));
    if (!pending_f || !pending_v) {
        if (pending_f && pending_f != local_f)
            HeapFree(GetProcessHeap(), 0, pending_f);
        if (pending_v && pending_v != local_v)
            HeapFree(GetProcessHeap(), 0, pending_v);
        return E_OUTOFMEMORY;
    }

    UINT done = 0, pending = 0;
    for (UINT i = 0; i < count; i++) {
        D12Fence *f = D12FenceFrom(fences[i]);
        if (!f) {
            if (pending_f != local_f)
                HeapFree(GetProcessHeap(), 0, pending_f);
            if (pending_v != local_v)
                HeapFree(GetProcessHeap(), 0, pending_v);
            return E_INVALIDARG;
        }
        if (D12FenceValue(f) >= values[i]) {
            done++;
        } else {
            pending_f[pending] = f;
            pending_v[pending] = values[i];
            pending++;
        }
    }

    HRESULT hr = S_OK;
    BOOL handled = FALSE;
    fence_sweep_deferred(device, FALSE);
    if (done == count || (any && done)) {
        if (event)
            SetEvent(event);
        handled = TRUE;
    } else if (!event) {
        fences_block(device, count, fences, values, any);
        handled = TRUE;
    } else if (pending <= MVK_SIGNAL_MAX && device->vk.vkMxSignalEvent) {
        VkSemaphore sems[MVK_SIGNAL_MAX];
        UINT32 kflags = any ? MVK_SIGNAL_FLAG_ANY : 0;
        for (UINT i = 0; i < pending; i++) {
            sems[i] = pending_f[i]->semaphore;
            if (pending_f[i]->flags & D3D12_FENCE_FLAG_SHARED)
                kflags |= MVK_SIGNAL_FLAG_SHARED;
        }
        VkResult r = device->vk.vkMxSignalEvent(
          device->vk.device, (uint64_t)(uintptr_t)device,
          pending, sems, pending_v, kflags, event
        );
        if (r == VK_SUCCESS) {
            for (UINT i = 0; i < pending; i++)
                fence_note_kernel_wait(pending_f[i], pending_v[i]);
            handled = TRUE;
        } else if (r == VK_ERROR_INVALID_EXTERNAL_HANDLE) {
            hr = E_INVALIDARG;
            handled = TRUE;
        }
    }

    if (handled) {
    } else if (pending == 1) {
        hr = add_wait(pending_f[0], pending_v[0], event);
    } else {
        D12WaitGroup *group = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*group));
        if (!group) {
            hr = E_OUTOFMEMORY;
        } else {
            group->event = event;
            group->remaining = any ? 1 : (LONG)pending;
            group->refs = (LONG)pending;
            group->done = 0;
            AcquireSRWLockExclusive(&device->fence_lock);
            if (!device->waiter &&
                !(device->waiter = CreateThread(nullptr, 0, waiter_main, device, 0, nullptr))) {
                ReleaseSRWLockExclusive(&device->fence_lock);
                HeapFree(GetProcessHeap(), 0, group);
                hr = E_OUTOFMEMORY;
            } else {
                BOOL need_vk_wake = FALSE;
                UINT added = 0;
                for (; added < pending; added++) {
                    hr = add_wait_locked(device, pending_f[added], pending_v[added],
                                         nullptr, group, &need_vk_wake);
                    if (FAILED(hr))
                        break;
                }
                if (FAILED(hr)) {
                    __atomic_store_n(&group->done, 1, __ATOMIC_RELEASE);
                    for (UINT k = added; k < pending; k++)
                        wait_group_release(group);
                }
                BOOL in_vk = device->waiter_in_vk;
                if (added && need_vk_wake && in_vk && !device->waiter_woke &&
                    GetCurrentThreadId() != device->waiter_id) {
                    device->waiter_woke = TRUE;
                    VkSemaphoreSignalInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
                    signal.semaphore = device->waiter_wake;
                    signal.value = (UINT64)++device->waiter_wakes;
                    device->vk.vkSignalSemaphore(device->vk.device, &signal);
                }
                ReleaseSRWLockExclusive(&device->fence_lock);
                if (added && !in_vk)
                    WakeAllConditionVariable(&device->waiter_cv);
            }
        }
    }

    if (pending_f != local_f)
        HeapFree(GetProcessHeap(), 0, pending_f);
    if (pending_v != local_v)
        HeapFree(GetProcessHeap(), 0, pending_v);
    return hr;
}

/* ------------------------------------------------------------------ queues */

static D12Queue *queue_impl(ID3D12CommandQueue *iface) { return CONTAINING_RECORD(iface, D12Queue, iface); }

D12Queue *D12QueueFrom(ID3D12CommandQueue *iface) { return iface ? queue_impl(iface) : nullptr; }

/*
 * submits the device's own commands, if any, in a batch of their own, so they wait for none of the program's fences:
 * every queue's next submission waits for them. then the buffers with the given waits and signals, and the queue's
 * timeline. returns the timeline serial the submission signals.
 */
static UINT64 submit(
  D12Queue *queue,
  const VkCommandBuffer *buffers,
  UINT count,
  const VkSemaphoreSubmitInfo *waits,
  UINT wait_count,
  const VkSemaphoreSubmitInfo *signals,
  UINT signal_count,
  BOOL need_serial
)
{
  D12Device *device = queue->child.device;
  UINT64 init_serial;
  VkCommandBuffer init = D12TakeInitCommands(device, &init_serial);
  VkCommandBufferSubmitInfo cmds[65];
  VkCommandBufferSubmitInfo init_cmd = {
    VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
    nullptr,
    init
  };
  VkSemaphoreSubmitInfo wait_infos[16], signal_infos[16];
  VkSemaphoreSubmitInfo init_wait = {
    VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
    nullptr,
    device->init_timeline,
    init_serial > 1 ? init_serial - 1 : 0,
    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT
  };
  VkSemaphoreSubmitInfo init_signal = {
    VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
    nullptr,
    device->init_timeline,
    init_serial,
    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
  };
  BOOL same_queue_init = init && device->init_queue == queue->queue;

  if (init && !same_queue_init) {
    VkSubmitInfo2 init_batch = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    if (init_serial > 1) {
      init_batch.waitSemaphoreInfoCount = 1;
      init_batch.pWaitSemaphoreInfos = &init_wait;
    }
    init_batch.commandBufferInfoCount = 1;
    init_batch.pCommandBufferInfos = &init_cmd;
    init_batch.signalSemaphoreInfoCount = 1;
    init_batch.pSignalSemaphoreInfos = &init_signal;

    AcquireSRWLockExclusive(device->init_queue_lock);
    VkResult ir = device->vk.vkQueueSubmit2(
      device->init_queue, 1, &init_batch, VK_NULL_HANDLE
    );
    ReleaseSRWLockExclusive(device->init_queue_lock);

    if (ir != VK_SUCCESS) {
      D12Log("d3d12: init vkQueueSubmit2 failed: %d", ir);
      D12DeviceLost(device, ir);
    }
  }

  UINT n = 0, w = 0, s = 0;
  AcquireSRWLockExclusive(queue->queue_lock);

  /* The submit and queue locks hold next_serial until taken below. */
  VkCommandBuffer upload = count
    ? D12DescriptorsUpload(queue, queue->next_serial)
    : VK_NULL_HANDLE;
  if (upload) {
    cmds[n++] = (VkCommandBufferSubmitInfo){
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      nullptr,
      upload
    };
    need_serial = TRUE;
  }

  for (UINT i = 0; i < count && n < RTL_NUMBER_OF(cmds); i++) {
    cmds[n++] = (VkCommandBufferSubmitInfo){
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      nullptr,
      buffers[i]
    };
  }

  if (init_serial > queue->seen_init_serial) {
    wait_infos[w] = (VkSemaphoreSubmitInfo){
      VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO
    };
    wait_infos[w].semaphore = device->init_timeline;
    wait_infos[w].value = init_serial;
    wait_infos[w++].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    queue->seen_init_serial = init_serial;
  }

  for (UINT i = 0; i < wait_count && w < RTL_NUMBER_OF(wait_infos) - 1; i++)
    wait_infos[w++] = waits[i];
  for (UINT i = 0; i < signal_count && s < RTL_NUMBER_OF(signal_infos) - 1; i++)
    signal_infos[s++] = signals[i];

  if (queue->bind_serial && w < RTL_NUMBER_OF(wait_infos)) {
    wait_infos[w] = (VkSemaphoreSubmitInfo){
      VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO
    };
    wait_infos[w].semaphore = queue->timeline;
    wait_infos[w].value = queue->bind_serial;
    wait_infos[w++].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    queue->bind_serial = 0;
  }

  UINT64 serial = 0;
  if (need_serial) {
    serial = queue->next_serial++;
    signal_infos[s] = (VkSemaphoreSubmitInfo){
      VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO
    };
    signal_infos[s].semaphore = queue->timeline;
    signal_infos[s].value = serial;
    signal_infos[s++].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    queue->unsignaled_work = FALSE;
  }
  else if (n) {
    queue->unsignaled_work = TRUE;
  }

  VkSubmitInfo2 batches[2] = {
    {VK_STRUCTURE_TYPE_SUBMIT_INFO_2},
    {VK_STRUCTURE_TYPE_SUBMIT_INFO_2}
  };
  UINT b = 0;
  if (same_queue_init) {
    if (init_serial > 1) {
      batches[b].waitSemaphoreInfoCount = 1;
      batches[b].pWaitSemaphoreInfos = &init_wait;
    }
    batches[b].commandBufferInfoCount = 1;
    batches[b].pCommandBufferInfos = &init_cmd;
    batches[b].signalSemaphoreInfoCount = 1;
    batches[b++].pSignalSemaphoreInfos = &init_signal;
  }

  batches[b].waitSemaphoreInfoCount = w;
  batches[b].pWaitSemaphoreInfos = wait_infos;
  batches[b].commandBufferInfoCount = n;
  batches[b].pCommandBufferInfos = cmds;
  batches[b].signalSemaphoreInfoCount = s;
  batches[b++].pSignalSemaphoreInfos = signal_infos;

  VkResult sr = device->vk.vkQueueSubmit2(
    queue->queue, b, batches, VK_NULL_HANDLE
  );
  if (sr != VK_SUCCESS) {
    D12Log("d3d12: vkQueueSubmit2 failed: %d", sr);
    D12DeviceLost(device, sr);
  }

  ReleaseSRWLockExclusive(queue->queue_lock);
  return serial;
}

/* ------------------------------------------------------------------ held back work */

/*
 * Direct3D 12 lets a queue wait for a value nothing signals yet while the other queues run on. a vulkan wait like
 * that holds up what follows it on its vulkan queue, which other queues of the program may share, and the device's
 * own commands when the next submission is that queue's, which every queue then waits for: when the value comes
 * from one of those, nothing moves again. so such a wait and what the queue gets after it are held back here, and
 * go to vulkan in order once a submission or the cpu signals the value. a vulkan wait then only ever waits for work
 * submitted before it, which cannot wait for it in turn.
 */
enum { OP_EXECUTE, OP_SIGNAL, OP_WAIT };

struct D12QueueOp {
    struct D12QueueOp *next;
    UINT kind;
    D12Fence *fence;
    UINT64 value;
    UINT count;
    VkCommandBuffer buffers[];
};

/*
 * a wait for the value ends without more of the program's work: a submission or the cpu signals it already, or the
 * fence is shared and others signal it.
 */
static BOOL reachable(D12Fence *fence, UINT64 value)
{
    return value <= fence->queued || (fence->flags & D3D12_FENCE_FLAG_SHARED);
}

static void flush_pending(D12Queue *queue, const VkSemaphoreSubmitInfo *signals, UINT signal_count)
{
    if (!queue->pending_wait_count && !queue->pending_cmd_count && !signal_count)
        return;
    submit(queue, queue->pending_cmds, queue->pending_cmd_count, queue->pending_waits, queue->pending_wait_count,
           signals, signal_count, FALSE);
    queue->pending_wait_count = 0;
    queue->pending_cmd_count = 0;
}

static void run_execute(D12Queue *queue, const VkCommandBuffer *buffers, UINT count)
{
    UINT at = 0;
    while (at < count) {
        UINT space = (UINT)RTL_NUMBER_OF(queue->pending_cmds) - queue->pending_cmd_count;
        if (!space) {
            flush_pending(queue, nullptr, 0);
            space = (UINT)RTL_NUMBER_OF(queue->pending_cmds);
        }
        UINT take = D12_MIN(count - at, space);
        memcpy(queue->pending_cmds + queue->pending_cmd_count, buffers + at, take * sizeof(*buffers));
        queue->pending_cmd_count += take;
        at += take;
    }
    if (queue->pending_cmd_count >= 16)
        flush_pending(queue, nullptr, 0);
}

/* Vulkan timelines only go up: a value at or below one already signalled is not signalled again. */
static void run_signal(D12Queue *queue, D12Fence *fence, UINT64 value)
{
  if (value <= fence->queued) {
    flush_pending(queue, nullptr, 0);
    return;
  }

  UINT64 prior = fence->gpu_queued;
  UINT64 completed = __atomic_load_n(&fence->completed, __ATOMIC_ACQUIRE);
  BOOL cross_queue = fence->last_signal_queue &&
                     fence->last_signal_queue != queue->queue &&
                     prior > completed;
  fence_record_gpu_signal(fence, value);

  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  UINT64 previous = fence->last_signal_qpc;
  fence->last_signal_qpc = now.QuadPart;
  UINT64 window = USER_SHARED_DATA->QpcFrequency * FENCE_STREAM_US / 1000000;
  BOOL streaming = previous && fence->last_signal_qpc - previous < window;
  UINT queries = prior <= completed ? FENCE_POLL_LIMIT : 0;
  __atomic_store_n(&fence->streaming, streaming, __ATOMIC_RELAXED);
  __atomic_store_n(&fence->remaining_queries, queries, __ATOMIC_RELAXED);
  __atomic_store_n(&fence->queued, value, __ATOMIC_RELEASE);
  fence->gpu_queued = value;
  fence->last_signal_queue = queue->queue;

  VkSemaphoreSubmitInfo signal = {
    VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
    nullptr,
    fence->semaphore,
    value,
    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
  };

  if (cross_queue) {
    BOOL already_waited = FALSE;
    for (UINT i = 0; i < queue->pending_wait_count; i++) {
      if (
        queue->pending_waits[i].semaphore == fence->semaphore &&
        queue->pending_waits[i].value >= prior
      ) {
        already_waited = TRUE;
        break;
      }
    }

    if (!already_waited) {
      VkSemaphoreSubmitInfo waits[RTL_NUMBER_OF(queue->pending_waits) + 1];
      UINT w = queue->pending_wait_count;
      if (w)
        memcpy(waits, queue->pending_waits, w * sizeof(*waits));
      waits[w++] = (VkSemaphoreSubmitInfo){
        VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        nullptr,
        fence->semaphore,
        prior,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
      };
      submit(
        queue,
        queue->pending_cmds,
        queue->pending_cmd_count,
        waits,
        w,
        &signal,
        1,
        FALSE
      );
      queue->pending_wait_count = 0;
      queue->pending_cmd_count = 0;
      return;
    }
  }

  flush_pending(queue, &signal, 1);
}

static void run_op(D12Queue *queue, UINT kind, D12Fence *fence, UINT64 value, const VkCommandBuffer *buffers,
                   UINT count)
{
    if (kind == OP_EXECUTE) {
        run_execute(queue, buffers, count);
    } else if (kind == OP_SIGNAL) {
        run_signal(queue, fence, value);
    } else {
        if (queue->pending_cmd_count || queue->pending_wait_count >= RTL_NUMBER_OF(queue->pending_waits))
            flush_pending(queue, nullptr, 0);
        queue->pending_waits[queue->pending_wait_count++] = (VkSemaphoreSubmitInfo){
            VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, fence->semaphore, value,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    }
}

/* runs the queue's first held back operation and puts it on the list of those to free outside the lock. */
static D12QueueOp *run_first(D12Queue *queue, D12QueueOp *done)
{
    D12QueueOp *op = queue->held;
    if (!(queue->held = op->next))
        queue->held_tail = &queue->held;
    run_op(queue, op->kind, op->fence, op->value, op->buffers, op->count);
    op->next = done;
    return op;
}

/* runs what the queues held back that no wait holds up any more, until nothing more is let go. */
static D12QueueOp *release_held(D12Device *device, D12QueueOp *done)
{
    BOOL any = FALSE;
    for (BOOL progress = TRUE; progress;) {
        progress = FALSE;
        for (D12Queue *queue = device->queue_list; queue; queue = queue->next) {
            D12QueueOp *op;
            while ((op = queue->held) && (op->kind != OP_WAIT || reachable(op->fence, op->value))) {
                done = run_first(queue, done);
                progress = any = TRUE;
            }
        }
    }
    if (any)
        WakeAllConditionVariable(&device->released);
    return done;
}

/* runs all the queue holds back, waits for values nothing signals yet included. */
static D12QueueOp *run_held(D12Queue *queue, D12QueueOp *done)
{
    while (queue->held)
        done = run_first(queue, done);
    return release_held(queue->child.device, done);
}

static void free_ops(D12QueueOp *op)
{
    while (op) {
        D12QueueOp *next = op->next;
        if (op->fence)
            op->fence->iface.lpVtbl->Release(&op->fence->iface);
        HeapFree(GetProcessHeap(), 0, op);
        op = next;
    }
}

/* runs an operation of the program's, unless work before it is held back or it waits for what nothing signals yet. */
static void queue_op(D12Queue *queue, UINT kind, D12Fence *fence, UINT64 value, const VkCommandBuffer *buffers,
                     UINT count)
{
    D12Device *device = queue->child.device;
    D12QueueOp *done = nullptr;
    AcquireSRWLockExclusive(&device->submit_lock);
    if (queue->held || (kind == OP_WAIT && !reachable(fence, value))) {
        D12QueueOp *op = HeapAlloc(GetProcessHeap(), 0, sizeof(*op) + count * sizeof(*buffers));
        if (op) {
            *op = (D12QueueOp){nullptr, kind, fence, value, count};
            if (count)
                memcpy(op->buffers, buffers, count * sizeof(*buffers));
            if (fence)
                fence->iface.lpVtbl->AddRef(&fence->iface);
            *queue->held_tail = op;
            queue->held_tail = &op->next;
            ReleaseSRWLockExclusive(&device->submit_lock);
            return;
        }
        /* with no memory to hold it, the order of the queue matters more than the wait. */
        done = run_held(queue, done);
    }
    run_op(queue, kind, fence, value, buffers, count);
    if (kind == OP_SIGNAL)
        done = release_held(device, done);
    ReleaseSRWLockExclusive(&device->submit_lock);
    free_ops(done);
}

/*
 * presents, tile mappings and idle waits go to vulkan at once, so what the queue holds back must go first: they wait
 * a while for another thread to signal what it waits for, then run it as it is.
 */
static D12QueueOp *wait_for_held(D12Queue *queue)
{
    D12Device *device = queue->child.device;
    ULONGLONG start = GetTickCount64();
    while (queue->held) {
        ULONGLONG waited = GetTickCount64() - start;
        if (waited >= 1000 ||
            !SleepConditionVariableSRW(&device->released, &device->submit_lock, (DWORD)(1000 - waited), 0))
            break;
    }
    return queue->held ? run_held(queue, nullptr) : nullptr;
}

static void settle(D12Queue *queue)
{
    D12Device *device = queue->child.device;
    AcquireSRWLockExclusive(&device->submit_lock);
    D12QueueOp *done = wait_for_held(queue);
    flush_pending(queue, nullptr, 0);
    ReleaseSRWLockExclusive(&device->submit_lock);
    free_ops(done);
}

void D12QueueSettle(D12Queue *queue) { settle(queue); }

void D12QueueBindSparse(D12Queue *queue, VkBindSparseInfo *bind)
{
    D12Device *device = queue->child.device;
    settle(queue);
    AcquireSRWLockExclusive(&device->submit_lock);
    D12QueueOp *done = queue->held ? run_held(queue, nullptr) : nullptr;
    flush_pending(queue, nullptr, 0);
    UINT64 last = queue->unsignaled_work ? submit(queue, nullptr, 0, nullptr, 0, nullptr, 0, TRUE)
                                         : queue->next_serial - 1;
    AcquireSRWLockExclusive(queue->queue_lock);
    UINT64 serial = queue->next_serial++;
    VkTimelineSemaphoreSubmitInfo values = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.waitSemaphoreValueCount = last ? 1 : 0;
    values.pWaitSemaphoreValues = &last;
    values.signalSemaphoreValueCount = 1;
    values.pSignalSemaphoreValues = &serial;
    bind->pNext = &values;
    bind->waitSemaphoreCount = last ? 1 : 0;
    bind->pWaitSemaphores = &queue->timeline;
    bind->signalSemaphoreCount = 1;
    bind->pSignalSemaphores = &queue->timeline;
    VkResult r = device->vk.vkQueueBindSparse(queue->queue, 1, bind, VK_NULL_HANDLE);
    if (r != VK_SUCCESS) {
        D12Log("d3d12: vkQueueBindSparse failed: %d", r);
        D12DeviceLost(device, r);
    }
    queue->bind_serial = serial;
    ReleaseSRWLockExclusive(queue->queue_lock);
    ReleaseSRWLockExclusive(&device->submit_lock);
    free_ops(done);
}

/* goes out together with the work that waits for a submission. */
UINT64 D12QueueSubmit(D12Queue *queue, VkCommandBuffer cmd)
{
    D12Device *device = queue->child.device;
    AcquireSRWLockExclusive(&device->submit_lock);
    D12QueueOp *done = wait_for_held(queue);
    run_execute(queue, &cmd, 1);
    UINT64 serial = submit(
      queue, queue->pending_cmds, queue->pending_cmd_count,
      queue->pending_waits, queue->pending_wait_count, nullptr, 0, TRUE
    );
    queue->pending_wait_count = 0;
    queue->pending_cmd_count = 0;
    ReleaseSRWLockExclusive(&device->submit_lock);
    free_ops(done);
    return serial;
}

void D12QueueWaitIdle(D12Queue *queue)
{
    D12Device *device = queue->child.device;
    settle(queue);
    AcquireSRWLockExclusive(&device->submit_lock);
    UINT64 serial = queue->unsignaled_work ? submit(queue, nullptr, 0, nullptr, 0, nullptr, 0, TRUE)
                                           : queue->next_serial - 1;
    ReleaseSRWLockExclusive(&device->submit_lock);
    if (!serial)
        return;
    VkSemaphoreWaitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.semaphoreCount = 1;
    wait.pSemaphores = &queue->timeline;
    wait.pValues = &serial;
    VkResult wr = device->vk.vkWaitSemaphores(device->vk.device, &wait, UINT64_MAX);
    D12DeviceLost(device, wr);
}

static HRESULT STDMETHODCALLTYPE queue_query(ID3D12CommandQueue *iface, REFIID riid, void **out)
{
    D12Queue *queue = queue_impl(iface);
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ID3D12Object) ||
        IsEqualGUID(riid, &IID_ID3D12DeviceChild) || IsEqualGUID(riid, &IID_ID3D12Pageable) ||
        IsEqualGUID(riid, &IID_ID3D12CommandQueue)) {
        *out = &queue->iface;
    } else if (IsEqualGUID(riid, &IID_IMimeDXGIPresenter)) {
        *out = &queue->presenter;
    } else {
        *out = nullptr;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&queue->child.refs);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE queue_add_ref(ID3D12CommandQueue *iface)
{
    return InterlockedIncrement(&queue_impl(iface)->child.refs);
}

static ULONG STDMETHODCALLTYPE queue_release(ID3D12CommandQueue *iface)
{
    D12Queue *queue = queue_impl(iface);
    ULONG refs = InterlockedDecrement(&queue->child.refs);
    if (!refs) {
        D12Device *device = queue->child.device;
        D12QueueWaitIdle(queue);
        AcquireSRWLockExclusive(&device->submit_lock);
        for (D12Queue **link = &device->queue_list; *link; link = &(*link)->next)
            if (*link == queue) {
                *link = queue->next;
                break;
            }
        ReleaseSRWLockExclusive(&device->submit_lock);
        D12DescriptorsRemoveQueue(queue);
        device->vk.vkDestroySemaphore(device->vk.device, queue->timeline, nullptr);
        D12ChildRelease(&queue->child);
        HeapFree(GetProcessHeap(), 0, queue);
    }
    return refs;
}

static HRESULT STDMETHODCALLTYPE queue_get_private_data(ID3D12CommandQueue *iface, REFGUID guid, UINT *size,
                                                        void *data)
{
    return MimePrivateGet(&queue_impl(iface)->child.data, guid, size, data);
}

static HRESULT STDMETHODCALLTYPE queue_set_private_data(ID3D12CommandQueue *iface, REFGUID guid, UINT size,
                                                        const void *data)
{
    return MimePrivateSet(&queue_impl(iface)->child.data, guid, size, data);
}

static HRESULT STDMETHODCALLTYPE queue_set_private_data_interface(ID3D12CommandQueue *iface, REFGUID guid,
                                                                  const IUnknown *data)
{
    return MimePrivateSetInterface(&queue_impl(iface)->child.data, guid, data);
}

static HRESULT STDMETHODCALLTYPE queue_set_name(ID3D12CommandQueue *iface, LPCWSTR name) { return S_OK; }

static HRESULT STDMETHODCALLTYPE queue_get_device(ID3D12CommandQueue *iface, REFIID riid, void **device)
{
    return D12ChildGetDevice(&queue_impl(iface)->child, riid, device);
}

/* tiled resources are not supported. */
static void STDMETHODCALLTYPE queue_update_tile_mappings(ID3D12CommandQueue *iface, ID3D12Resource *resource,
                                                         UINT region_count,
                                                         const D3D12_TILED_RESOURCE_COORDINATE *region_starts,
                                                         const D3D12_TILE_REGION_SIZE *region_sizes, ID3D12Heap *heap,
                                                         UINT range_count, const D3D12_TILE_RANGE_FLAGS *range_flags,
                                                         const UINT *heap_starts, const UINT *range_tile_counts,
                                                         D3D12_TILE_MAPPING_FLAGS flags)
{
    D12UpdateTileMappings(queue_impl(iface), D12ResourceFrom(resource), region_count, region_starts, region_sizes,
                          D12HeapFrom(heap), range_count, range_flags, heap_starts, range_tile_counts);
}

static void STDMETHODCALLTYPE queue_copy_tile_mappings(ID3D12CommandQueue *iface, ID3D12Resource *dst,
                                                       const D3D12_TILED_RESOURCE_COORDINATE *dst_start,
                                                       ID3D12Resource *src,
                                                       const D3D12_TILED_RESOURCE_COORDINATE *src_start,
                                                       const D3D12_TILE_REGION_SIZE *size,
                                                       D3D12_TILE_MAPPING_FLAGS flags)
{
    D12CopyTileMappings(queue_impl(iface), D12ResourceFrom(dst), dst_start, D12ResourceFrom(src), src_start, size);
}

VkCommandBuffer D12CommandListBuffer(ID3D12CommandList *list);

static void STDMETHODCALLTYPE queue_execute_command_lists(
  ID3D12CommandQueue *iface, UINT count, ID3D12CommandList *const *lists
)
{
  D12Queue *queue = queue_impl(iface);
  VkCommandBuffer local[64];
  VkCommandBuffer *buffers = count <= RTL_NUMBER_OF(local)
    ? local
    : HeapAlloc(GetProcessHeap(), 0, count * sizeof(*buffers));
  if (!buffers)
    return;

  UINT n = 0;
  for (UINT i = 0; i < count; i++) {
    VkCommandBuffer cmd = lists[i]
      ? D12CommandListBuffer(lists[i]) : VK_NULL_HANDLE;
    if (cmd)
      buffers[n++] = cmd;
  }
  if (n)
    queue_op(queue, OP_EXECUTE, nullptr, 0, buffers, n);
  if (buffers != local)
    HeapFree(GetProcessHeap(), 0, buffers);
}

static void STDMETHODCALLTYPE queue_set_marker(ID3D12CommandQueue *iface, UINT metadata, const void *data, UINT size)
{
}

static void STDMETHODCALLTYPE queue_end_event(ID3D12CommandQueue *iface) {}

static HRESULT STDMETHODCALLTYPE queue_signal(ID3D12CommandQueue *iface, ID3D12Fence *fence_iface, UINT64 value)
{
    D12Queue *queue = queue_impl(iface);
    D12Fence *fence = D12FenceFrom(fence_iface);
    if (!fence)
        return E_INVALIDARG;
    queue_op(queue, OP_SIGNAL, fence, value, nullptr, 0);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE queue_wait(ID3D12CommandQueue *iface, ID3D12Fence *fence_iface, UINT64 value)
{
    D12Queue *queue = queue_impl(iface);
    D12Fence *fence = D12FenceFrom(fence_iface);
    if (!fence)
        return E_INVALIDARG;
    queue_op(queue, OP_WAIT, fence, value, nullptr, 0);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE queue_get_timestamp_frequency(ID3D12CommandQueue *iface, UINT64 *frequency)
{
    if (!frequency)
        return E_INVALIDARG;
    FLOAT period = queue_impl(iface)->child.device->properties.limits.timestampPeriod;
    *frequency = (UINT64)(1e9 / (period > 0 ? period : 1.0f));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE queue_get_clock_calibration(ID3D12CommandQueue *iface, UINT64 *gpu, UINT64 *cpu)
{
    if (!gpu || !cpu)
        return E_INVALIDARG;
    D12Device *device = queue_impl(iface)->child.device;
    if (device->vk.vkMxDeviceTimestamp) {
        LARGE_INTEGER t0, t1;
        uint64_t ticks = 0;
        QueryPerformanceCounter(&t0);
        if (device->vk.vkMxDeviceTimestamp(device->vk.device, &ticks) == VK_SUCCESS) {
            QueryPerformanceCounter(&t1);
            *cpu = (UINT64)(t0.QuadPart + ((t1.QuadPart - t0.QuadPart) / 2));
            *gpu = ticks;
            return S_OK;
        }
    }
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    UINT64 gpu_frequency;
    queue_get_timestamp_frequency(iface, &gpu_frequency);
    *cpu = counter.QuadPart;
    *gpu = (UINT64)((double)counter.QuadPart * gpu_frequency / frequency.QuadPart);
    return S_OK;
}

static D3D12_COMMAND_QUEUE_DESC *STDMETHODCALLTYPE queue_get_desc(ID3D12CommandQueue *iface,
                                                                  D3D12_COMMAND_QUEUE_DESC *ret)
{
    *ret = queue_impl(iface)->desc;
    return ret;
}

static const struct ID3D12CommandQueueVtbl g_queue_vtbl = {
    queue_query,
    queue_add_ref,
    queue_release,
    queue_get_private_data,
    queue_set_private_data,
    queue_set_private_data_interface,
    queue_set_name,
    queue_get_device,
    queue_update_tile_mappings,
    queue_copy_tile_mappings,
    queue_execute_command_lists,
    queue_set_marker,
    queue_set_marker,
    queue_end_event,
    queue_signal,
    queue_wait,
    queue_get_timestamp_frequency,
    queue_get_clock_calibration,
    queue_get_desc,
};

/* ------------------------------------------------------------------ IMimeDXGIPresenter */

static D12Queue *presenter_impl(IMimeDXGIPresenter *iface) { return CONTAINING_RECORD(iface, D12Queue, presenter); }

static HRESULT STDMETHODCALLTYPE presenter_query(IMimeDXGIPresenter *iface, REFIID riid, void **out)
{
    return queue_query(&presenter_impl(iface)->iface, riid, out);
}

static ULONG STDMETHODCALLTYPE presenter_add_ref(IMimeDXGIPresenter *iface)
{
    return queue_add_ref(&presenter_impl(iface)->iface);
}

static ULONG STDMETHODCALLTYPE presenter_release(IMimeDXGIPresenter *iface)
{
    return queue_release(&presenter_impl(iface)->iface);
}

static HRESULT STDMETHODCALLTYPE presenter_create_swap_chain(IMimeDXGIPresenter *iface, IDXGIFactory *factory,
                                                             HWND window, const DXGI_SWAP_CHAIN_DESC1 *desc,
                                                             const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,
                                                             IDXGIOutput *restrict_to, IDXGISwapChain1 **swapchain)
{
    D12Queue *queue = presenter_impl(iface);
    if (queue->desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
        return DXGI_ERROR_INVALID_CALL;
    return D12CreateSwapChain(queue, factory, window, desc, fullscreen, swapchain);
}

/* Direct3D 12 swap chains present to windows only. */
static HRESULT STDMETHODCALLTYPE presenter_create_composition_swap_chain(IMimeDXGIPresenter *iface,
                                                                         IDXGIFactory *factory, HANDLE surface,
                                                                         const DXGI_SWAP_CHAIN_DESC1 *desc,
                                                                         IDXGIOutput *restrict_to,
                                                                         IDXGISwapChain1 **swapchain)
{
    return DXGI_ERROR_UNSUPPORTED;
}

static const struct IMimeDXGIPresenterVtbl g_presenter_vtbl = {
    presenter_query,
    presenter_add_ref,
    presenter_release,
    presenter_create_swap_chain,
    presenter_create_composition_swap_chain,
};

HRESULT D12CreateQueue(D12Device *device, const D3D12_COMMAND_QUEUE_DESC *desc, D12Queue **out)
{
    if (desc->Type != D3D12_COMMAND_LIST_TYPE_DIRECT && desc->Type != D3D12_COMMAND_LIST_TYPE_COMPUTE &&
        desc->Type != D3D12_COMMAND_LIST_TYPE_COPY)
        return E_INVALIDARG;
    D12Queue *queue = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*queue));
    if (!queue)
        return E_OUTOFMEMORY;
    queue->iface.lpVtbl = &g_queue_vtbl;
    queue->presenter.lpVtbl = &g_presenter_vtbl;
    queue->desc = *desc;
    if (!queue->desc.NodeMask)
        queue->desc.NodeMask = 1;
    /* Keep queues[0] for D3D11/WSI and queues[1] for init_queue when > 2 queues exist. */
    UINT base = device->queue_count > 2 ? 2 : (device->queue_count > 1 ? 1 : 0);
    UINT spare = device->queue_count > base ? device->queue_count - base : 1;
    UINT index = base + (UINT)InterlockedIncrement(&device->next_queue) % spare;
    queue->queue = device->queues[index];
    queue->queue_lock = &device->shared.vk->QueueLocks[index];
    queue->family = device->family;
    queue->next_serial = 1;
    VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    if (device->vk.vkCreateSemaphore(device->vk.device, &info, nullptr, &queue->timeline) != VK_SUCCESS) {
        HeapFree(GetProcessHeap(), 0, queue);
        return E_OUTOFMEMORY;
    }
    queue->child.refs = 1;
    D12ChildInit(&queue->child, device);
    queue->held_tail = &queue->held;
    D12DescriptorsAddQueue(queue);
    AcquireSRWLockExclusive(&device->submit_lock);
    queue->next = device->queue_list;
    device->queue_list = queue;
    ReleaseSRWLockExclusive(&device->submit_lock);
    *out = queue;
    return S_OK;
}

/* ------------------------------------------------------------------ shared fences */

/*
 * the first handle makes the kernel object and keeps the semaphore payload for other devices. the fence's
 * description is its flags and the adapter.
 */
HRESULT D12FenceShare(D12Fence *fence, const SECURITY_ATTRIBUTES *attributes, LPCWSTR name, HANDLE *out)
{
    D12Device *device = fence->child.device;
    HRESULT hr = S_OK;
    AcquireSRWLockExclusive(&fence->lock);
    if (!fence->share.handle) {
        MimeShareBlob blob = {};
        blob.magic = MIME_SHARE_MAGIC;
        blob.kind = MIME_SHARE_FENCE;
        blob.fence_flags = fence->flags;
        blob.adapter = device->adapter_luid;
        hr = MimeShareCreate(&fence->share, MIME_GFXSHARE_SYNC, &blob, sizeof(blob), 0, name, attributes);
        if (SUCCEEDED(hr) &&
            device->vk.vkMxShareExportSemaphore(device->vk.device, fence->semaphore, fence->share.id) != VK_SUCCESS) {
            MimeShareClose(&fence->share);
            hr = E_FAIL;
        } else if (SUCCEEDED(hr)) {
            /* other devices of this process open the fence without importing it. */
            device->shared.adapter->lpVtbl->PublishSemaphore(device->shared.adapter, device->shared.vk, fence->share.id,
                                                             (void *)fence->semaphore, &fence->entry);
        }
    } else if (name) {
        /* a second name does not make another object. */
        hr = DXGI_ERROR_NAME_ALREADY_EXISTS;
    }
    ReleaseSRWLockExclusive(&fence->lock);
    if (SUCCEEDED(hr))
        hr = MimeShareHandle(&fence->share, 0, attributes, out);
    return hr;
}

HRESULT D12FenceOpen(D12Device *device, HANDLE handle, D12Fence **out)
{
    MimeShareBlob blob = {};
    MimeShare own;
    UINT size = 0;
    HRESULT hr = MimeShareOpen(handle, MIME_GFXSHARE_SYNC, &own, &blob, sizeof(blob), &size);
    if (FAILED(hr))
        return hr;
    if (size != sizeof(blob) || blob.magic != MIME_SHARE_MAGIC || blob.kind != MIME_SHARE_FENCE) {
        MimeShareClose(&own);
        return E_INVALIDARG;
    }
    D12Fence *fence = alloc_fence(device, 0, (D3D12_FENCE_FLAGS)(blob.fence_flags | D3D12_FENCE_FLAG_SHARED));
    if (!fence) {
        MimeShareClose(&own);
        return E_OUTOFMEMORY;
    }
    void *semaphore = nullptr;
    if (device->shared.adapter->lpVtbl->OpenSemaphore(device->shared.adapter, device->shared.vk, own.id, &semaphore,
                                                      &fence->entry) == S_OK) {
        /* made by a fence of this process: the devices share its semaphore. */
        fence->semaphore = (VkSemaphore)semaphore;
    } else {
        /* another process's fence: a local semaphore imports the payload, which never needs exporting again. */
        VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
        if (device->vk.vkCreateSemaphore(device->vk.device, &info, nullptr, &fence->semaphore) != VK_SUCCESS ||
            device->vk.vkMxShareImportSemaphore(device->vk.device, fence->semaphore, own.id) != VK_SUCCESS) {
            if (fence->semaphore)
                device->vk.vkDestroySemaphore(device->vk.device, fence->semaphore, nullptr);
            fence->semaphore = VK_NULL_HANDLE;
            MimeShareClose(&own);
            D12ChildRelease(&fence->child);
            HeapFree(GetProcessHeap(), 0, fence);
            return E_FAIL;
        }
    }
    fence->share = own;
    /* the payload already has a value, which the fence reports and its waits start from. */
    UINT64 value = 0;
    device->vk.vkGetSemaphoreCounterValue(device->vk.device, fence->semaphore, &value);
    fence->completed = fence->queued = value;
    *out = fence;
    return S_OK;
}
