#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define PDC_MAX_CLIENTS 64u
#define PDC_MAX_ACTIVATIONS 64u
#define PDC_CLIENT_TAG 0x50430000u
#define PDC_ACT_TAG 0x50410000u

typedef struct PDC_CLIENT_SLOT {
  BOOL InUse;
  DWORD ClientId;
  DWORD Version;
  PVOID Callback;
  PVOID CallbackContext;
  DWORD Generation;
} PDC_CLIENT_SLOT;

typedef struct PDC_ACTIVATION_SLOT {
  BOOL InUse;
  DWORD ClientIndex;
  DWORD TimeoutSec;
  DWORD Flags;
  DWORD Generation;
} PDC_ACTIVATION_SLOT;

static SRWLOCK g_pdc_lock = SRWLOCK_INIT;
static PDC_CLIENT_SLOT g_clients[PDC_MAX_CLIENTS];
static PDC_ACTIVATION_SLOT g_activations[PDC_MAX_ACTIVATIONS];

static HANDLE pdc_make_handle(DWORD tag, DWORD idx, DWORD gen) {
  return (HANDLE)(ULONG_PTR)(tag | ((gen & 0xFFu) << 8) | (idx & 0xFFu));
}

static BOOL pdc_decode_client(HANDLE h, DWORD *out_idx) {
  ULONG_PTR v = (ULONG_PTR)h;
  if ((v & 0xFFFF0000u) != PDC_CLIENT_TAG) {
    return FALSE;
  }
  DWORD idx = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  if (idx >= PDC_MAX_CLIENTS || !g_clients[idx].InUse ||
      (g_clients[idx].Generation & 0xFFu) != gen) {
    return FALSE;
  }
  *out_idx = idx;
  return TRUE;
}

static BOOL pdc_decode_act(HANDLE h, DWORD *out_idx) {
  ULONG_PTR v = (ULONG_PTR)h;
  if ((v & 0xFFFF0000u) != PDC_ACT_TAG) {
    return FALSE;
  }
  DWORD idx = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  if (idx >= PDC_MAX_ACTIVATIONS || !g_activations[idx].InUse ||
      (g_activations[idx].Generation & 0xFFu) != gen) {
    return FALSE;
  }
  *out_idx = idx;
  return TRUE;
}

__declspec(dllexport) NTSTATUS WINAPI Pdcv2ActivationClientRegister(
    DWORD client_id, PVOID callback_info, PHANDLE client_handle) {
  if (!client_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  *client_handle = NULL;

  if (client_id == 0) {
    return (NTSTATUS)0xC00000EFu;
  }
  if (!callback_info) {
    return (NTSTATUS)0xC00000F0u;
  }

  DWORD version = *(const DWORD *)callback_info;
  if (version != 1u) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_pdc_lock);
  DWORD slot = PDC_MAX_CLIENTS;
  for (DWORD i = 0; i < PDC_MAX_CLIENTS; i++) {
    if (!g_clients[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == PDC_MAX_CLIENTS) {
    ReleaseSRWLockExclusive(&g_pdc_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  g_clients[slot].InUse = TRUE;
  g_clients[slot].ClientId = client_id;
  g_clients[slot].Version = version;
  g_clients[slot].Generation++;
  HANDLE h = pdc_make_handle(PDC_CLIENT_TAG, slot, g_clients[slot].Generation);
  ReleaseSRWLockExclusive(&g_pdc_lock);

  *client_handle = h;
  return STATUS_SUCCESS;
}

__declspec(dllexport) NTSTATUS WINAPI Pdcv2ActivationClientActivate(
    HANDLE client_handle, PVOID params, PVOID target, DWORD flags,
    PVOID reserved1, DWORD reserved2, PHANDLE act_handle, PVOID out_status) {
  (void)target;
  (void)reserved1;
  (void)reserved2;

  if (!client_handle || !params) {
    return STATUS_INVALID_PARAMETER;
  }

  DWORD timeout_sec = 0;
  if (params) {
    timeout_sec = ((const DWORD *)params)[1];
  }

  AcquireSRWLockExclusive(&g_pdc_lock);
  DWORD cidx = 0;
  if (!pdc_decode_client(client_handle, &cidx)) {
    ReleaseSRWLockExclusive(&g_pdc_lock);
    return STATUS_INVALID_HANDLE;
  }

  DWORD slot = PDC_MAX_ACTIVATIONS;
  for (DWORD i = 0; i < PDC_MAX_ACTIVATIONS; i++) {
    if (!g_activations[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == PDC_MAX_ACTIVATIONS) {
    ReleaseSRWLockExclusive(&g_pdc_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  g_activations[slot].InUse = TRUE;
  g_activations[slot].ClientIndex = cidx;
  g_activations[slot].TimeoutSec = timeout_sec;
  g_activations[slot].Flags = flags;
  g_activations[slot].Generation++;
  HANDLE ah = pdc_make_handle(
      PDC_ACT_TAG, slot, g_activations[slot].Generation);
  ReleaseSRWLockExclusive(&g_pdc_lock);

  if (act_handle) {
    *act_handle = ah;
  }
  if (out_status) {
    *(DWORD *)out_status = 0;
  }
  return STATUS_SUCCESS;
}

__declspec(dllexport) NTSTATUS WINAPI Pdcv2ActivationClientRenewActivation(
    HANDLE act_handle, PVOID params, PVOID out_status) {
  if (!act_handle || !params) {
    return STATUS_INVALID_PARAMETER;
  }

  DWORD timeout_sec = ((const DWORD *)params)[1];

  AcquireSRWLockExclusive(&g_pdc_lock);
  DWORD aidx = 0;
  if (!pdc_decode_act(act_handle, &aidx)) {
    ReleaseSRWLockExclusive(&g_pdc_lock);
    return STATUS_INVALID_HANDLE;
  }
  g_activations[aidx].TimeoutSec = timeout_sec;
  ReleaseSRWLockExclusive(&g_pdc_lock);

  if (out_status) {
    *(DWORD *)out_status = 0;
  }
  return STATUS_SUCCESS;
}

__declspec(dllexport) NTSTATUS WINAPI Pdcv2ActivationClientDeactivate(
    HANDLE act_handle) {
  if (!act_handle) {
    return STATUS_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_pdc_lock);
  DWORD aidx = 0;
  if (!pdc_decode_act(act_handle, &aidx)) {
    ReleaseSRWLockExclusive(&g_pdc_lock);
    return STATUS_INVALID_HANDLE;
  }
  g_activations[aidx].InUse = FALSE;
  ReleaseSRWLockExclusive(&g_pdc_lock);
  return STATUS_SUCCESS;
}

__declspec(dllexport) NTSTATUS WINAPI Pdcv2ActivationClientUnregister(
    HANDLE client_handle) {
  if (!client_handle) {
    return STATUS_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_pdc_lock);
  DWORD cidx = 0;
  if (!pdc_decode_client(client_handle, &cidx)) {
    ReleaseSRWLockExclusive(&g_pdc_lock);
    return STATUS_INVALID_HANDLE;
  }
  for (DWORD i = 0; i < PDC_MAX_ACTIVATIONS; i++) {
    if (g_activations[i].InUse && g_activations[i].ClientIndex == cidx) {
      g_activations[i].InUse = FALSE;
    }
  }
  g_clients[cidx].InUse = FALSE;
  ReleaseSRWLockExclusive(&g_pdc_lock);
  return STATUS_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
