#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define ADT_CATEGORY_COUNT 9
#define ADT_SUBCATEGORY_COUNT 59
#define ADT_MAX_PER_USER 64
#define ADT_RING_CAP 128

typedef struct ADT_PER_USER_ENTRY {
  BOOL Used;
  LUID LogonId;
  BYTE Sid[68];
  DWORD SidLen;
  DWORD Flags[ADT_SUBCATEGORY_COUNT];
} ADT_PER_USER_ENTRY;

typedef struct ADT_LOG_RECORD {
  ULONG Sequence;
  ULONG Category;
  ULONG EventTag;
  FILETIME Timestamp;
  ULONG_PTR Arg1;
  ULONG_PTR Arg2;
  ULONG_PTR Arg3;
  ULONG_PTR Arg4;
} ADT_LOG_RECORD;

static RTL_CRITICAL_SECTION g_adt_lock = RTL_CRITICAL_SECTION_INIT;
static BOOLEAN g_adt_initialized;
static volatile LONG g_adt_crash_on_fail;
static ULONG g_adt_categories[ADT_CATEGORY_COUNT];
static ULONG g_adt_subcategories[ADT_SUBCATEGORY_COUNT];
static ADT_PER_USER_ENTRY g_per_user[ADT_MAX_PER_USER];
static ADT_LOG_RECORD g_adt_ring[ADT_RING_CAP];
static ULONG g_adt_seq;
static PVOID g_global_sacl;
static volatile LONG g_global_sacl_size;
static volatile LONG g_sam_policy_hash;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;
  if (reason == DLL_PROCESS_DETACH && g_global_sacl) {
    HeapFree(GetProcessHeap(), 0, g_global_sacl);
    g_global_sacl = nullptr;
    InterlockedExchange(&g_global_sacl_size, 0);
  }

  return TRUE;
}

static void init_default_policy_locked(void)
{
  memset(g_adt_categories, 0, sizeof(g_adt_categories));
  memset(g_adt_subcategories, 0, sizeof(g_adt_subcategories));
  g_adt_categories[1] = 1;
  g_adt_categories[6] = 1;
  g_adt_categories[7] = 1;
  g_adt_initialized = TRUE;
}

static NTSTATUS record_audit_event(
  ULONG category,
  ULONG event_tag,
  ULONG_PTR a1,
  ULONG_PTR a2,
  ULONG_PTR a3,
  ULONG_PTR a4
) {
  RtlEnterCriticalSection(&g_adt_lock);
  if (!g_adt_initialized) {
    init_default_policy_locked();
  }

  ULONG cat = category < ADT_CATEGORY_COUNT ? category : 0;
  if (g_adt_categories[cat] != 0 || event_tag != 0) {
    ULONG idx = g_adt_seq % ADT_RING_CAP;
    ADT_LOG_RECORD *rec = &g_adt_ring[idx];
    rec->Sequence = ++g_adt_seq;
    rec->Category = cat;
    rec->EventTag = event_tag;
    GetSystemTimeAsFileTime(&rec->Timestamp);
    rec->Arg1 = a1;
    rec->Arg2 = a2;
    rec->Arg3 = a3;
    rec->Arg4 = a4;
  }
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtInitialize(void)
{
  RtlEnterCriticalSection(&g_adt_lock);
  if (!g_adt_initialized) {
    init_default_policy_locked();
  }
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtInitializeCrashOnAuditFail(void)
{
  HKEY key = nullptr;
  DWORD val = 0, cb = sizeof(val);
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\Lsa",
        0, KEY_READ, &key
      ) == ERROR_SUCCESS) {
    RegQueryValueExW(
      key, L"CrashOnAuditFail", nullptr, nullptr, (BYTE *)&val, &cb
    );
    RegCloseKey(key);
  }

  InterlockedExchange(&g_adt_crash_on_fail, (LONG)val);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtCreateDefaultPolicy(
  PVOID *policy_out, PULONG size_out
) {
  if (!policy_out) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG bytes = ADT_CATEGORY_COUNT * sizeof(ULONG);
  ULONG *buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
  if (!buf) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  if (!g_adt_initialized) {
    init_default_policy_locked();
  }

  memcpy(buf, g_adt_categories, bytes);
  RtlLeaveCriticalSection(&g_adt_lock);

  *policy_out = buf;
  if (size_out) {
    *size_out = bytes;
  }

  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtQueryAuditPolicy(
  PVOID policy_out, PULONG size_inout
) {
  if (!size_inout) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG need = ADT_CATEGORY_COUNT * sizeof(ULONG);
  if (!policy_out || *size_inout < need) {
    *size_inout = need;
    return STATUS_BUFFER_TOO_SMALL;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  if (!g_adt_initialized) {
    init_default_policy_locked();
  }

  memcpy(policy_out, g_adt_categories, need);
  RtlLeaveCriticalSection(&g_adt_lock);
  *size_inout = need;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtSetAuditPolicy(
  const void *policy_in, ULONG size
) {
  if (!policy_in || size < sizeof(ULONG)) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG count = size / sizeof(ULONG);
  if (count > ADT_CATEGORY_COUNT) {
    count = ADT_CATEGORY_COUNT;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  if (!g_adt_initialized) {
    init_default_policy_locked();
  }

  memcpy(g_adt_categories, policy_in, count * sizeof(ULONG));
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtApplyGlobalSaclUpdate(
  PVOID sacl, ULONG size
) {
  RtlEnterCriticalSection(&g_adt_lock);
  if (g_global_sacl) {
    HeapFree(GetProcessHeap(), 0, g_global_sacl);
    g_global_sacl = nullptr;
    InterlockedExchange(&g_global_sacl_size, 0);
  }

  if (sacl && size) {
    g_global_sacl = HeapAlloc(GetProcessHeap(), 0, size);
    if (!g_global_sacl) {
      RtlLeaveCriticalSection(&g_adt_lock);
      return STATUS_INSUFFICIENT_RESOURCES;
    }

    memcpy(g_global_sacl, sacl, size);
    InterlockedExchange(&g_global_sacl_size, (LONG)size);
  }
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtApplyOldPublicPolicyOnStorage(
  const void *policy, ULONG size
) {
  return policy ? LsapAdtSetAuditPolicy(policy, size) : STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtApplySystemPolicyUpdates(
  const void *updates, ULONG count
) {
  if (!updates || !count) {
    return STATUS_SUCCESS;
  }

  const ULONG *vals = updates;
  ULONG limit = count < ADT_SUBCATEGORY_COUNT ? count : ADT_SUBCATEGORY_COUNT;
  RtlEnterCriticalSection(&g_adt_lock);
  if (!g_adt_initialized) {
    init_default_policy_locked();
  }

  for (ULONG i = 0; i < limit; i++) {
    g_adt_subcategories[i] = vals[i];
  }
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtConvertAuditPolicyToCurrentFormat(
  const void *old_pol, ULONG old_sz, PVOID *new_pol, PULONG new_sz
) {
  if (!old_pol || !new_pol) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG sz = old_sz ? old_sz : ADT_CATEGORY_COUNT * sizeof(ULONG);
  PVOID copy = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sz);
  if (!copy) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  if (old_sz) {
    memcpy(copy, old_pol, old_sz);
  }

  *new_pol = copy;
  if (new_sz) {
    *new_sz = sz;
  }

  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI
LsapAdtConvertSystemPolicyFromStorageToOldPublicFormat(
  const void *storage, ULONG storage_sz, PVOID *old_pol, PULONG old_sz
) {
  return LsapAdtConvertAuditPolicyToCurrentFormat(
    storage, storage_sz, old_pol, old_sz
  );
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtMergeAuditPolicyOptions(
  const void *a, const void *b, PVOID out, ULONG size
) {
  if (!out || !size) {
    return STATUS_INVALID_PARAMETER;
  }

  BYTE *dst = out;
  const BYTE *pa = a;
  const BYTE *pb = b;
  for (ULONG i = 0; i < size; i++) {
    BYTE va = pa ? pa[i] : 0;
    BYTE vb = pb ? pb[i] : 0;
    dst[i] = (BYTE)(va | vb);
  }

  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapUpdateSamAuditPolicy(
  const void *policy, ULONG size
) {
  ULONG h = 2166136261u;
  const BYTE *p = policy;
  for (ULONG i = 0; p && i < size; i++) {
    h ^= p[i];
    h *= 16777619u;
  }

  InterlockedExchange(&g_sam_policy_hash, (LONG)h);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT BOOLEAN WINAPI LsapAdtAuditingEnabledBySubCategory(
  ULONG subcat, ULONG event_type
) {
  if (subcat >= ADT_SUBCATEGORY_COUNT) {
    return FALSE;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  ULONG flags = g_adt_subcategories[subcat];
  RtlLeaveCriticalSection(&g_adt_lock);
  return (flags & event_type) != 0;
}

DECLSPEC_EXPORT BOOLEAN WINAPI LsapAdtAuditingEnabledHintByCategory(
  ULONG cat, ULONG event_type
) {
  if (cat >= ADT_CATEGORY_COUNT) {
    return FALSE;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  ULONG flags = g_adt_categories[cat];
  RtlLeaveCriticalSection(&g_adt_lock);
  return (flags & event_type) != 0;
}

DECLSPEC_EXPORT BOOLEAN WINAPI LsapAdtAuditingEnabledHint(
  ULONG cat, ULONG event_type
) {
  return LsapAdtAuditingEnabledHintByCategory(cat, event_type);
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtAuditingEnabledByLogonId(
  ULONG cat, PLUID logon_id, ULONG event_type, PBOOLEAN enabled
) {
  (void)logon_id;
  if (!enabled) {
    return STATUS_INVALID_PARAMETER;
  }

  *enabled = LsapAdtAuditingEnabledHintByCategory(cat, event_type);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtAuditingEnabledBySid(
  ULONG cat, PSID sid, ULONG event_type, PBOOLEAN enabled
) {
  (void)sid;
  if (!enabled) {
    return STATUS_INVALID_PARAMETER;
  }

  *enabled = LsapAdtAuditingEnabledHintByCategory(cat, event_type);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT ULONG WINAPI LsapAdtLogonHoursSize(const void *logon_hours)
{
  if (!logon_hours) {
    return 0;
  }

  USHORT units = *(const USHORT *)logon_hours;
  return (ULONG)((units + 7u) / 8u);
}

DECLSPEC_EXPORT ULONG WINAPI LsapStringListSize(
  const UNICODE_STRING *list, ULONG count
) {
  if (!list || !count) {
    return 0;
  }

  ULONG total = 0;
  for (ULONG i = 0; i < count; i++) {
    total += list[i].Length + sizeof(WCHAR);
  }

  return total;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtInitParametersArrayWorker(
  PVOID params, ULONG category_id, ULONG audit_id, USHORT type,
  ULONG count, PVOID args
) {
  (void)args;
  if (!params) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG *hdr = params;
  hdr[0] = category_id;
  hdr[1] = audit_id;
  hdr[2] = type;
  hdr[3] = count;
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtInitParametersArray(
  PVOID params, ULONG category_id, ULONG audit_id, USHORT type,
  ULONG count, PVOID args
) {
  return LsapAdtInitParametersArrayWorker(
    params, category_id, audit_id, type, count, args
  );
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapGetImageNameFromProcessId(
  HANDLE process_id, PUNICODE_STRING image_name
) {
  if (!image_name) {
    return STATUS_INVALID_PARAMETER;
  }

  image_name->Length = 0;
  image_name->MaximumLength = 0;
  image_name->Buffer = nullptr;

  DWORD pid = (DWORD)(ULONG_PTR)process_id;
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) {
    return STATUS_NOT_FOUND;
  }

  WCHAR buf[MAX_PATH];
  DWORD chars = MAX_PATH;
  BOOL ok = QueryFullProcessImageNameW(proc, 0, buf, &chars);
  CloseHandle(proc);
  if (!ok || !chars) {
    return STATUS_UNSUCCESSFUL;
  }

  USHORT bytes = (USHORT)(chars * sizeof(WCHAR));
  PWSTR copy = HeapAlloc(GetProcessHeap(), 0, bytes + sizeof(WCHAR));
  if (!copy) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memcpy(copy, buf, bytes);
  copy[chars] = 0;
  image_name->Buffer = copy;
  image_name->Length = bytes;
  image_name->MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtInitializePerUserAuditingAndSD(void)
{
  RtlEnterCriticalSection(&g_adt_lock);
  memset(g_per_user, 0, sizeof(g_per_user));
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtEnumeratePerUserAuditing(
  PVOID *sids_out, PULONG count_out
) {
  if (!count_out) {
    return STATUS_INVALID_PARAMETER;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  ULONG n = 0;
  for (ULONG i = 0; i < ADT_MAX_PER_USER; i++) {
    if (g_per_user[i].Used) {
      n++;
    }
  }
  RtlLeaveCriticalSection(&g_adt_lock);

  *count_out = n;
  if (sids_out) {
    *sids_out = nullptr;
  }

  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtLogonPerUserAuditing(
  PSID sid, PLUID logon_id
) {
  if (!sid || !logon_id) {
    return STATUS_INVALID_PARAMETER;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  for (ULONG i = 0; i < ADT_MAX_PER_USER; i++) {
    if (!g_per_user[i].Used) {
      g_per_user[i].Used = TRUE;
      g_per_user[i].LogonId = *logon_id;
      break;
    }
  }
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtLogoffPerUserAuditing(PLUID logon_id)
{
  if (!logon_id) {
    return STATUS_INVALID_PARAMETER;
  }

  RtlEnterCriticalSection(&g_adt_lock);
  for (ULONG i = 0; i < ADT_MAX_PER_USER; i++) {
    if (g_per_user[i].Used &&
        g_per_user[i].LogonId.LowPart == logon_id->LowPart &&
        g_per_user[i].LogonId.HighPart == logon_id->HighPart) {
      g_per_user[i].Used = FALSE;
      break;
    }
  }
  RtlLeaveCriticalSection(&g_adt_lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtWriteLogEx(PVOID params, ULONG flags)
{
  if (!params) {
    return STATUS_INVALID_PARAMETER;
  }

  const ULONG *hdr = params;
  return record_audit_event(hdr[0], hdr[1], (ULONG_PTR)params, flags, 0, 0);
}

DECLSPEC_EXPORT NTSTATUS WINAPI LsapAdtWriteLogWrkr(PVOID params)
{
  return LsapAdtWriteLogEx(params, 0);
}

#define ADT_EVENT_FN(name, cat, tag) \
  DECLSPEC_EXPORT NTSTATUS WINAPI name( \
    ULONG_PTR a1, ULONG_PTR a2, ULONG_PTR a3, ULONG_PTR a4 \
  ) { \
    return record_audit_event((cat), (tag), a1, a2, a3, a4); \
  }

ADT_EVENT_FN(LsapAdtAuditPackageLoad, 0, 0x1201u)
ADT_EVENT_FN(LsapAdtGenerateDomainPolicyChangeAuditEvent, 6, 0x1202u)
ADT_EVENT_FN(LsapAdtGenerateLsaAuditEvent, 0, 0x1203u)
ADT_EVENT_FN(LsapAdtGenerateLsaAuditSystemAccessChange, 6, 0x1204u)
ADT_EVENT_FN(LsapAdtGenerateObjectOperationAuditEvent, 2, 0x1205u)
ADT_EVENT_FN(LsapAdtAuditCredentialsBackupRestore, 1, 0x1206u)
ADT_EVENT_FN(LsapAdtAuditCredentialsRead, 1, 0x1207u)
ADT_EVENT_FN(LsapAdtAuditLocalSystemAccessChange, 6, 0x1208u)
ADT_EVENT_FN(LsapAdtAuditLogoff, 1, 0x1209u)
ADT_EVENT_FN(LsapAdtAuditLogon, 1, 0x120Au)
ADT_EVENT_FN(LsapAdtAuditLogonProcessRegistration, 0, 0x120Bu)
ADT_EVENT_FN(LsapAdtAuditSidFiltration, 1, 0x120Cu)
ADT_EVENT_FN(LsapAdtAuditSpecialPrivileges, 3, 0x120Du)
ADT_EVENT_FN(LsapAdtGenerateSpecialGroupsLogonAudit, 1, 0x120Eu)
ADT_EVENT_FN(LsapAuditLogonHelper, 1, 0x120Fu)
ADT_EVENT_FN(LsapReportClaimsAtLogonEvent, 1, 0x1210u)
ADT_EVENT_FN(LsapReportGroupsAtLogonEvent, 1, 0x1211u)

ADT_EVENT_FN(LsapAdtOrd1, 0, 1u)
ADT_EVENT_FN(LsapAdtOrd2, 0, 2u)
ADT_EVENT_FN(LsapAdtOrd3, 0, 3u)
ADT_EVENT_FN(LsapAdtOrd4, 0, 4u)
ADT_EVENT_FN(LsapAdtOrd5, 0, 5u)
ADT_EVENT_FN(LsapAdtOrd6, 0, 6u)
ADT_EVENT_FN(LsapAdtOrd7, 0, 7u)
ADT_EVENT_FN(LsapAdtOrd8, 0, 8u)
ADT_EVENT_FN(LsapAdtOrd9, 0, 9u)
ADT_EVENT_FN(LsapAdtOrd10, 0, 10u)
ADT_EVENT_FN(LsapAdtOrd11, 0, 11u)
ADT_EVENT_FN(LsapAdtOrd12, 0, 12u)
ADT_EVENT_FN(LsapAdtOrd13, 0, 13u)
ADT_EVENT_FN(LsapAdtOrd14, 0, 14u)
ADT_EVENT_FN(LsapAdtOrd15, 0, 15u)
ADT_EVENT_FN(LsapAdtOrd16, 0, 16u)
ADT_EVENT_FN(LsapAdtOrd17, 0, 17u)
ADT_EVENT_FN(LsapAdtOrd18, 0, 18u)
ADT_EVENT_FN(LsapAdtOrd19, 0, 19u)
ADT_EVENT_FN(LsapAdtOrd20, 0, 20u)
ADT_EVENT_FN(LsapAdtOrd21, 0, 21u)
ADT_EVENT_FN(LsapAdtOrd22, 0, 22u)
ADT_EVENT_FN(LsapAdtOrd23, 0, 23u)
ADT_EVENT_FN(LsapAdtOrd24, 0, 24u)
