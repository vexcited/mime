#include "d3d11_private.h"

/* ------------------------------------------------------------------ references */

void D3dChildInit(D3dChild *child, D3dDevice *device)
{
  child->refs = child->lives = 1;
  child->device = device;
  device->iface.lpVtbl->AddRef(&device->iface);
}

void D3dChildEnd(D3dChild *child)
{
  MimePrivateClear(&child->data);
  child->device->iface.lpVtbl->Release(&child->device->iface);
}

/* what a context still binds may come back to a program that let go of it. */
ULONG D3dChildAddRef(D3dChild *child)
{
  ULONG refs = InterlockedIncrement(&child->refs);

  if (refs == 1) {
    D3dChildHold(child);
    child->device->iface.lpVtbl->AddRef(&child->device->iface);
  }
  return refs;
}

ULONG D3dChildRelease(D3dChild *child)
{
  D3dDevice *device = child->device;
  ULONG refs = InterlockedDecrement(&child->refs);

  if (!refs) {
    D3dChildLetGo(child);
    device->iface.lpVtbl->Release(&device->iface);
  }
  return refs;
}

/* ------------------------------------------------------------------ lives */

void D3dChildHold(D3dChild *child) { InterlockedIncrement(&child->lives); }

static void bury(D3dChild *child)
{
  MimePrivateClear(&child->data);
  child->destroy(child);
}

void D3dChildLetGo(D3dChild *child)
{
  D3dDevice *device = child->device;

  for (LONG lives = child->lives; lives > 1;) {
    LONG was = InterlockedCompareExchange(&child->lives, lives - 1, lives);
    if (was == lives)
      return;
    lives = was;
  }

  if (!child->bound) {
    if (!InterlockedDecrement(&child->lives))
      bury(child);
    return;
  }

  EnterCriticalSection(&device->state_lock);
  if (!InterlockedDecrement(&child->lives) && !child->orphan) {
    child->orphan = TRUE;
    child->next_orphan = device->orphans;
    device->orphans = child;
  }
  LeaveCriticalSection(&device->state_lock);
}

static void forget(D3dChild *child)
{
  D3dChild **link = child->cache;

  while (link && *link != child)
    link = &(*link)->next_cached;
  if (link)
    *link = child->next_cached;
}

void D3dChildrenBury(D3dDevice *device, UINT look)
{
  D3dChild *dead = nullptr, *child;

  EnterCriticalSection(&device->state_lock);
  for (D3dChild **link = &device->orphans; (child = *link);) {
    if (!child->lives && child->seen == look) {
      link = &child->next_orphan;
      continue;
    }
    *link = child->next_orphan;
    child->orphan = FALSE;
    if (!child->lives) {
      forget(child);
      child->next_orphan = dead;
      dead = child;
    }
  }
  LeaveCriticalSection(&device->state_lock);

  while ((child = dead)) {
    dead = child->next_orphan;
    bury(child);
  }
}
