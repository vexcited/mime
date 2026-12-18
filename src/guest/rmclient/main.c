#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define HAM_MAX_CONNS 64u
#define HAM_MAX_ACTIVITIES 128u
#define HAM_MAX_DEPS 128u
#define HAM_PROPS_SIZE 0x188u
#define HAM_HANDLE_TAG 0x484D0000u

#define HAM_CONN_SERVER 1u
#define HAM_CONN_EXT_EXEC 2u

#define HAM_ACT_CREATED 1u
#define HAM_ACT_STARTED 2u
#define HAM_ACT_TERMINATED 3u

#ifndef STATUS_DUPLICATE_OBJECTID
#define STATUS_DUPLICATE_OBJECTID ((NTSTATUS)0xC000022AL)
#endif

typedef struct HAM_ACTIVITY_PROPS {
  ULONG Flags;
  ULONG ActivityClass;
  GUID ActivityId;
  GUID SubType;
  BYTE Reserved[HAM_PROPS_SIZE - 40];
} HAM_ACTIVITY_PROPS;

typedef struct HAM_CONN_SLOT {
  BOOLEAN Active;
  ULONG Generation;
  ULONG Kind;
  PVOID Callbacks;
  ULONG TerminateReason;
  ULONG QuiesceRemainingMs;
} HAM_CONN_SLOT;

typedef struct HAM_ACTIVITY_SLOT {
  BOOLEAN Active;
  UINT64 ActivityId;
  ULONG ConnIndex;
  ULONG ConnGen;
  DWORD ProcessId;
  PVOID Context;
  ULONG State;
  HAM_ACTIVITY_PROPS Props;
} HAM_ACTIVITY_SLOT;

typedef struct HAM_DEP_SLOT {
  BOOLEAN Active;
  ULONG ConnIndex;
  ULONG ConnGen;
  UINT64 HostId;
  UINT64 DepHostId;
  ULONG Flags;
} HAM_DEP_SLOT;

static SRWLOCK g_ham_lock = SRWLOCK_INIT;
static HAM_CONN_SLOT g_conns[HAM_MAX_CONNS];
static HAM_ACTIVITY_SLOT g_acts[HAM_MAX_ACTIVITIES];
static HAM_DEP_SLOT g_deps[HAM_MAX_DEPS];
static UINT64 g_next_act_id = 1u;
static volatile LONG g_last_term_reason = 0;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static HANDLE encode_conn_handle(ULONG idx, ULONG gen)
{
  ULONG_PTR val = (ULONG_PTR)(HAM_HANDLE_TAG | ((gen & 0xFFu) << 8) | idx);
  return (HANDLE)val;
}

static BOOLEAN decode_conn_handle(HANDLE h, ULONG *idx_out, ULONG *gen_out)
{
  ULONG_PTR raw = (ULONG_PTR)h;
  if (!raw || (raw & ~((ULONG_PTR)0xFFFFFFFFu)) != 0) {
    return FALSE;
  }

  ULONG v = (ULONG)raw;
  if ((v & 0xFFFF0000u) != HAM_HANDLE_TAG) {
    return FALSE;
  }

  ULONG idx = v & 0xFFu;
  ULONG gen = (v >> 8) & 0xFFu;
  if (idx >= HAM_MAX_CONNS) {
    return FALSE;
  }

  *idx_out = idx;
  *gen_out = gen;
  return TRUE;
}

static HAM_CONN_SLOT *find_conn_locked(HANDLE h, ULONG *idx_out)
{
  ULONG idx = 0;
  ULONG gen = 0;
  if (!decode_conn_handle(h, &idx, &gen)) {
    return nullptr;
  }

  HAM_CONN_SLOT *slot = &g_conns[idx];
  if (!slot->Active || (slot->Generation & 0xFFu) != gen) {
    return nullptr;
  }

  if (idx_out) {
    *idx_out = idx;
  }

  return slot;
}

static NTSTATUS open_conn(ULONG kind, PVOID callbacks, HANDLE *conn_out)
{
  if (!conn_out) {
    return STATUS_INVALID_PARAMETER;
  }

  *conn_out = nullptr;
  AcquireSRWLockExclusive(&g_ham_lock);

  ULONG found = HAM_MAX_CONNS;
  for (ULONG i = 0; i < HAM_MAX_CONNS; i++) {
    if (!g_conns[i].Active) {
      found = i;
      break;
    }
  }

  if (found == HAM_MAX_CONNS) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  HAM_CONN_SLOT *slot = &g_conns[found];
  slot->Generation++;
  if ((slot->Generation & 0xFFu) == 0) {
    slot->Generation++;
  }

  slot->Active = TRUE;
  slot->Kind = kind;
  slot->Callbacks = callbacks;
  slot->TerminateReason = 0;
  slot->QuiesceRemainingMs = 5000u;

  HANDLE h = encode_conn_handle(found, slot->Generation);
  ReleaseSRWLockExclusive(&g_ham_lock);

  *conn_out = h;
  return STATUS_SUCCESS;
}

static NTSTATUS close_conn(HANDLE conn, ULONG expected_kind)
{
  AcquireSRWLockExclusive(&g_ham_lock);
  ULONG idx = 0;
  HAM_CONN_SLOT *slot = find_conn_locked(conn, &idx);
  if (!slot || (expected_kind && slot->Kind != expected_kind)) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  ULONG gen = slot->Generation;
  slot->Active = FALSE;
  slot->Callbacks = nullptr;

  for (ULONG i = 0; i < HAM_MAX_ACTIVITIES; i++) {
    if (g_acts[i].Active &&
        g_acts[i].ConnIndex == idx &&
        g_acts[i].ConnGen == gen) {
      g_acts[i].Active = FALSE;
    }
  }

  for (ULONG i = 0; i < HAM_MAX_DEPS; i++) {
    if (g_deps[i].Active &&
        g_deps[i].ConnIndex == idx &&
        g_deps[i].ConnGen == gen) {
      g_deps[i].Active = FALSE;
    }
  }

  ReleaseSRWLockExclusive(&g_ham_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamConnectToServer(
  PVOID callbacks,
  HANDLE *conn_out
) {
  return open_conn(HAM_CONN_SERVER, callbacks, conn_out);
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamDisconnectFromServer(HANDLE conn)
{
  return close_conn(conn, HAM_CONN_SERVER);
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamConnectForExtendedExecution(
  PVOID callbacks,
  HANDLE *conn_out
) {
  return open_conn(HAM_CONN_EXT_EXEC, callbacks, conn_out);
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamDisconnectForExtendedExecution(HANDLE conn)
{
  return close_conn(conn, HAM_CONN_EXT_EXEC);
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamPopulateActivityProperties(
  const GUID *id,
  const GUID *subtype,
  PVOID props_out
) {
  if (!props_out) {
    return STATUS_INVALID_PARAMETER;
  }

  HAM_ACTIVITY_PROPS *p = (HAM_ACTIVITY_PROPS *)props_out;
  memset(p, 0, sizeof(*p));
  p->Flags = 1u;
  p->ActivityClass = 0u;
  if (id) {
    p->ActivityId = *id;
  }

  if (subtype) {
    p->SubType = *subtype;
  }

  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamPopulateActivityPropertiesByClass(
  const GUID *id,
  const GUID *subtype,
  ULONG activity_class,
  PVOID props_out
) {
  NTSTATUS st = HamPopulateActivityProperties(id, subtype, props_out);
  if (NT_SUCCESS(st)) {
    HAM_ACTIVITY_PROPS *p = (HAM_ACTIVITY_PROPS *)props_out;
    p->ActivityClass = activity_class;
  }

  return st;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamCreateActivityForProcess(
  HANDLE conn,
  PVOID context,
  HANDLE process,
  PVOID props,
  UINT64 *activity_id_out
) {
  if (!activity_id_out) {
    return STATUS_INVALID_PARAMETER;
  }

  *activity_id_out = 0;
  DWORD pid = process ? GetProcessId(process) : GetCurrentProcessId();

  AcquireSRWLockExclusive(&g_ham_lock);
  ULONG idx = 0;
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, &idx);
  if (!cslot) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  ULONG free_idx = HAM_MAX_ACTIVITIES;
  for (ULONG i = 0; i < HAM_MAX_ACTIVITIES; i++) {
    if (!g_acts[i].Active) {
      free_idx = i;
      break;
    }
  }

  if (free_idx == HAM_MAX_ACTIVITIES) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  HAM_ACTIVITY_SLOT *aslot = &g_acts[free_idx];
  memset(aslot, 0, sizeof(*aslot));
  aslot->Active = TRUE;
  aslot->ActivityId = g_next_act_id++;
  aslot->ConnIndex = idx;
  aslot->ConnGen = cslot->Generation;
  aslot->ProcessId = pid;
  aslot->Context = context;
  aslot->State = HAM_ACT_CREATED;
  if (props) {
    memcpy(&aslot->Props, props, sizeof(aslot->Props));
  }

  UINT64 id = aslot->ActivityId;
  ReleaseSRWLockExclusive(&g_ham_lock);

  *activity_id_out = id;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamStartActivityAsync(
  HANDLE conn,
  UINT64 activity_id,
  PVOID completion_cb,
  PVOID completion_ctx
) {
  (void)completion_cb;
  (void)completion_ctx;

  if (!activity_id) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_ham_lock);
  ULONG idx = 0;
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, &idx);
  if (!cslot) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  for (ULONG i = 0; i < HAM_MAX_ACTIVITIES; i++) {
    if (g_acts[i].Active &&
        g_acts[i].ConnIndex == idx &&
        g_acts[i].ConnGen == cslot->Generation &&
        g_acts[i].ActivityId == activity_id) {
      g_acts[i].State = HAM_ACT_STARTED;
      ReleaseSRWLockExclusive(&g_ham_lock);
      return STATUS_SUCCESS;
    }
  }

  ReleaseSRWLockExclusive(&g_ham_lock);
  return STATUS_NOT_FOUND;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamCloseActivity(
  HANDLE conn,
  UINT64 activity_id
) {
  if (!activity_id) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_ham_lock);
  ULONG idx = 0;
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, &idx);
  if (!cslot) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  for (ULONG i = 0; i < HAM_MAX_ACTIVITIES; i++) {
    if (g_acts[i].Active &&
        g_acts[i].ConnIndex == idx &&
        g_acts[i].ConnGen == cslot->Generation &&
        g_acts[i].ActivityId == activity_id) {
      g_acts[i].Active = FALSE;
      ReleaseSRWLockExclusive(&g_ham_lock);
      return STATUS_SUCCESS;
    }
  }

  ReleaseSRWLockExclusive(&g_ham_lock);
  return STATUS_NOT_FOUND;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamAddHostDependency(
  HANDLE conn,
  UINT64 host_id,
  UINT64 dep_host_id,
  PVOID props
) {
  AcquireSRWLockExclusive(&g_ham_lock);
  ULONG idx = 0;
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, &idx);
  if (!cslot) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  ULONG free_idx = HAM_MAX_DEPS;
  for (ULONG i = 0; i < HAM_MAX_DEPS; i++) {
    if (g_deps[i].Active) {
      if (g_deps[i].ConnIndex == idx &&
          g_deps[i].ConnGen == cslot->Generation &&
          g_deps[i].HostId == host_id &&
          g_deps[i].DepHostId == dep_host_id) {
        ReleaseSRWLockExclusive(&g_ham_lock);
        return STATUS_DUPLICATE_OBJECTID;
      }
    }
    else if (free_idx == HAM_MAX_DEPS) {
      free_idx = i;
    }
  }

  if (free_idx == HAM_MAX_DEPS) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  g_deps[free_idx].Active = TRUE;
  g_deps[free_idx].ConnIndex = idx;
  g_deps[free_idx].ConnGen = cslot->Generation;
  g_deps[free_idx].HostId = host_id;
  g_deps[free_idx].DepHostId = dep_host_id;
  g_deps[free_idx].Flags = props ? *(const ULONG *)props : 0u;

  ReleaseSRWLockExclusive(&g_ham_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamTerminateActivityHost(
  HANDLE conn,
  UINT64 host_id,
  ULONG flags,
  ULONG reason
) {
  (void)flags;

  AcquireSRWLockExclusive(&g_ham_lock);
  ULONG idx = 0;
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, &idx);
  if (!cslot) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  cslot->TerminateReason = reason;
  for (ULONG i = 0; i < HAM_MAX_ACTIVITIES; i++) {
    if (g_acts[i].Active &&
        g_acts[i].ConnIndex == idx &&
        g_acts[i].ConnGen == cslot->Generation &&
        (host_id == 0 || g_acts[i].ActivityId == host_id)) {
      g_acts[i].State = HAM_ACT_TERMINATED;
    }
  }

  ReleaseSRWLockExclusive(&g_ham_lock);
  InterlockedExchange(&g_last_term_reason, (LONG)reason);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamTerminateSelfEx(HANDLE conn, ULONG reason)
{
  AcquireSRWLockExclusive(&g_ham_lock);
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, nullptr);
  if (!cslot) {
    ReleaseSRWLockExclusive(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  cslot->TerminateReason = reason;
  cslot->QuiesceRemainingMs = 0;
  ReleaseSRWLockExclusive(&g_ham_lock);

  InterlockedExchange(&g_last_term_reason, (LONG)reason);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamTerminateSelf(HANDLE conn)
{
  return HamTerminateSelfEx(conn, 0u);
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamQueryCallerTerminateReason(ULONG *reason_out)
{
  if (!reason_out) {
    return STATUS_INVALID_PARAMETER;
  }

  *reason_out = (ULONG)InterlockedCompareExchange(&g_last_term_reason, 0, 0);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI HamTryEstimateRemainingQuiesceTime(
  HANDLE conn,
  ULONG *remaining_ms_out
) {
  if (!remaining_ms_out) {
    return STATUS_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_ham_lock);
  HAM_CONN_SLOT *cslot = find_conn_locked(conn, nullptr);
  if (!cslot) {
    ReleaseSRWLockShared(&g_ham_lock);
    return STATUS_INVALID_HANDLE;
  }

  *remaining_ms_out = cslot->QuiesceRemainingMs;
  ReleaseSRWLockShared(&g_ham_lock);
  return STATUS_SUCCESS;
}
