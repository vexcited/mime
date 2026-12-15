#include <mime/ddk.h>
#include "mime_svc_win32k.h"

extern void *W32Alloc(SIZE_T size);
NTKERNELAPI ULONG NTAPI PsGetProcessSessionIdEx(PEPROCESS process);

#ifdef __x86_64__

#define W32_MAX_SESSIONS 64u
#define W32_DISPATCH_ROOT_OFFSET 0x88u
#define W32_DISPATCH_ROOT_SIZE 0x2C0u
#define W32_PRIVATE_BASE \
  (MIME_SVC_NtUserCallNoParam - MIME_WIN32K_SERVICES_BASE)
#define W32_PRIVATE_COUNT (MIME_WIN32K_SERVICES_COUNT - W32_PRIVATE_BASE)

// The offsets the W32Get routines of Windows read.
typedef struct W32_SESSION_STATE_ {
  PVOID User;
  PVOID UserGdi;
  PVOID UserInputMgr;
  PVOID Win32kSys;
  PVOID UserCoreMessaging;
  PVOID InputMonitor;
  PVOID DComp;
  PVOID Heap;
  PVOID Silo;
  UCHAR Reserved[0x40];
  PUCHAR DispatchRoot;
  PVOID FullApiSetTable;
  PVOID BaseApiSetTable;
  UCHAR Tail[0x60];
} W32_SESSION_STATE_;
MIME_STATIC_ASSERT(offsetof(W32_SESSION_STATE_, Silo) == 0x40,
                   "W32_SESSION_STATE_ Silo");
MIME_STATIC_ASSERT(offsetof(W32_SESSION_STATE_, DispatchRoot) ==
                       W32_DISPATCH_ROOT_OFFSET,
                   "W32_SESSION_STATE_ DispatchRoot");
MIME_STATIC_ASSERT(offsetof(W32_SESSION_STATE_, BaseApiSetTable) == 0x98,
                   "W32_SESSION_STATE_ BaseApiSetTable");
MIME_STATIC_ASSERT(sizeof(W32_SESSION_STATE_) == 0x100,
                   "W32_SESSION_STATE_ size");

typedef struct W32_GROUP_DESC {
  ULONG Offset;
  ULONG Count;
} W32_GROUP_DESC;

typedef struct W32_PRIVATE_INIT {
  ULONG Offset;
  UCHAR StackArgs;
  PVOID Routine;
} W32_PRIVATE_INIT;

#define W32_DIRECT_MAP_SLOTS 1024u

typedef struct W32_DIRECT_ENTRY {
  PVOID Genuine;
  PVOID Backing;
} W32_DIRECT_ENTRY;

MIME_STATIC_ASSERT(sizeof(W32_DIRECT_ENTRY) == 16, "W32_DIRECT_ENTRY size");

#include "x64/win32k_dispatch_slots.inc"

W32_DIRECT_ENTRY g_w32_direct_map[W32_DIRECT_MAP_SLOTS];
static PVOID g_expected_async_key_state;
static PVOID g_expected_key_state;

extern LONG W32pServiceTable[];
extern UCHAR W32pArgumentTable[];
extern ULONG W32pServiceLimit;
extern LONG W32pServiceTableFilter[];
extern UCHAR W32pArgumentTableFilter[];
extern ULONG W32pServiceLimitFilter;

static PVOID gLowSessionGlobalSlots[1];
static PVOID *gSessionGlobalSlots;

static KSERVICE_DESCRIPTOR g_private_services[W32_PRIVATE_COUNT];

// What the kernel hands to Win32kKernelExportsSet. The Kf routines of the
// generated dispatcher call through it.
PVOID KernelExports[8];

static NTSTATUS NTAPI w32_dxgk_not_implemented(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

static ULONG_PTR NTAPI w32_ext_zero(void)
{
  return 0;
}

static W32_SESSION_STATE_ *alloc_session_state(void)
{
  W32_SESSION_STATE_ *state = W32Alloc(sizeof(*state));
  if (!state)
    return nullptr;
  PUCHAR root = W32Alloc(W32_DISPATCH_ROOT_SIZE);
  if (!root)
    return nullptr;
  state->DispatchRoot = root;

  for (ULONG i = 0; i < RTL_NUMBER_OF(g_w32_groups); i++) {
    PVOID *tbl = W32Alloc(g_w32_groups[i].Count * sizeof(PVOID));
    if (!tbl)
      return nullptr;
    *(PVOID **)(root + g_w32_groups[i].Offset) = tbl;
  }

  for (ULONG i = 0; i < RTL_NUMBER_OF(g_w32_slot_inits); i++) {
    PVOID *tbl = *(PVOID **)(root + g_w32_slot_inits[i].Group);
    tbl[g_w32_slot_inits[i].Slot / sizeof(PVOID)] = g_w32_slot_inits[i].Routine;
  }
  return state;
}

__attribute__((noinline)) ULONG NTAPI GetCurrentProcessSessionId(void)
{
  ULONG session = PsGetProcessSessionIdEx(PsGetCurrentProcess());
  if (session == (ULONG)-1) {
    KeBugCheckEx(0x164, 0x30, (ULONG_PTR)-1, (ULONG_PTR)PsGetCurrentProcess(),
                 0);
  }
  return session;
}

__attribute__((noinline)) PVOID NTAPI
W32GetSessionStateForSession(ULONG session)
{
  if (session < 1)
    return gLowSessionGlobalSlots[session];
  return gSessionGlobalSlots[session - 1];
}

__attribute__((noinline)) PVOID NTAPI W32GetSessionState(void)
{
  return W32GetSessionStateForSession(GetCurrentProcessSessionId());
}

PVOID NTAPI W32GetUserSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->User;
}

PVOID NTAPI W32GetUserGdiSessionState(void)
{
  W32_SESSION_STATE_ *state =
      W32GetSessionStateForSession(GetCurrentProcessSessionId());

  return state ? state->UserGdi : nullptr;
}

PVOID NTAPI W32GetUserInputMgrSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->UserInputMgr;
}

PVOID NTAPI W32GetWin32kSysSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->Win32kSys;
}

PVOID NTAPI W32GetUserCoreMessagingSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->UserCoreMessaging;
}

PVOID NTAPI W32GetInputMonitorSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->InputMonitor;
}

PVOID NTAPI W32GetDCompSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->DComp;
}

PVOID NTAPI W32GetHeapSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->Heap;
}

PVOID NTAPI W32GetSiloSessionState(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->Silo;
}

PVOID NTAPI W32GetWin32kApiSetTable(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->DispatchRoot;
}

PVOID NTAPI W32GetWin32kFullApiSetTable(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->FullApiSetTable;
}

PVOID NTAPI W32GetWin32kBaseApiSetTable(void)
{
  return ((W32_SESSION_STATE_ *)W32GetSessionState())->BaseApiSetTable;
}

// Also exported as W32GetDebugState.
ULONG_PTR NTAPI IsSysEntryApiExtSupported(void)
{
  return 0;
}

// Also exported as Win32kAsyncProcessFreezeThawSupportIsActive.
BOOLEAN NTAPI IsWin32kJobNotifyCallOutPresent(void)
{
  return TRUE;
}

void NTAPI SysEntryRegisterWin32kBaseDriverUnload(PVOID unload)
{
  (void)unload;
}

NTSTATUS NTAPI Win32kGetSupportedExportsVersion(PULONG version)
{
  *version = 1;
  return STATUS_SUCCESS;
}

// The header is a version of 1 and the count of routines the kernel has.
NTSTATUS NTAPI Win32kKernelExportsSet(const ULONG *header, const PVOID *exports,
                                      ULONG count)
{
  ULONG copy = count;

  if (header[0] != 1 || header[1] < 4) {
    return STATUS_NOT_SUPPORTED;
  }

  if (header[1] > 4) {
    copy = RTL_NUMBER_OF(KernelExports);

    if (count < copy) {
      return STATUS_NOT_SUPPORTED;
    }
  }
  else if (copy > RTL_NUMBER_OF(KernelExports)) {
    return STATUS_NOT_SUPPORTED;
  }

  for (ULONG i = 0; i < copy; i++) {
    KernelExports[i] = exports[i];
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI Win32kSystemTableAdd(void)
{
  KeAddSystemServiceTable(W32pServiceTable, nullptr, W32pServiceLimit,
                          W32pArgumentTable, 1);
  KeAddSystemServiceTable(W32pServiceTableFilter, nullptr,
                          W32pServiceLimitFilter, W32pArgumentTableFilter, 2);
  return STATUS_SUCCESS;
}

// Stands in for PsIsWin32KFilterEnabled of ntoskrnl, which Mime does not
// export yet. The kernel never selects the filter table, so no process is
// filtered.
BOOLEAN NTAPI W32FilterEnabled(void)
{
  return FALSE;
}

static void NTAPI w32_bind_genuine_slot(ULONG group, ULONG slot, PVOID genuine,
                                        PVOID backing)
{
  if (!genuine || !backing)
    return;

  ULONG_PTR addr = (ULONG_PTR)genuine;
  ULONG idx = (ULONG)(((addr >> 4) ^ (addr >> 14)) & (W32_DIRECT_MAP_SLOTS - 1u));
  for (ULONG probe = 0; probe < W32_DIRECT_MAP_SLOTS; probe++) {
    PVOID cur = __atomic_load_n(&g_w32_direct_map[idx].Genuine,
                                __ATOMIC_ACQUIRE);
    if (cur == genuine) {
      __atomic_store_n(&g_w32_direct_map[idx].Backing, backing,
                       __ATOMIC_RELEASE);
      break;
    }
    if (!cur) {
      __atomic_store_n(&g_w32_direct_map[idx].Backing, backing,
                       __ATOMIC_RELAXED);
      __atomic_store_n(&g_w32_direct_map[idx].Genuine, genuine,
                       __ATOMIC_RELEASE);
      break;
    }
    idx = (idx + 1u) & (W32_DIRECT_MAP_SLOTS - 1u);
  }

  for (ULONG s = 0; s < 2u; s++) {
    W32_SESSION_STATE_ *state = W32GetSessionStateForSession(s);
    if (!state || !state->DispatchRoot)
      continue;
    PVOID *tbl = *(PVOID **)(state->DispatchRoot + group);
    if (!tbl)
      continue;
    PVOID expected = backing;
    __atomic_compare_exchange_n(&tbl[slot / sizeof(PVOID)], &expected, genuine,
                                FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
  }

  if (group == W32_GROUP_NtUserGetAsyncKeyState &&
      slot == W32_SLOT_NtUserGetAsyncKeyState) {
    __atomic_store_n(&g_expected_async_key_state, genuine, __ATOMIC_RELEASE);
  }
  else if (group == W32_GROUP_NtUserGetKeyState &&
           slot == W32_SLOT_NtUserGetKeyState) {
    __atomic_store_n(&g_expected_key_state, genuine, __ATOMIC_RELEASE);
  }
}

BOOLEAN W32DispatchInitialize(WIN32_CALLOUTS *callouts)
{
  g_expected_async_key_state = (PVOID)NtUserGetAsyncKeyState;
  g_expected_key_state = (PVOID)NtUserGetKeyState;
  gSessionGlobalSlots = W32Alloc(W32_MAX_SESSIONS * sizeof(PVOID));
  if (!gSessionGlobalSlots)
    return FALSE;
  gLowSessionGlobalSlots[0] = alloc_session_state();
  gSessionGlobalSlots[0] = alloc_session_state();
  if (!gLowSessionGlobalSlots[0] || !gSessionGlobalSlots[0])
    return FALSE;

  for (ULONG i = 0; i < RTL_NUMBER_OF(g_w32_private_inits); i++) {
    ULONG off = g_w32_private_inits[i].Offset;
    if (off < W32_PRIVATE_COUNT) {
      g_private_services[off].Routine = g_w32_private_inits[i].Routine;
      g_private_services[off].StackArgs = g_w32_private_inits[i].StackArgs;
      g_private_services[off].Implemented = 1;
    }
  }

  callouts->PrivateServices = g_private_services;
  callouts->PrivateServiceBase = W32_PRIVATE_BASE;
  callouts->PrivateServiceCount = W32_PRIVATE_COUNT;
  callouts->ExtBinds = g_w32_ext_binds;
  callouts->ExtBindCount = RTL_NUMBER_OF(g_w32_ext_binds);
  callouts->ExtDxgkDefault = (PVOID)w32_dxgk_not_implemented;
  callouts->ExtOtherDefault = (PVOID)w32_ext_zero;
  callouts->SlotBinds = g_w32_slot_inits;
  callouts->SlotBindCount = RTL_NUMBER_OF(g_w32_slot_inits);
  callouts->LowSessionSlot0 = gLowSessionGlobalSlots[0];
  callouts->SessionGlobalSlots = gSessionGlobalSlots;
  callouts->BindGenuineSlot = w32_bind_genuine_slot;

  if (!KeAddSystemServiceTable(W32pServiceTable, nullptr, W32pServiceLimit,
                               W32pArgumentTable, 1))
    return FALSE;
  if (!KeAddSystemServiceTable(W32pServiceTableFilter, nullptr,
                               W32pServiceLimitFilter, W32pArgumentTableFilter,
                               2))
    return FALSE;
  return TRUE;
}

BOOLEAN W32DispatchFastAllowed(ULONG number)
{
  W32_SESSION_STATE_ *state = W32GetSessionState();
  if (!state || !state->DispatchRoot)
    return TRUE;
  if (number == MIME_SVC_NtUserGetAsyncKeyState) {
    PVOID *tbl = *(PVOID **)(state->DispatchRoot +
                             W32_GROUP_NtUserGetAsyncKeyState);
    ULONG idx = W32_SLOT_NtUserGetAsyncKeyState / sizeof(PVOID);
    PVOID expected =
      __atomic_load_n(&g_expected_async_key_state, __ATOMIC_ACQUIRE);
    return tbl && tbl[idx] == expected;
  }
  if (number == MIME_SVC_NtUserGetKeyState) {
    PVOID *tbl =
        *(PVOID **)(state->DispatchRoot + W32_GROUP_NtUserGetKeyState);
    ULONG idx = W32_SLOT_NtUserGetKeyState / sizeof(PVOID);
    PVOID expected = __atomic_load_n(&g_expected_key_state, __ATOMIC_ACQUIRE);
    return tbl && tbl[idx] == expected;
  }
  return TRUE;
}

#else

BOOLEAN W32DispatchInitialize(WIN32_CALLOUTS *callouts)
{
  (void)callouts;
  return TRUE;
}

BOOLEAN W32DispatchFastAllowed(ULONG number)
{
  (void)number;
  return TRUE;
}

#endif
