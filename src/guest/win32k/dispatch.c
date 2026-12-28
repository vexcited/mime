#include <mime/ddk.h>
#include "mime_svc_win32k.h"

extern void *W32Alloc(SIZE_T size);
NTKERNELAPI ULONG NTAPI PsGetProcessSessionIdEx(PEPROCESS process);
NTKERNELAPI ULONG NTAPI PsGetJobSessionId(PVOID job);
NTKERNELAPI PVOID NTAPI MmPageEntireDriver(PVOID address);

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
  PVOID Reserved48;
  PVOID DxgkInterface;
  UCHAR Reserved[0x30];
  PUCHAR DispatchRoot;
  PVOID FullApiSetTable;
  PVOID BaseApiSetTable;
  UCHAR Tail[0x60];
} W32_SESSION_STATE_;
MIME_STATIC_ASSERT(offsetof(W32_SESSION_STATE_, Silo) == 0x40,
                   "W32_SESSION_STATE_ Silo");
MIME_STATIC_ASSERT(offsetof(W32_SESSION_STATE_, DxgkInterface) == 0x50,
                   "W32_SESSION_STATE_ DxgkInterface");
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

#define W32_DIRECT_MAP_SLOTS 4096u

typedef struct W32_DIRECT_ENTRY {
  PVOID Genuine;
  PVOID Backing;
} W32_DIRECT_ENTRY;

MIME_STATIC_ASSERT(sizeof(W32_DIRECT_ENTRY) == 16, "W32_DIRECT_ENTRY size");

#include "x64/win32k_dispatch_slots.inc"

MIME_STATIC_ASSERT(RTL_NUMBER_OF(g_w32_slot_inits) * 2u <= W32_DIRECT_MAP_SLOTS,
                   "g_w32_direct_map too small");

W32_DIRECT_ENTRY g_w32_direct_map[W32_DIRECT_MAP_SLOTS];
static ULONG g_w32_direct_count;
static PVOID g_expected_async_key_state;
static PVOID g_expected_key_state;

extern LONG W32pServiceTable[];
extern UCHAR W32pArgumentTable[];
extern ULONG W32pServiceLimit;
extern LONG W32pServiceTableFilter[];
extern UCHAR W32pArgumentTableFilter[];
extern ULONG W32pServiceLimitFilter;

extern PVOID NTAPI SysEntryGetW32pServiceTable(void);
extern PVOID NTAPI SysEntryGetW32pServiceTableFilter(void);
extern PVOID NTAPI SysEntryGetW32pArgumentTable(void);
extern PVOID NTAPI SysEntryGetW32pArgumentTableFilter(void);
extern ULONG NTAPI SysEntryGetW32pServiceLimit(void);
extern ULONG NTAPI SysEntryGetW32pServiceLimitFilter(void);
extern ULONG NTAPI SysEntryGetDispatchTableValues(void);
extern ULONG NTAPI SysEntryGetDispatchTableValuesFilter(void);

static PVOID gLowSessionGlobalSlots[1];
static PVOID *gSessionGlobalSlots;

static KSERVICE_DESCRIPTOR g_private_services[W32_PRIVATE_COUNT];

// What the kernel hands to Win32kKernelExportsSet. The Kf routines of the
// generated dispatcher call through it.
PVOID KernelExports[8];

ULONG gSessionApiSetHostRefCount;
PVOID gSessionApiSetHostRefCountLock;

PVOID g_win32kbase_driver_unload;
static WIN32_CALLOUTS *g_established_callouts;
static BOOLEAN g_callouts_established;
static PEPROCESS g_session_processes[W32_MAX_SESSIONS];
static ULONG g_max_session_id = 1u;
static KSPIN_LOCK g_session_lock;

typedef struct W32_SESSION_CHANGE_STATE {
  ULONG LastEvent;
  ULONG EventCount;
  LARGE_INTEGER Timestamp;
} W32_SESSION_CHANGE_STATE;

static W32_SESSION_CHANGE_STATE g_session_changes[W32_MAX_SESSIONS];

#define W32_BLACKBOX_SLOTS 64u
#define W32_BLACKBOX_PAYLOAD 32u

typedef struct W32_BLACKBOX_ENTRY {
  ULONG Code;
  ULONG Flags;
  ULONG Size;
  ULONG SessionId;
  HANDLE ProcessId;
  HANDLE ThreadId;
  LARGE_INTEGER Timestamp;
  UCHAR Data[W32_BLACKBOX_PAYLOAD];
} W32_BLACKBOX_ENTRY;

static W32_BLACKBOX_ENTRY g_blackbox_ring[W32_BLACKBOX_SLOTS];
static ULONG g_blackbox_head;

enum {
  W32_SLOT_EMPTY = 0,
  W32_SLOT_OCCUPIED = 1,
  W32_SLOT_TOMBSTONE = 2,
};

#define W32_DX_PROCESS_SLOTS 512u
#define W32_DX_PROCESS_MASK (W32_DX_PROCESS_SLOTS - 1u)

typedef struct W32_DX_PROCESS {
  PEPROCESS Process;
  ULONG InterferenceCount;
  UCHAR State;
  BOOLEAN Frozen;
} W32_DX_PROCESS;

static W32_DX_PROCESS g_dx_processes[W32_DX_PROCESS_SLOTS];
static W32_DX_PROCESS g_dx_rehash_tmp[W32_DX_PROCESS_SLOTS];
static ULONG g_dx_count;
static ULONG g_dx_tombstones;

#define W32_JOB_ENTRY_SLOTS 512u
#define W32_JOB_ENTRY_MASK (W32_JOB_ENTRY_SLOTS - 1u)
#define W32_JOB_HEAD_SLOTS 256u
#define W32_JOB_HEAD_MASK (W32_JOB_HEAD_SLOTS - 1u)
#define W32_JOB_NONE 0xFFFFFFFFu

typedef struct W32_JOB_ENTRY {
  PVOID Job;
  PEPROCESS Process;
  ULONG SessionId;
  ULONG NextForJob;
  UCHAR State;
} W32_JOB_ENTRY;

typedef struct W32_JOB_HEAD {
  PVOID Job;
  ULONG FirstSlot;
  UCHAR State;
} W32_JOB_HEAD;

static W32_JOB_ENTRY g_job_entries[W32_JOB_ENTRY_SLOTS];
static W32_JOB_ENTRY g_job_rehash_tmp[W32_JOB_ENTRY_SLOTS];
static W32_JOB_HEAD g_job_heads[W32_JOB_HEAD_SLOTS];
static ULONG g_job_count;
static ULONG g_job_tombstones;
static ULONG g_job_head_tombstones;

static ULONG w32_hash_ptr(const void *ptr)
{
  ULONG_PTR x = (ULONG_PTR)ptr;
  x ^= x >> 16;
  x *= 0x45D9F3Bull;
  x ^= x >> 16;
  return (ULONG)x;
}

static ULONG w32_hash_pair(const void *a, const void *b)
{
  ULONG ha = w32_hash_ptr(a);
  ULONG hb = w32_hash_ptr(b);
  return ha ^ (hb * 0x9E3779B9u + (ha << 6) + (ha >> 2));
}

static void dx_table_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < W32_DX_PROCESS_SLOTS; i++) {
    if (g_dx_processes[i].State == W32_SLOT_OCCUPIED) {
      g_dx_rehash_tmp[n++] = g_dx_processes[i];
    }
    g_dx_processes[i].Process = nullptr;
    g_dx_processes[i].InterferenceCount = 0u;
    g_dx_processes[i].State = W32_SLOT_EMPTY;
    g_dx_processes[i].Frozen = FALSE;
  }

  g_dx_count = 0u;
  g_dx_tombstones = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = w32_hash_ptr(g_dx_rehash_tmp[i].Process) & W32_DX_PROCESS_MASK;
    for (ULONG probe = 0u; probe < W32_DX_PROCESS_SLOTS; probe++) {
      if (g_dx_processes[idx].State == W32_SLOT_EMPTY) {
        g_dx_processes[idx] = g_dx_rehash_tmp[i];
        g_dx_count++;
        break;
      }
      idx = (idx + 1u) & W32_DX_PROCESS_MASK;
    }
  }
}

static W32_DX_PROCESS *dx_table_find_locked(PEPROCESS process)
{
  if (!g_dx_count) {
    return nullptr;
  }

  ULONG idx = w32_hash_ptr(process) & W32_DX_PROCESS_MASK;
  for (ULONG probe = 0u; probe < W32_DX_PROCESS_SLOTS; probe++) {
    W32_DX_PROCESS *e = &g_dx_processes[idx];
    if (e->State == W32_SLOT_EMPTY) {
      return nullptr;
    }
    if (e->State == W32_SLOT_OCCUPIED && e->Process == process) {
      return e;
    }
    idx = (idx + 1u) & W32_DX_PROCESS_MASK;
  }

  return nullptr;
}

static W32_JOB_HEAD *job_head_find_or_add_locked(PVOID job, BOOLEAN create)
{
  ULONG idx = w32_hash_ptr(job) & W32_JOB_HEAD_MASK;
  ULONG first_tomb = W32_JOB_HEAD_SLOTS;

  for (ULONG probe = 0u; probe < W32_JOB_HEAD_SLOTS; probe++) {
    W32_JOB_HEAD *h = &g_job_heads[idx];
    if (h->State == W32_SLOT_EMPTY) {
      if (!create) {
        return nullptr;
      }
      if (first_tomb < W32_JOB_HEAD_SLOTS) {
        h = &g_job_heads[first_tomb];
        g_job_head_tombstones--;
      }
      h->Job = job;
      h->FirstSlot = W32_JOB_NONE;
      h->State = W32_SLOT_OCCUPIED;
      return h;
    }
    if (h->State == W32_SLOT_OCCUPIED && h->Job == job) {
      return h;
    }
    if (h->State == W32_SLOT_TOMBSTONE && first_tomb == W32_JOB_HEAD_SLOTS) {
      first_tomb = idx;
    }
    idx = (idx + 1u) & W32_JOB_HEAD_MASK;
  }

  if (create && first_tomb < W32_JOB_HEAD_SLOTS) {
    W32_JOB_HEAD *h = &g_job_heads[first_tomb];
    g_job_head_tombstones--;
    h->Job = job;
    h->FirstSlot = W32_JOB_NONE;
    h->State = W32_SLOT_OCCUPIED;
    return h;
  }

  return nullptr;
}

static void job_table_insert_locked(PVOID job, PEPROCESS process,
                                    ULONG session)
{
  ULONG idx = w32_hash_pair(job, process) & W32_JOB_ENTRY_MASK;
  ULONG first_tomb = W32_JOB_ENTRY_SLOTS;

  for (ULONG probe = 0u; probe < W32_JOB_ENTRY_SLOTS; probe++) {
    W32_JOB_ENTRY *e = &g_job_entries[idx];
    if (e->State == W32_SLOT_EMPTY) {
      ULONG target = first_tomb < W32_JOB_ENTRY_SLOTS ? first_tomb : idx;
      if (first_tomb < W32_JOB_ENTRY_SLOTS) {
        g_job_tombstones--;
      }
      W32_JOB_HEAD *head = job_head_find_or_add_locked(job, TRUE);
      if (!head) {
        return;
      }
      W32_JOB_ENTRY *dst = &g_job_entries[target];
      dst->Job = job;
      dst->Process = process;
      dst->SessionId = session;
      dst->NextForJob = head->FirstSlot;
      dst->State = W32_SLOT_OCCUPIED;
      head->FirstSlot = target;
      g_job_count++;
      return;
    }
    if (e->State == W32_SLOT_OCCUPIED && e->Job == job &&
        e->Process == process) {
      e->SessionId = session;
      return;
    }
    if (e->State == W32_SLOT_TOMBSTONE && first_tomb == W32_JOB_ENTRY_SLOTS) {
      first_tomb = idx;
    }
    idx = (idx + 1u) & W32_JOB_ENTRY_MASK;
  }

  if (first_tomb < W32_JOB_ENTRY_SLOTS) {
    W32_JOB_HEAD *head = job_head_find_or_add_locked(job, TRUE);
    if (!head) {
      return;
    }
    g_job_tombstones--;
    W32_JOB_ENTRY *dst = &g_job_entries[first_tomb];
    dst->Job = job;
    dst->Process = process;
    dst->SessionId = session;
    dst->NextForJob = head->FirstSlot;
    dst->State = W32_SLOT_OCCUPIED;
    head->FirstSlot = first_tomb;
    g_job_count++;
  }
}

static void job_table_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < W32_JOB_ENTRY_SLOTS; i++) {
    if (g_job_entries[i].State == W32_SLOT_OCCUPIED) {
      g_job_rehash_tmp[n++] = g_job_entries[i];
    }
    g_job_entries[i].Job = nullptr;
    g_job_entries[i].Process = nullptr;
    g_job_entries[i].SessionId = 0u;
    g_job_entries[i].NextForJob = W32_JOB_NONE;
    g_job_entries[i].State = W32_SLOT_EMPTY;
  }

  for (ULONG i = 0u; i < W32_JOB_HEAD_SLOTS; i++) {
    g_job_heads[i].Job = nullptr;
    g_job_heads[i].FirstSlot = W32_JOB_NONE;
    g_job_heads[i].State = W32_SLOT_EMPTY;
  }

  g_job_count = 0u;
  g_job_tombstones = 0u;
  g_job_head_tombstones = 0u;

  for (ULONG i = 0u; i < n; i++) {
    job_table_insert_locked(g_job_rehash_tmp[i].Job,
                            g_job_rehash_tmp[i].Process,
                            g_job_rehash_tmp[i].SessionId);
  }
}

typedef struct W32_DXGK_INTERFACE {
  ULONG Size;
  ULONG Version;
  PVOID DeviceObject;
  PVOID Context;
  PVOID InterfaceRef;
  PVOID Cleanup;
  PVOID ProcessCallout;
  PVOID ProcessFreeze;
  PVOID ProcessThaw;
  UCHAR Pad40[0x120];
  PVOID ThreadCallout;
  UCHAR Pad168[0x90];
  PVOID GetProcessInterferenceCount;
  PVOID GetGpuUsageStatistics;
  UCHAR Pad208[0x138];
  ULONG TearDownLddmSpriteDisabled;
  ULONG Pad344;
  PVOID FileObject;
  UCHAR Tail[0x10];
} W32_DXGK_INTERFACE;

MIME_STATIC_ASSERT(offsetof(W32_DXGK_INTERFACE, Cleanup) == 0x20,
                   "W32_DXGK_INTERFACE Cleanup");
MIME_STATIC_ASSERT(offsetof(W32_DXGK_INTERFACE, ProcessCallout) == 0x28,
                   "W32_DXGK_INTERFACE ProcessCallout");
MIME_STATIC_ASSERT(offsetof(W32_DXGK_INTERFACE, ProcessFreeze) == 0x30,
                   "W32_DXGK_INTERFACE ProcessFreeze");
MIME_STATIC_ASSERT(offsetof(W32_DXGK_INTERFACE, ProcessThaw) == 0x38,
                   "W32_DXGK_INTERFACE ProcessThaw");
MIME_STATIC_ASSERT(offsetof(W32_DXGK_INTERFACE, ThreadCallout) == 0x160,
                   "W32_DXGK_INTERFACE ThreadCallout");
MIME_STATIC_ASSERT(
    offsetof(W32_DXGK_INTERFACE, GetProcessInterferenceCount) == 0x1F8,
    "W32_DXGK_INTERFACE GetProcessInterferenceCount");
MIME_STATIC_ASSERT(
    offsetof(W32_DXGK_INTERFACE, GetGpuUsageStatistics) == 0x200,
    "W32_DXGK_INTERFACE GetGpuUsageStatistics");
MIME_STATIC_ASSERT(
    offsetof(W32_DXGK_INTERFACE, TearDownLddmSpriteDisabled) == 0x340,
    "W32_DXGK_INTERFACE TearDownLddmSpriteDisabled");

NTSTATUS NTAPI DxDdCleanupDxGraphics(void);
NTSTATUS NTAPI DxDdProcessCallout(PEPROCESS process, BOOLEAN initialize);
NTSTATUS NTAPI DxDdThreadCallout(PETHREAD thread, BOOLEAN initialize);
NTSTATUS NTAPI DxGetGpuUsageStatistics(PVOID stats);
NTSTATUS NTAPI DxGetProcessInterferenceCount(PEPROCESS process, PULONG count);
NTSTATUS NTAPI DxNotifyProcessFreezeCallout(PEPROCESS process);
NTSTATUS NTAPI DxNotifyProcessThawCallout(PEPROCESS process);

static W32_DXGK_INTERFACE *ensure_dxgk_interface(W32_SESSION_STATE_ *state)
{
  if (!state) {
    return nullptr;
  }

  W32_DXGK_INTERFACE *iface = state->DxgkInterface;
  if (iface) {
    return iface;
  }

  iface = W32Alloc(sizeof(*iface));
  if (!iface) {
    return nullptr;
  }

  iface->Size = sizeof(*iface);
  iface->Version = 1u;
  iface->Cleanup = (PVOID)DxDdCleanupDxGraphics;
  iface->ProcessCallout = (PVOID)DxDdProcessCallout;
  iface->ProcessFreeze = (PVOID)DxNotifyProcessFreezeCallout;
  iface->ProcessThaw = (PVOID)DxNotifyProcessThawCallout;
  iface->ThreadCallout = (PVOID)DxDdThreadCallout;
  iface->GetProcessInterferenceCount = (PVOID)DxGetProcessInterferenceCount;
  iface->GetGpuUsageStatistics = (PVOID)DxGetGpuUsageStatistics;
  state->DxgkInterface = iface;
  return iface;
}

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

  ensure_dxgk_interface(state);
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
  g_win32kbase_driver_unload = unload;
}

NTSTATUS NTAPI SysEntryPsEstablishWin32Callouts(WIN32_CALLOUTS *callouts)
{
  if (!callouts) {
    return STATUS_INVALID_PARAMETER;
  }

  PsEstablishWin32Callouts(callouts);

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  g_established_callouts = callouts;
  g_callouts_established = TRUE;
  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SysEntryPsUnEstablishWin32Callouts(void)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  if (g_callouts_established && g_established_callouts) {
    g_established_callouts = nullptr;
    g_callouts_established = FALSE;
  }
  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SysEntrySMgrNotifySessionChange(ULONG session_id,
                                               ULONG event_type)
{
  if (session_id >= W32_MAX_SESSIONS) {
    return STATUS_INVALID_PARAMETER;
  }

  LARGE_INTEGER now;
  KeQuerySystemTime(&now);

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  g_session_changes[session_id].LastEvent = event_type;
  g_session_changes[session_id].EventCount++;
  g_session_changes[session_id].Timestamp = now;
  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SysEntryWin32kBlackBoxLogFailure(ULONG code, PVOID data,
                                                ULONG size, ULONG flags)
{
  W32_BLACKBOX_ENTRY item;
  item.Code = code;
  item.Flags = flags;
  item.Size = size;
  item.SessionId = PsGetProcessSessionIdEx(PsGetCurrentProcess());
  item.ProcessId = PsGetCurrentProcessId();
  item.ThreadId = PsGetCurrentThreadId();
  KeQuerySystemTime(&item.Timestamp);

  for (ULONG i = 0u; i < W32_BLACKBOX_PAYLOAD; i++) {
    item.Data[i] = 0u;
  }

  if (data && size) {
    ULONG copy_len = size > W32_BLACKBOX_PAYLOAD ? W32_BLACKBOX_PAYLOAD : size;
    PUCHAR src = (PUCHAR)data;
    if (MmIsAddressValid(src) && MmIsAddressValid(src + copy_len - 1u)) {
      for (ULONG i = 0u; i < copy_len; i++) {
        item.Data[i] = src[i];
      }
    }
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  ULONG slot = g_blackbox_head & (W32_BLACKBOX_SLOTS - 1u);
  g_blackbox_ring[slot] = item;
  g_blackbox_head++;
  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

const PVOID ext_ms_win_moderncore_win32k_base_sysentry_l1_table[14] = {
  (PVOID)IsSysEntryApiExtSupported,
  (PVOID)SysEntryGetDispatchTableValues,
  (PVOID)SysEntryGetW32pServiceTable,
  (PVOID)SysEntryGetW32pServiceLimit,
  (PVOID)SysEntryGetW32pArgumentTable,
  (PVOID)SysEntryGetDispatchTableValuesFilter,
  (PVOID)SysEntryGetW32pServiceTableFilter,
  (PVOID)SysEntryGetW32pServiceLimitFilter,
  (PVOID)SysEntryGetW32pArgumentTableFilter,
  (PVOID)SysEntryPsEstablishWin32Callouts,
  (PVOID)SysEntryPsUnEstablishWin32Callouts,
  (PVOID)SysEntrySMgrNotifySessionChange,
  (PVOID)SysEntryRegisterWin32kBaseDriverUnload,
  (PVOID)SysEntryWin32kBlackBoxLogFailure,
};

const ULONG ext_ms_win_moderncore_win32k_base_sysentry_l1_table_size = 14u;

ULONG NTAPI W32GetMaxSessionCount(void)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  ULONG max_id = g_max_session_id;
  KeReleaseSpinLock(&g_session_lock, irql);
  return max_id + 1u;
}

NTSTATUS NTAPI W32RegisterSessionProcess(void)
{
  ULONG session = GetCurrentProcessSessionId();
  if (session >= W32_MAX_SESSIONS) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  NTSTATUS status = STATUS_SUCCESS;

  if (g_session_processes[session]) {
    status = STATUS_UNSUCCESSFUL;
  }
  else {
    g_session_processes[session] = PsGetCurrentProcess();
    if (session > g_max_session_id) {
      g_max_session_id = session;
    }
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  return status;
}

NTSTATUS NTAPI W32UnregisterSessionProcess(void)
{
  ULONG session = GetCurrentProcessSessionId();
  if (session >= W32_MAX_SESSIONS) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);

  if (g_session_processes[session] == PsGetCurrentProcess()) {
    g_session_processes[session] = nullptr;
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

PEPROCESS NTAPI W32GetReferencedSessionProcessWithTag(ULONG session, ULONG tag,
                                                      PVOID *out_state)
{
  (void)tag;

  if (session >= W32_MAX_SESSIONS) {
    return nullptr;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  PEPROCESS proc = g_session_processes[session];
  if (proc) {
    ObReferenceObject(proc);
  }
  KeReleaseSpinLock(&g_session_lock, irql);

  if (proc && out_state) {
    *out_state = W32GetSessionStateForSession(session);
  }

  return proc;
}

PVOID NTAPI W32PageEntireDriver(PVOID address)
{
  if (!address) {
    return nullptr;
  }

  return MmPageEntireDriver(address);
}

NTSTATUS NTAPI InitializeGraphicsInfrastructure(PVOID param)
{
  (void)param;
  W32_SESSION_STATE_ *state = W32GetSessionState();
  if (!state) {
    return STATUS_UNSUCCESSFUL;
  }

  return ensure_dxgk_interface(state) ? STATUS_SUCCESS
                                      : STATUS_INSUFFICIENT_RESOURCES;
}

PVOID NTAPI DxDdGetDxgkWin32kInterface(void)
{
  W32_SESSION_STATE_ *state =
      W32GetSessionStateForSession(GetCurrentProcessSessionId());
  return ensure_dxgk_interface(state);
}

ULONG NTAPI DxDdIsTearDownLddmSpriteDisabled(void)
{
  W32_DXGK_INTERFACE *iface = DxDdGetDxgkWin32kInterface();
  return iface ? iface->TearDownLddmSpriteDisabled : 0u;
}

NTSTATUS NTAPI DxDdCleanupDxGraphics(void)
{
  W32_SESSION_STATE_ *state = W32GetSessionState();
  if (state && state->DxgkInterface) {
    W32_DXGK_INTERFACE *iface = state->DxgkInterface;
    iface->FileObject = nullptr;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DxDdProcessCallout(PEPROCESS process, BOOLEAN initialize)
{
  if (!process) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);

  if (initialize) {
    if (g_dx_tombstones &&
        (g_dx_count + g_dx_tombstones) >= ((W32_DX_PROCESS_SLOTS * 3u) / 4u)) {
      dx_table_rehash_locked();
    }

    ULONG idx = w32_hash_ptr(process) & W32_DX_PROCESS_MASK;
    ULONG first_tomb = W32_DX_PROCESS_SLOTS;

    for (ULONG probe = 0u; probe < W32_DX_PROCESS_SLOTS; probe++) {
      W32_DX_PROCESS *e = &g_dx_processes[idx];
      if (e->State == W32_SLOT_EMPTY) {
        if (first_tomb < W32_DX_PROCESS_SLOTS) {
          e = &g_dx_processes[first_tomb];
          g_dx_tombstones--;
        }
        e->Process = process;
        e->Frozen = FALSE;
        e->InterferenceCount = 0u;
        e->State = W32_SLOT_OCCUPIED;
        g_dx_count++;
        first_tomb = W32_DX_PROCESS_SLOTS;
        break;
      }
      if (e->State == W32_SLOT_OCCUPIED && e->Process == process) {
        e->Frozen = FALSE;
        e->InterferenceCount = 0u;
        first_tomb = W32_DX_PROCESS_SLOTS;
        break;
      }
      if (e->State == W32_SLOT_TOMBSTONE &&
          first_tomb == W32_DX_PROCESS_SLOTS) {
        first_tomb = idx;
      }
      idx = (idx + 1u) & W32_DX_PROCESS_MASK;
    }

    if (first_tomb < W32_DX_PROCESS_SLOTS) {
      W32_DX_PROCESS *e = &g_dx_processes[first_tomb];
      g_dx_tombstones--;
      e->Process = process;
      e->Frozen = FALSE;
      e->InterferenceCount = 0u;
      e->State = W32_SLOT_OCCUPIED;
      g_dx_count++;
    }
  }
  else {
    W32_DX_PROCESS *e = dx_table_find_locked(process);
    if (e) {
      e->Process = nullptr;
      e->Frozen = FALSE;
      e->InterferenceCount = 0u;
      e->State = W32_SLOT_TOMBSTONE;
      g_dx_count--;
      g_dx_tombstones++;
      if (g_dx_tombstones >= (W32_DX_PROCESS_SLOTS / 4u)) {
        dx_table_rehash_locked();
      }
    }
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DxDdThreadCallout(PETHREAD thread, BOOLEAN initialize)
{
  (void)initialize;
  return thread ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI DxGetGpuUsageStatistics(PVOID stats)
{
  if (!stats) {
    return STATUS_INVALID_PARAMETER;
  }

  PUCHAR p = stats;
  for (ULONG i = 0; i < 0x20u; i++) {
    p[i] = 0;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DxGetProcessInterferenceCount(PEPROCESS process, PULONG count)
{
  if (!process || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG found = 0u;
  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);

  W32_DX_PROCESS *e = dx_table_find_locked(process);
  if (e) {
    found = e->InterferenceCount;
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  *count = found;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DxNotifyProcessFreezeCallout(PEPROCESS process)
{
  if (!process) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);

  W32_DX_PROCESS *e = dx_table_find_locked(process);
  if (e) {
    e->Frozen = TRUE;
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DxNotifyProcessThawCallout(PEPROCESS process)
{
  if (!process) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);

  W32_DX_PROCESS *e = dx_table_find_locked(process);
  if (e) {
    e->Frozen = FALSE;
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI Win32kJobAddProcessNotify(PVOID job, PEPROCESS process)
{
  if (!job || !process) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG session = PsGetJobSessionId(job);
  if (session >= W32_MAX_SESSIONS) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);
  if (g_job_tombstones &&
      (g_job_count + g_job_tombstones) >= ((W32_JOB_ENTRY_SLOTS * 3u) / 4u)) {
    job_table_rehash_locked();
  }
  job_table_insert_locked(job, process, session);
  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI Win32kJobTerminateNotify(PVOID job)
{
  if (!job) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_session_lock, &irql);

  W32_JOB_HEAD *head = g_job_count ? job_head_find_or_add_locked(job, FALSE)
                                   : nullptr;
  if (head) {
    ULONG slot = head->FirstSlot;
    while (slot != W32_JOB_NONE && slot < W32_JOB_ENTRY_SLOTS) {
      W32_JOB_ENTRY *e = &g_job_entries[slot];
      ULONG next = e->NextForJob;
      e->Job = nullptr;
      e->Process = nullptr;
      e->SessionId = 0u;
      e->NextForJob = W32_JOB_NONE;
      e->State = W32_SLOT_TOMBSTONE;
      g_job_count--;
      g_job_tombstones++;
      slot = next;
    }

    head->Job = nullptr;
    head->FirstSlot = W32_JOB_NONE;
    head->State = W32_SLOT_TOMBSTONE;
    g_job_head_tombstones++;

    if (g_job_tombstones >= (W32_JOB_ENTRY_SLOTS / 4u) ||
        g_job_head_tombstones >= (W32_JOB_HEAD_SLOTS / 4u)) {
      job_table_rehash_locked();
    }
  }

  KeReleaseSpinLock(&g_session_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI Win32kJobUpdateUIRestrictionsNotify(PVOID job)
{
  if (!job) {
    return STATUS_INVALID_PARAMETER;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI Win32kProcessFreezeChangeNotify(ULONG session_id,
                                               PEPROCESS process,
                                               ULONG freeze_flags)
{
  if (!process || session_id >= W32_MAX_SESSIONS) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!W32GetSessionStateForSession(session_id)) {
    return STATUS_INVALID_PARAMETER;
  }

  if (freeze_flags & 1u) {
    return DxNotifyProcessFreezeCallout(process);
  }

  return DxNotifyProcessThawCallout(process);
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
  ULONG idx = (ULONG)(((addr >> 4) ^ (addr >> 16)) &
                      (W32_DIRECT_MAP_SLOTS - 1u));
  BOOLEAN inserted = FALSE;
  for (ULONG probe = 0; probe < W32_DIRECT_MAP_SLOTS; probe++) {
    PVOID cur = __atomic_load_n(&g_w32_direct_map[idx].Genuine,
                                __ATOMIC_ACQUIRE);
    if (cur == genuine) {
      __atomic_store_n(&g_w32_direct_map[idx].Backing, backing,
                       __ATOMIC_RELEASE);
      inserted = TRUE;
      break;
    }
    if (!cur) {
      /* keep at least one empty sentinel slot for open addressing. */
      if (g_w32_direct_count + 1u >= W32_DIRECT_MAP_SLOTS)
        break;
      __atomic_store_n(&g_w32_direct_map[idx].Backing, backing,
                       __ATOMIC_RELAXED);
      __atomic_store_n(&g_w32_direct_map[idx].Genuine, genuine,
                       __ATOMIC_RELEASE);
      g_w32_direct_count++;
      inserted = TRUE;
      break;
    }
    idx = (idx + 1u) & (W32_DIRECT_MAP_SLOTS - 1u);
  }
  if (!inserted)
    return;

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
  KeInitializeSpinLock(&g_session_lock);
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
