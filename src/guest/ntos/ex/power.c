#include "ntos.h"
#include "../se/se.h"

#define SYSTEM_POWER_CAPABILITIES_LEVEL 4
#define SYSTEM_BATTERY_STATE_LEVEL 5
#define LAST_WAKE_TIME_LEVEL 14
#define LAST_SLEEP_TIME_LEVEL 15
#define SYSTEM_EXECUTION_STATE_LEVEL 16
#define POWER_REQUEST_CREATE 43
#define POWER_REQUEST_ACTION 44
#define POWER_INFORMATION_INTERNAL 87
#define POWER_INTERNAL_S0_LOW_POWER_IDLE_INFO 1
#define POWER_INTERNAL_QUERY_POWER_ACTION 37
#define POWER_INTERNAL_THERMAL_INFO 64
#define POWER_INTERNAL_TELEMETRY 65
#define POWER_INTERNAL_SET_BACKLIGHT 66
#define POWER_REQUEST_KINDS 9 /* POWER_REQUEST_TYPE_INTERNAL up to the full screen video one. */
#define POWER_REQUEST_INVALID_KINDS ((1u << 6) | (1u << 7)) /* PowerRequestInternalInvalid and Unknown. */
#define SHUTDOWN_PRIVILEGE 19

typedef struct POWER_REQUEST {
    LONG Counts[POWER_REQUEST_KINDS];
} POWER_REQUEST;

/* what kernelbase passes for an action: the request, the kind, set or clear, and a process for an execution one. */
typedef struct POWER_REQUEST_ACTION_INPUT {
    HANDLE Request;
    ULONG Kind;
    BOOLEAN Set;
    HANDLE Process;
} POWER_REQUEST_ACTION_INPUT;

static POBJECT_TYPE g_power_request_type;
static KSPIN_LOCK g_power_lock;
static LONG g_power_totals[POWER_REQUEST_KINDS];

void ExpInitializePower(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = 0x1F0000;
    init.DeleteProcedure = PopClosePowerRequest;
    ObSetGenericMapping(&init, 0x20000, 0x20000, 0x20000, 0x1F0000);
    g_power_request_type = ObCreateObjectType(L"PowerRequest", &init);
    KeInitializeSpinLock(&g_power_lock);
}

static NTSTATUS create_request(PVOID input, ULONG input_length, PVOID output, ULONG output_length)
{
    if (!input || !input_length || output_length != sizeof(HANDLE) || !output)
        return STATUS_INVALID_PARAMETER;
    PVOID object;
    NTSTATUS status = ObCreateObject(g_power_request_type, nullptr, KeGetPreviousMode(), sizeof(POWER_REQUEST),
                                     &object);
    if (!NT_SUCCESS(status))
        return status;
    memset(object, 0, sizeof(POWER_REQUEST));
    HANDLE h;
    status = ObInsertObjectNamed(object, nullptr, 0, KeGetPreviousMode(), &h);
    if (!NT_SUCCESS(status))
        return status;
    status = KeGetPreviousMode() == UserMode ? KiCopyToUser(output, &h, sizeof(h))
                                             : (memcpy(output, &h, sizeof(h)), STATUS_SUCCESS);
    if (!NT_SUCCESS(status))
        ObCloseHandle(h, KeGetPreviousMode());
    return status;
}

static NTSTATUS request_action(PVOID input, ULONG input_length)
{
    POWER_REQUEST_ACTION_INPUT a;
    if (!input || input_length < sizeof(a))
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KeGetPreviousMode() == UserMode ? KiCopyFromUser(&a, input, sizeof(a))
                                                      : (memcpy(&a, input, sizeof(a)), STATUS_SUCCESS);
    if (!NT_SUCCESS(status))
        return status;
    POWER_REQUEST *r;
    status = ObReferenceObjectByHandle(a.Request, 0, g_power_request_type, KeGetPreviousMode(), (PVOID *)&r,
                                       nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (a.Kind >= POWER_REQUEST_KINDS || (POWER_REQUEST_INVALID_KINDS & (1u << a.Kind))) {
        ObDereferenceObject(r);
        return STATUS_NOT_SUPPORTED;
    }
    status = PopChangePowerRequest(r, a.Kind, a.Set);
    ObDereferenceObject(r);
    return status;
}

/* a kind set once more, or cleared when it is not set, which is not supported. */
NTSTATUS PopChangePowerRequest(PVOID request, ULONG kind, BOOLEAN set)
{
    POWER_REQUEST *r = request;
    NTSTATUS status = STATUS_SUCCESS;
    KIRQL irql;
    KeAcquireSpinLock(&g_power_lock, &irql);
    if (set && r->Counts[kind] == -1) {
        status = STATUS_INTEGER_OVERFLOW;
    }
    else if (set) {
        r->Counts[kind]++;
        g_power_totals[kind]++;
    }
    else if (r->Counts[kind]) {
        r->Counts[kind]--;
        if (g_power_totals[kind] > 0)
            g_power_totals[kind]--;
    }
    else {
        status = STATUS_NOT_SUPPORTED;
    }
    KeReleaseSpinLock(&g_power_lock, irql);
    return status;
}

/* the PowerRequest of a driver, an object no handle names, the kinds of POWER_REQUEST_TYPE all clear. */
NTSTATUS PopCreatePowerRequest(PVOID *request)
{
    PVOID object;
    NTSTATUS status = ObCreateObject(g_power_request_type, nullptr, KernelMode, sizeof(POWER_REQUEST), &object);
    if (!NT_SUCCESS(status))
        return status;
    memset(object, 0, sizeof(POWER_REQUEST));
    *request = object;
    return STATUS_SUCCESS;
}

/* what a closed request held goes with it. */
void PopClosePowerRequest(PVOID request)
{
    POWER_REQUEST *r = request;
    KIRQL irql;
    KeAcquireSpinLock(&g_power_lock, &irql);
    for (ULONG i = 0; i < POWER_REQUEST_KINDS; i++) {
        if (r->Counts[i] > 0) {
            if (g_power_totals[i] >= r->Counts[i])
                g_power_totals[i] -= r->Counts[i];
            else
                g_power_totals[i] = 0;
        }
    }
    memset(r, 0, sizeof(POWER_REQUEST));
    KeReleaseSpinLock(&g_power_lock, irql);
}

static BOOLEAN query_live_power_thermal(MimePowerThermal *out)
{
  ULONG64 pa = MmAllocatePage();
  if (!pa)
    return FALSE;
  MimePowerThermal *buf = HalPhysmap(pa);
  memset(buf, 0, sizeof(*buf));
  ULONG64 written = 0;
  ULONG64 rc = HalHypercall(MIME_HC_POWER_THERMAL, pa, sizeof(*buf),
                            MIME_POWER_OP_QUERY, 0, 0, 0, &written);
  BOOLEAN ok = rc == MIME_HC_STATUS_OK && written >= sizeof(*buf);
  if (ok)
    *out = *buf;
  MmFreePage(pa);
  return ok;
}

static void fill_boot_power_fallback(MimePowerThermal *out)
{
  memset(out, 0, sizeof(*out));
  if (!HalBootInfo)
    return;
  out->ac_online = HalBootInfo->host_ac_online;
  out->battery_present = HalBootInfo->host_battery_present;
  out->battery_charging = HalBootInfo->host_battery_charging;
  out->battery_discharging =
    (out->battery_present && !out->ac_online && !out->battery_charging) ? 1u
                                                                        : 0u;
  out->battery_design_mwh = HalBootInfo->host_battery_design_mwh;
  out->battery_full_mwh = HalBootInfo->host_battery_full_mwh;
  out->battery_now_mwh = HalBootInfo->host_battery_now_mwh;
  out->battery_voltage_mv = HalBootInfo->host_battery_voltage_mv;
  out->battery_rate_mw = HalBootInfo->host_battery_rate_mw;
  out->lid_present = HalBootInfo->host_lid_present;
  out->lid_open = HalBootInfo->host_lid_present ? 1u : 0u;
  out->backlight_present = HalBootInfo->host_backlight_present;
  out->backlight_level = HalBootInfo->host_backlight_level;
  out->backlight_max = HalBootInfo->host_backlight_max;
}

static NTSTATUS power_capabilities(PVOID input, PVOID output,
                                   ULONG output_length)
{
  typedef struct _NT_BATTERY_REPORTING_SCALE {
    ULONG Granularity;
    ULONG Capacity;
  } NT_BATTERY_REPORTING_SCALE;
  typedef struct _NT_SYSTEM_POWER_CAPABILITIES {
    BOOLEAN PowerButtonPresent;
    BOOLEAN SleepButtonPresent;
    BOOLEAN LidPresent;
    BOOLEAN SystemS1;
    BOOLEAN SystemS2;
    BOOLEAN SystemS3;
    BOOLEAN SystemS4;
    BOOLEAN SystemS5;
    BOOLEAN HiberFilePresent;
    BOOLEAN FullWake;
    BOOLEAN VideoDimPresent;
    BOOLEAN ApmPresent;
    BOOLEAN UpsPresent;
    BOOLEAN ThermalControl;
    BOOLEAN ProcessorThrottle;
    UCHAR ProcessorMinThrottle;
    UCHAR ProcessorMaxThrottle;
    BOOLEAN FastSystemS4;
    BOOLEAN Hiberboot;
    BOOLEAN WakeAlarmPresent;
    BOOLEAN AoAc;
    BOOLEAN DiskSpinDown;
    UCHAR HiberFileType;
    BOOLEAN AoAcConnectivitySupported;
    UCHAR Spare3[6];
    BOOLEAN SystemBatteriesPresent;
    BOOLEAN BatteriesAreShortTerm;
    NT_BATTERY_REPORTING_SCALE BatteryScale[3];
    ULONG AcOnLineWake;
    ULONG SoftLidWake;
    ULONG RtcWake;
    ULONG MinDeviceWakeState;
    ULONG DefaultLowLatencyWake;
  } NT_SYSTEM_POWER_CAPABILITIES;
  MIME_STATIC_ASSERT(sizeof(NT_SYSTEM_POWER_CAPABILITIES) == 76u,
                     "SYSTEM_POWER_CAPABILITIES");

  if (input && !SepSinglePrivilegeCheck(SHUTDOWN_PRIVILEGE, KeGetPreviousMode()))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (!output || !output_length)
    return STATUS_INVALID_PARAMETER;
  if (output_length < sizeof(NT_SYSTEM_POWER_CAPABILITIES))
    return STATUS_BUFFER_TOO_SMALL;

  NT_SYSTEM_POWER_CAPABILITIES caps = {};
  caps.PowerButtonPresent = TRUE;
  caps.SystemS5 = TRUE;
  caps.FullWake = TRUE;
  caps.ProcessorMinThrottle = 100;
  caps.ProcessorMaxThrottle = 100;
  MimePowerThermal live = {};
  BOOLEAN have_live = query_live_power_thermal(&live);
  if (!have_live)
    fill_boot_power_fallback(&live);
  if (live.battery_present)
    caps.SystemBatteriesPresent = TRUE;
  if (live.lid_present)
    caps.LidPresent = TRUE;
  if (live.backlight_present)
    caps.VideoDimPresent = TRUE;

  if (KeGetPreviousMode() == UserMode)
    return KiCopyToUser(output, &caps, sizeof(caps));
  memcpy(output, &caps, sizeof(caps));
  return STATUS_SUCCESS;
}

static NTSTATUS battery_state(PVOID input, PVOID output, ULONG output_length)
{
    struct {
        BOOLEAN AcOnLine;
        BOOLEAN BatteryPresent;
        BOOLEAN Charging;
        BOOLEAN Discharging;
        BOOLEAN Spare1[3];
        UCHAR Tag;
        ULONG MaxCapacity;
        ULONG RemainingCapacity;
        ULONG Rate;
        ULONG EstimatedTime;
        ULONG DefaultAlert1;
        ULONG DefaultAlert2;
    } state = {};
    MimePowerThermal live = {};
    if (query_live_power_thermal(&live)) {
      state.AcOnLine = live.ac_online ? TRUE : FALSE;
      state.BatteryPresent = live.battery_present ? TRUE : FALSE;
      if (state.BatteryPresent) {
        state.Charging = live.battery_charging ? TRUE : FALSE;
        state.Discharging = live.battery_discharging
                              ? TRUE
                              : ((!state.AcOnLine && !state.Charging)
                                   ? TRUE
                                   : FALSE);
        state.Tag = 1;
        state.MaxCapacity = live.battery_full_mwh ? live.battery_full_mwh
                                                  : live.battery_design_mwh;
        state.RemainingCapacity = live.battery_now_mwh;
        state.Rate = live.battery_rate_mw;
        state.EstimatedTime =
          (state.Discharging && state.Rate)
            ? (ULONG)((ULONG64)state.RemainingCapacity * 3600ull / state.Rate)
            : 0xFFFFFFFFu;
        state.DefaultAlert1 = state.MaxCapacity / 20;
        state.DefaultAlert2 = state.MaxCapacity / 10;
      }
    }
    else {
      state.AcOnLine = HalBootInfo->host_ac_online ? TRUE : FALSE;
      state.BatteryPresent = HalBootInfo->host_battery_present ? TRUE : FALSE;
      if (state.BatteryPresent) {
        state.Charging = HalBootInfo->host_battery_charging ? TRUE : FALSE;
        state.Discharging = (!state.AcOnLine && !state.Charging) ? TRUE : FALSE;
        state.Tag = 1;
        state.MaxCapacity = HalBootInfo->host_battery_full_mwh
                              ? HalBootInfo->host_battery_full_mwh
                              : HalBootInfo->host_battery_design_mwh;
        state.RemainingCapacity = HalBootInfo->host_battery_now_mwh;
        state.Rate = HalBootInfo->host_battery_rate_mw;
        state.EstimatedTime =
          (state.Discharging && state.Rate)
            ? (ULONG)((ULONG64)state.RemainingCapacity * 3600ull / state.Rate)
            : 0xFFFFFFFFu;
        state.DefaultAlert1 = state.MaxCapacity / 20;
        state.DefaultAlert2 = state.MaxCapacity / 10;
      }
    }
    if (input && !SepSinglePrivilegeCheck(SHUTDOWN_PRIVILEGE, KeGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;
    if (!output || !output_length)
        return STATUS_INVALID_PARAMETER;
    if (output_length < sizeof(state))
        return STATUS_BUFFER_TOO_SMALL;
    if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(output, &state, sizeof(state));
    memcpy(output, &state, sizeof(state));
    return STATUS_SUCCESS;
}

static NTSTATUS last_sleep_wake_time(PVOID input, PVOID output, ULONG output_length)
{
    if (input) {
        if (!SepSinglePrivilegeCheck(SHUTDOWN_PRIVILEGE, KeGetPreviousMode()))
            return STATUS_PRIVILEGE_NOT_HELD;
        return STATUS_INVALID_PARAMETER;
    }
    if (!output || !output_length)
        return STATUS_INVALID_PARAMETER;
    if (output_length < sizeof(ULONG64))
        return STATUS_BUFFER_TOO_SMALL;
    ULONG64 time = 0;
    return KeGetPreviousMode() == UserMode ? KiCopyToUser(output, &time, sizeof(time))
                                           : (memcpy(output, &time, sizeof(time)), STATUS_SUCCESS);
}

#define ES_SYSTEM_REQUIRED_ 0x00000001u
#define ES_DISPLAY_REQUIRED_ 0x00000002u
#define ES_USER_PRESENT_ 0x00000004u
#define ES_AWAYMODE_REQUIRED_ 0x00000040u
#define ES_CONTINUOUS_ 0x80000000u
#define ES_VALID_MASK_ \
  (ES_SYSTEM_REQUIRED_ | ES_DISPLAY_REQUIRED_ | ES_USER_PRESENT_ | \
   ES_AWAYMODE_REQUIRED_ | ES_CONTINUOUS_)

typedef struct _THREAD_EXEC_STATE_ENTRY {
  HANDLE ThreadId;
  ULONG State;
} THREAD_EXEC_STATE_ENTRY;

#define MAX_EXEC_STATE_THREADS 128
static THREAD_EXEC_STATE_ENTRY g_exec_states[MAX_EXEC_STATE_THREADS];

static ULONG thread_exec_state_aggregate_locked(void)
{
  ULONG agg = 0;
  for (ULONG i = 0; i < MAX_EXEC_STATE_THREADS; i++) {
    if (g_exec_states[i].ThreadId)
      agg |= g_exec_states[i].State;
  }
  return agg;
}

static NTSTATUS execution_state(PVOID input, ULONG input_length, PVOID output,
                                ULONG output_length)
{
  if (input && input_length) {
    if (!SepSinglePrivilegeCheck(SHUTDOWN_PRIVILEGE, KeGetPreviousMode()))
      return STATUS_PRIVILEGE_NOT_HELD;
    return STATUS_INVALID_PARAMETER;
  }
  if (!output || !output_length)
    return STATUS_INVALID_PARAMETER;
  if (output_length < sizeof(ULONG))
    return STATUS_BUFFER_TOO_SMALL;
  ULONG state = 0;
  KIRQL irql;
  KeAcquireSpinLock(&g_power_lock, &irql);
  if (g_power_totals[1] > 0 || g_power_totals[3] > 0)
    state |= 0x00000001u;
  if (g_power_totals[0] > 0)
    state |= 0x00000002u;
  state |= thread_exec_state_aggregate_locked();
  KeReleaseSpinLock(&g_power_lock, irql);
  if (KeGetPreviousMode() == UserMode)
    return KiCopyToUser(output, &state, sizeof(state));
  memcpy(output, &state, sizeof(state));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetThreadExecutionState(ULONG new_flags, PULONG previous_flags)
{
  if (new_flags & ~ES_VALID_MASK_)
    return STATUS_INVALID_PARAMETER;
  if (!previous_flags)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !KiIsUserRange(previous_flags, sizeof(ULONG)))
    return STATUS_ACCESS_VIOLATION;

  HANDLE tid = PsGetCurrentThreadId();
  ULONG prev = ES_CONTINUOUS_;

  KIRQL irql;
  KeAcquireSpinLock(&g_power_lock, &irql);
  LONG slot = -1;
  LONG free_slot = -1;
  for (LONG i = 0; i < MAX_EXEC_STATE_THREADS; i++) {
    if (g_exec_states[i].ThreadId == tid) {
      slot = i;
      break;
    }
    if (!g_exec_states[i].ThreadId && free_slot < 0)
      free_slot = i;
  }
  if (slot >= 0)
    prev = g_exec_states[slot].State;

  if (new_flags & ES_CONTINUOUS_) {
    ULONG stored = new_flags & ~ES_USER_PRESENT_;
    if (stored == ES_CONTINUOUS_) {
      if (slot >= 0) {
        g_exec_states[slot].ThreadId = nullptr;
        g_exec_states[slot].State = 0;
      }
    }
    else {
      LONG target = slot >= 0 ? slot : free_slot;
      if (target >= 0) {
        g_exec_states[target].ThreadId = tid;
        g_exec_states[target].State = stored;
      }
    }
  }
  KeReleaseSpinLock(&g_power_lock, irql);

  if (mode == UserMode)
    return KiCopyToUser(previous_flags, &prev, sizeof(prev));
  *previous_flags = prev;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGetDevicePowerState(HANDLE device, PULONG state)
{
  if (!state)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  PFILE_OBJECT file = nullptr;
  NTSTATUS status = ObReferenceHandleFor(device, 0, IoFileObjectTypeObject,
                                         mode, (PVOID *)&file);
  if (!NT_SUCCESS(status))
    return status;
  ObDereferenceObject(file);

  ULONG power_state = 1 /* PowerDeviceD0 */;
  if (mode == UserMode)
    return KiCopyToUser(state, &power_state, sizeof(power_state));
  *state = power_state;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI NtIsSystemResumeAutomatic(void)
{
  return FALSE;
}

NTSTATUS NTAPI NtSetSystemPowerState(ULONG action, ULONG min_state,
                                     ULONG flags)
{
  extern NTSTATUS NTAPI NtInitiatePowerAction(ULONG action, ULONG lightest,
                                              ULONG flags, BOOLEAN async);
  return NtInitiatePowerAction(action, min_state, flags, FALSE);
}

static NTSTATUS power_internal(PVOID input, ULONG input_length, PVOID output, ULONG output_length)
{
    ULONG hdr[2];
    if (!input || input_length < sizeof(hdr))
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KeGetPreviousMode() == UserMode ? KiCopyFromUser(hdr, input, sizeof(hdr))
                                                      : (memcpy(hdr, input, sizeof(hdr)), STATUS_SUCCESS);
    if (!NT_SUCCESS(status))
        return status;
    if (hdr[0] == POWER_INTERNAL_S0_LOW_POWER_IDLE_INFO) {
        if (!output)
            return STATUS_BUFFER_TOO_SMALL;
        return STATUS_NOT_SUPPORTED;
    }
    if (hdr[0] == POWER_INTERNAL_QUERY_POWER_ACTION) {
        if (!output || output_length < sizeof(ULONG))
            return STATUS_BUFFER_TOO_SMALL;
        ULONG action = 0; /* PowerActionNone */
        return KeGetPreviousMode() == UserMode ? KiCopyToUser(output, &action, sizeof(action))
                                               : (memcpy(output, &action, sizeof(action)), STATUS_SUCCESS);
    }
    if (hdr[0] == POWER_INTERNAL_THERMAL_INFO) {
      ULONG thermal[4] = {};
      if (!output || output_length < sizeof(thermal))
        return STATUS_BUFFER_TOO_SMALL;
      MimePowerThermal live = {};
      if (query_live_power_thermal(&live)) {
        ULONG idx = hdr[1];
        if (idx < live.thermal_zone_count && idx < MIME_THERMAL_MAX_ZONES) {
          thermal[0] = live.thermal_zones[idx].valid;
          thermal[1] = live.thermal_zones[idx].temp_dk;
          thermal[2] = live.thermal_zones[idx].crit_dk;
          thermal[3] = live.thermal_zones[idx].passive_dk;
        }
        else if (idx == 0) {
          thermal[0] = live.thermal_valid;
          thermal[1] = live.thermal_temp_dk;
          thermal[2] = live.thermal_crit_dk;
          thermal[3] = live.thermal_passive_dk;
        }
      }
      if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(output, thermal, sizeof(thermal));
      memcpy(output, thermal, sizeof(thermal));
      return STATUS_SUCCESS;
    }
    if (hdr[0] == POWER_INTERNAL_TELEMETRY) {
      if (!output || output_length < sizeof(MimePowerThermal))
        return STATUS_BUFFER_TOO_SMALL;
      MimePowerThermal live = {};
      if (!query_live_power_thermal(&live))
        fill_boot_power_fallback(&live);
      if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(output, &live, sizeof(live));
      memcpy(output, &live, sizeof(live));
      return STATUS_SUCCESS;
    }
    if (hdr[0] == POWER_INTERNAL_SET_BACKLIGHT) {
      ULONG pct = hdr[1] > 100u ? 100u : hdr[1];
      ULONG64 rc = HalHypercall(MIME_HC_POWER_THERMAL, pct, 0,
                                MIME_POWER_OP_SET_BACKLIGHT, 0, 0, 0, nullptr);
      return rc == MIME_HC_STATUS_OK ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * power requests: what PowerCreateRequest and PowerSetRequest hand the kernel through NtPowerInformation. a request
 * counts the times each kind was set; mime keeps the machine awake anyway, so the counts only answer the program.
 * measured on windows 11: a request handle is a "PowerRequest" object granted no access, clearing a kind that is not
 * set and an unknown kind are not supported, a handle of another type with an invalid handle, and the
 * service refuses a missing input, an output that is not a handle and an unknown level with an invalid parameter.
 */
NTSTATUS NTAPI NtPowerInformation(ULONG level, PVOID input, ULONG input_length, PVOID output, ULONG output_length)
{
    switch (level) {
    case SYSTEM_POWER_CAPABILITIES_LEVEL:
        return power_capabilities(input, output, output_length);
    case SYSTEM_BATTERY_STATE_LEVEL:
        return battery_state(input, output, output_length);
    case LAST_WAKE_TIME_LEVEL:
    case LAST_SLEEP_TIME_LEVEL:
        return last_sleep_wake_time(input, output, output_length);
    case SYSTEM_EXECUTION_STATE_LEVEL:
        return execution_state(input, input_length, output, output_length);
    case POWER_REQUEST_CREATE:
        return create_request(input, input_length, output, output_length);
    case POWER_REQUEST_ACTION:
        return request_action(input, input_length);
    case POWER_INFORMATION_INTERNAL:
        return power_internal(input, input_length, output, output_length);
    default:
        return STATUS_INVALID_PARAMETER;
    }
}
