#include "win32k.h"

extern ULONG KmtPrimaryAdapterLuid(void);
extern BOOLEAN KmtAdapterIndexByLuid(ULONG luid, LONG *gpu_index,
                                     BOOLEAN *software);

#define PHYSMON_MAX 256u
#define PHYSMON_DESC_CHARS 128u

#define STATUS_GRAPHICS_OPM_NOT_SUPPORTED ((NTSTATUS)0xC01E0500L)
#define STATUS_GRAPHICS_COPP_NOT_SUPPORTED ((NTSTATUS)0xC01E0501L)
#define STATUS_GRAPHICS_UAB_NOT_SUPPORTED ((NTSTATUS)0xC01E0502L)
#define STATUS_GRAPHICS_OPM_INVALID_HANDLE ((NTSTATUS)0xC01E050CL)
#define STATUS_GRAPHICS_I2C_NOT_SUPPORTED ((NTSTATUS)0xC01E0580L)
#define STATUS_GRAPHICS_DDCCI_VCP_NOT_SUPPORTED ((NTSTATUS)0xC01E0584L)
#define STATUS_GRAPHICS_INVALID_PHYSICAL_MONITOR_HANDLE ((NTSTATUS)0xC01E058CL)
#define STATUS_GRAPHICS_MONITOR_NO_LONGER_EXISTS ((NTSTATUS)0xC01E058DL)
#define STATUS_GRAPHICS_NO_DISPLAY_DEVICE_CORRESPONDS_TO_NAME \
  ((NTSTATUS)0xC01E05E1L)
#define STATUS_GRAPHICS_INVALID_POINTER ((NTSTATUS)0xC01E05E4L)
#define STATUS_GRAPHICS_NO_MONITORS_CORRESPOND_TO_DISPLAY_DEVICE \
  ((NTSTATUS)0xC01E05E5L)
#define STATUS_GRAPHICS_INVALID_ARRAY_SIZE ((NTSTATUS)0xC01E05E6L)

#define OPM_SEMANTICS_COPP 0u
#define OPM_SEMANTICS_OPM 1u
#define OPM_SEMANTICS_OPM_INDIRECT_DISPLAY 2u

#define OPM_CERT_TYPE_OPM 0u
#define OPM_CERT_TYPE_COPP 1u
#define OPM_CERT_TYPE_UAB 2u

typedef struct PHYSMON_ENTRY {
  BOOLEAN Active;
  USHORT Generation;
  HANDLE OwnerPid;
  ULONG MonitorIndex;
  HMONITOR Monitor;
  WCHAR Description[PHYSMON_DESC_CHARS];
} PHYSMON_ENTRY;

typedef struct OPM_CREATE_OUTPUT_INPUT {
  LUID AdapterLuid;
  ULONG VidPnTargetId;
  ULONG Semantics;
} OPM_CREATE_OUTPUT_INPUT;

static PHYSMON_ENTRY g_physmon[PHYSMON_MAX];

typedef struct DDCCI_STATE {
  BOOLEAN Init;
  ULONG Brightness;
  ULONG Contrast;
  ULONG ColorPreset;
  ULONG RedGain;
  ULONG GreenGain;
  ULONG BlueGain;
} DDCCI_STATE;

static DDCCI_STATE g_ddcci[MIME_MAX_MONITORS];

static const char g_ddcci_caps[] =
  "(prot(monitor)type(lcd)cmds(01 02 03 07 0C E3 F3)"
  "vcp(10 12 14(05 08) 16 18 1A 60(0F 11) D6(01 04 05) DF)"
  "mswhql(1)mccs_ver(2.2))";

static DDCCI_STATE *ddcci_state_locked(ULONG monitor_index)
{
  ULONG idx = monitor_index < MIME_MAX_MONITORS ? monitor_index : 0;
  DDCCI_STATE *s = &g_ddcci[idx];
  if (!s->Init) {
    s->Init = TRUE;
    s->Brightness = 75u;
    s->Contrast = 75u;
    s->ColorPreset = 5u;
    s->RedGain = 100u;
    s->GreenGain = 100u;
    s->BlueGain = 100u;
  }
  return s;
}

static NTSTATUS monitor_from_user_device(
  PUNICODE_STRING user_name,
  PULONG out_index
)
{
  if (!user_name)
    return STATUS_GRAPHICS_INVALID_POINTER;

  PWSTR name = nullptr;
  SIZE_T chars = 0;
  NTSTATUS status = W32CaptureString(user_name, &name, &chars);
  if (!NT_SUCCESS(status)) {
    if (status == STATUS_NO_MEMORY)
      return status;
    return STATUS_GRAPHICS_INVALID_POINTER;
  }

  if (!name || !chars) {
    W32Free(name);
    return STATUS_GRAPHICS_NO_DISPLAY_DEVICE_CORRESPONDS_TO_NAME;
  }

  UserEnter();
  LONG index = MonitorFromDeviceName(name);
  UserLeave();
  W32Free(name);

  if (index < 0)
    return STATUS_GRAPHICS_NO_DISPLAY_DEVICE_CORRESPONDS_TO_NAME;

  *out_index = (ULONG)index;
  return STATUS_SUCCESS;
}

static NTSTATUS monitor_from_target(
  LUID adapter_luid,
  ULONG target_id,
  PULONG out_index
)
{
  if (adapter_luid.HighPart != 0)
    return STATUS_INVALID_PARAMETER;

  if (adapter_luid.LowPart != KmtPrimaryAdapterLuid()) {
    LONG gpu_idx = -1;
    BOOLEAN is_sw = FALSE;
    if (KmtAdapterIndexByLuid(adapter_luid.LowPart, &gpu_idx, &is_sw) && !is_sw)
      return STATUS_GRAPHICS_NO_MONITORS_CORRESPOND_TO_DISPLAY_DEVICE;
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  ULONG count = MonitorCount();
  UserLeave();

  if (target_id >= count)
    return STATUS_GRAPHICS_NO_MONITORS_CORRESPOND_TO_DISPLAY_DEVICE;

  *out_index = target_id;
  return STATUS_SUCCESS;
}

static void fill_description(
  const MIME_MONITOR_INFO *info,
  WCHAR out[PHYSMON_DESC_CHARS]
)
{
  memset(out, 0, PHYSMON_DESC_CHARS * sizeof(WCHAR));

  if (info && info->Name[0]) {
    SIZE_T i = 0;
    for (; i < PHYSMON_DESC_CHARS - 1 && i < RTL_NUMBER_OF(info->Name) &&
           info->Name[i];
         i++)
      out[i] = info->Name[i];
    out[i] = 0;
  }
  else {
    static const WCHAR fallback[] = L"Generic PnP Monitor";
    memcpy(out, fallback, sizeof(fallback));
  }
}

static NTSTATUS physmon_alloc_locked(ULONG monitor_index, PHANDLE out_handle)
{
  MIME_MONITOR_INFO info;
  if (!MonitorGet(monitor_index, &info))
    return STATUS_GRAPHICS_NO_MONITORS_CORRESPOND_TO_DISPLAY_DEVICE;

  HMONITOR monitor = MonitorHandle(monitor_index);
  if (!monitor)
    return STATUS_GRAPHICS_NO_MONITORS_CORRESPOND_TO_DISPLAY_DEVICE;

  ULONG slot = PHYSMON_MAX;
  for (ULONG i = 0; i < PHYSMON_MAX; i++) {
    if (!g_physmon[i].Active) {
      slot = i;
      break;
    }
  }

  if (slot == PHYSMON_MAX)
    return STATUS_NO_MEMORY;

  PHYSMON_ENTRY *e = &g_physmon[slot];
  e->Generation = (USHORT)((e->Generation % 0x7FFEu) + 1u);
  e->Active = TRUE;
  e->OwnerPid = PsGetCurrentProcessId();
  e->MonitorIndex = monitor_index;
  e->Monitor = monitor;
  fill_description(&info, e->Description);

  *out_handle = (HANDLE)(ULONG_PTR)(((ULONG)e->Generation << 16) |
                                    (slot + 1u));
  return STATUS_SUCCESS;
}

static PHYSMON_ENTRY *physmon_lookup_locked(HANDLE handle)
{
  ULONG_PTR raw = (ULONG_PTR)handle;
  if (!raw || raw > 0xFFFFFFFFu)
    return nullptr;

  ULONG slot = (ULONG)(raw & 0xFFFFu);
  USHORT gen = (USHORT)((raw >> 16) & 0x7FFFu);
  if (!slot || slot > PHYSMON_MAX)
    return nullptr;

  PHYSMON_ENTRY *e = &g_physmon[slot - 1u];
  if (!e->Active || e->Generation != gen)
    return nullptr;

  if (e->OwnerPid != PsGetCurrentProcessId())
    return nullptr;

  return e;
}

static NTSTATUS physmon_validate_index(HANDLE handle, PULONG out_index)
{
  UserEnter();
  PHYSMON_ENTRY *e = physmon_lookup_locked(handle);
  if (!e) {
    UserLeave();
    return STATUS_GRAPHICS_INVALID_PHYSICAL_MONITOR_HANDLE;
  }

  LONG index = MonitorIndexOfHandle(e->Monitor);
  UserLeave();

  if (index < 0)
    return STATUS_GRAPHICS_MONITOR_NO_LONGER_EXISTS;

  if (out_index)
    *out_index = (ULONG)index;
  return STATUS_SUCCESS;
}

static NTSTATUS physmon_validate_active(HANDLE handle)
{
  return physmon_validate_index(handle, nullptr);
}

static NTSTATUS opm_cert_unsupported_status(ULONG cert_type)
{
  switch (cert_type) {
    case OPM_CERT_TYPE_OPM:
      return STATUS_GRAPHICS_OPM_NOT_SUPPORTED;
    case OPM_CERT_TYPE_COPP:
      return STATUS_GRAPHICS_COPP_NOT_SUPPORTED;
    case OPM_CERT_TYPE_UAB:
      return STATUS_GRAPHICS_UAB_NOT_SUPPORTED;
    default:
      return STATUS_INVALID_PARAMETER;
  }
}

NTSTATUS NTAPI NtGdiGetNumberOfPhysicalMonitors(
  PUNICODE_STRING device_name,
  PULONG user_count
)
{
  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_user_device(device_name, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  ULONG count = 1u;
  if (!user_count ||
      !NT_SUCCESS(MimeCopyToUser(user_count, &count, sizeof(count))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiGetPhysicalMonitors(
  PUNICODE_STRING device_name,
  ULONG array_size,
  PULONG user_num_monitors,
  PHANDLE user_handles
)
{
  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_user_device(device_name, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  if (array_size < 1u)
    return STATUS_GRAPHICS_INVALID_ARRAY_SIZE;

  if (!user_num_monitors || !user_handles)
    return STATUS_GRAPHICS_INVALID_POINTER;

  HANDLE handle = nullptr;
  UserEnter();
  status = physmon_alloc_locked(monitor_index, &handle);
  UserLeave();
  if (!NT_SUCCESS(status))
    return status;

  ULONG count = 1u;
  if (!NT_SUCCESS(MimeCopyToUser(user_handles, &handle, sizeof(handle))) ||
      !NT_SUCCESS(MimeCopyToUser(user_num_monitors, &count, sizeof(count)))) {
    UserEnter();
    PHYSMON_ENTRY *e = physmon_lookup_locked(handle);
    if (e)
      e->Active = FALSE;
    UserLeave();
    return STATUS_GRAPHICS_INVALID_POINTER;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiGetPhysicalMonitorDescription(
  HANDLE monitor_handle,
  ULONG desc_chars,
  PWSTR user_desc
)
{
  /* Windows rejects any character count other than 128. */
  if (desc_chars != PHYSMON_DESC_CHARS)
    return STATUS_INVALID_PARAMETER;

  WCHAR desc[PHYSMON_DESC_CHARS];
  UserEnter();
  PHYSMON_ENTRY *e = physmon_lookup_locked(monitor_handle);
  if (!e) {
    UserLeave();
    return STATUS_GRAPHICS_INVALID_PHYSICAL_MONITOR_HANDLE;
  }

  LONG index = MonitorIndexOfHandle(e->Monitor);
  if (index < 0) {
    UserLeave();
    return STATUS_GRAPHICS_MONITOR_NO_LONGER_EXISTS;
  }

  memcpy(desc, e->Description, sizeof(desc));
  UserLeave();

  if (!user_desc ||
      !NT_SUCCESS(MimeCopyToUser(user_desc, desc, sizeof(desc))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiGetPhysicalMonitorFromTarget(
  LUID adapter_luid,
  ULONG target_id,
  PHANDLE user_handle
)
{
  if (!user_handle)
    return STATUS_INVALID_PARAMETER;

  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_target(adapter_luid, target_id,
                                        &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  HANDLE handle = nullptr;
  UserEnter();
  status = physmon_alloc_locked(monitor_index, &handle);
  UserLeave();
  if (!NT_SUCCESS(status))
    return status;

  if (!NT_SUCCESS(MimeCopyToUser(user_handle, &handle, sizeof(handle)))) {
    UserEnter();
    PHYSMON_ENTRY *e = physmon_lookup_locked(handle);
    if (e)
      e->Active = FALSE;
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDestroyPhysicalMonitor(HANDLE monitor_handle)
{
  UserEnter();
  PHYSMON_ENTRY *e = physmon_lookup_locked(monitor_handle);
  if (!e) {
    UserLeave();
    return STATUS_GRAPHICS_INVALID_PHYSICAL_MONITOR_HANDLE;
  }

  e->Active = FALSE;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDDCCIGetCapabilitiesStringLength(
  HANDLE monitor_handle,
  PULONG user_length
)
{
  NTSTATUS status = physmon_validate_active(monitor_handle);
  if (!NT_SUCCESS(status))
    return status;

  if (!user_length)
    return STATUS_INVALID_PARAMETER;

  ULONG len = (ULONG)sizeof(g_ddcci_caps);
  if (!NT_SUCCESS(MimeCopyToUser(user_length, &len, sizeof(len))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDDCCIGetCapabilitiesString(
  HANDLE monitor_handle,
  PSTR user_string,
  ULONG length
)
{
  if (!length)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = physmon_validate_active(monitor_handle);
  if (!NT_SUCCESS(status))
    return status;

  if (!user_string)
    return STATUS_INVALID_PARAMETER;

  ULONG need = (ULONG)sizeof(g_ddcci_caps);
  if (length < need)
    return STATUS_BUFFER_TOO_SMALL;

  if (!NT_SUCCESS(MimeCopyToUser(user_string, g_ddcci_caps, need)))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDDCCIGetVCPFeature(
  HANDLE monitor_handle,
  ULONG vcp_code,
  PULONG user_vct,
  PULONG user_current,
  PULONG user_maximum
)
{
  ULONG mon_idx = 0;
  NTSTATUS status = physmon_validate_index(monitor_handle, &mon_idx);
  if (!NT_SUCCESS(status))
    return status;

  ULONG vct = 1u;
  ULONG cur = 0;
  ULONG max = 0;
  UserEnter();
  DDCCI_STATE *s = ddcci_state_locked(mon_idx);
  switch (vcp_code & 0xFFu) {
  case 0x10u:
    cur = s->Brightness;
    max = 100u;
    break;
  case 0x12u:
    cur = s->Contrast;
    max = 100u;
    break;
  case 0x14u:
    cur = s->ColorPreset;
    max = 11u;
    break;
  case 0x16u:
    cur = s->RedGain;
    max = 100u;
    break;
  case 0x18u:
    cur = s->GreenGain;
    max = 100u;
    break;
  case 0x1Au:
    cur = s->BlueGain;
    max = 100u;
    break;
  case 0x60u:
    cur = 0x0Fu;
    max = 0x12u;
    break;
  case 0xD6u:
    cur = 1u;
    max = 5u;
    break;
  case 0xDFu:
    cur = 0x0202u;
    max = 0xFFFFu;
    break;
  default:
    UserLeave();
    return STATUS_GRAPHICS_DDCCI_VCP_NOT_SUPPORTED;
  }
  UserLeave();

  if (user_vct && !NT_SUCCESS(MimeCopyToUser(user_vct, &vct, sizeof(vct))))
    return STATUS_GRAPHICS_INVALID_POINTER;
  if (user_current &&
      !NT_SUCCESS(MimeCopyToUser(user_current, &cur, sizeof(cur))))
    return STATUS_GRAPHICS_INVALID_POINTER;
  if (user_maximum &&
      !NT_SUCCESS(MimeCopyToUser(user_maximum, &max, sizeof(max))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDDCCISetVCPFeature(
  HANDLE monitor_handle,
  ULONG vcp_code,
  ULONG new_value
)
{
  ULONG mon_idx = 0;
  NTSTATUS status = physmon_validate_index(monitor_handle, &mon_idx);
  if (!NT_SUCCESS(status))
    return status;

  UserEnter();
  DDCCI_STATE *s = ddcci_state_locked(mon_idx);
  switch (vcp_code & 0xFFu) {
  case 0x10u:
    s->Brightness = new_value > 100u ? 100u : new_value;
    break;
  case 0x12u:
    s->Contrast = new_value > 100u ? 100u : new_value;
    break;
  case 0x14u:
    s->ColorPreset = new_value > 11u ? 11u : new_value;
    break;
  case 0x16u:
    s->RedGain = new_value > 100u ? 100u : new_value;
    break;
  case 0x18u:
    s->GreenGain = new_value > 100u ? 100u : new_value;
    break;
  case 0x1Au:
    s->BlueGain = new_value > 100u ? 100u : new_value;
    break;
  case 0xD6u:
    break;
  default:
    UserLeave();
    return STATUS_GRAPHICS_DDCCI_VCP_NOT_SUPPORTED;
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDDCCIGetTimingReport(
  HANDLE monitor_handle,
  PVOID user_report
)
{
  ULONG mon_idx = 0;
  NTSTATUS status = physmon_validate_index(monitor_handle, &mon_idx);
  if (!NT_SUCCESS(status))
    return status;

  if (!user_report)
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  MIME_MONITOR_INFO info = {};
  BOOLEAN got = MonitorGet(mon_idx, &info);
  UserLeave();

  ULONG height = got && info.Rect.bottom > info.Rect.top
    ? (ULONG)(info.Rect.bottom - info.Rect.top)
    : 1080u;
  ULONG hz = got && info.RefreshHz ? info.RefreshHz : 60u;
  UCHAR report[9] = {};
  ULONG hfreq = height * hz;
  ULONG vfreq = hz * 100u;
  memcpy(report + 0, &hfreq, 4);
  memcpy(report + 4, &vfreq, 4);
  report[8] = 0x03u;
  if (!NT_SUCCESS(MimeCopyToUser(user_report, report, sizeof(report))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDDCCISaveCurrentSettings(HANDLE monitor_handle)
{
  NTSTATUS status = physmon_validate_active(monitor_handle);
  if (!NT_SUCCESS(status))
    return status;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiGetSuggestedOPMProtectedOutputArraySize(
  PUNICODE_STRING device_name,
  PULONG user_size
)
{
  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_user_device(device_name, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  ULONG count = 1u;
  if (!user_size ||
      !NT_SUCCESS(MimeCopyToUser(user_size, &count, sizeof(count))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiCreateOPMProtectedOutputs(
  PUNICODE_STRING device_name,
  ULONG semantics,
  ULONG array_size,
  PULONG user_num_outputs,
  PHANDLE user_handles
)
{
  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_user_device(device_name, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  if (semantics > OPM_SEMANTICS_OPM_INDIRECT_DISPLAY)
    return STATUS_INVALID_PARAMETER;

  if (array_size < 1u)
    return STATUS_GRAPHICS_INVALID_ARRAY_SIZE;

  if (!user_num_outputs || !user_handles)
    return STATUS_GRAPHICS_INVALID_POINTER;

  if (semantics == OPM_SEMANTICS_COPP)
    return STATUS_GRAPHICS_COPP_NOT_SUPPORTED;

  return STATUS_GRAPHICS_OPM_NOT_SUPPORTED;
}

NTSTATUS NTAPI NtGdiCreateOPMProtectedOutput(
  PVOID user_input,
  PHANDLE user_handle
)
{
  OPM_CREATE_OUTPUT_INPUT input;
  if (!user_input ||
      !NT_SUCCESS(MimeCopyFromUser(&input, user_input, sizeof(input))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  HANDLE invalid = (HANDLE)(ULONG_PTR)-1;
  if (!user_handle ||
      !NT_SUCCESS(MimeCopyToUser(user_handle, &invalid, sizeof(invalid))))
    return STATUS_GRAPHICS_INVALID_POINTER;

  if (input.Semantics > OPM_SEMANTICS_OPM_INDIRECT_DISPLAY)
    return STATUS_INVALID_PARAMETER;

  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_target(input.AdapterLuid,
                                        input.VidPnTargetId, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  if (input.Semantics == OPM_SEMANTICS_COPP)
    return STATUS_GRAPHICS_COPP_NOT_SUPPORTED;

  return STATUS_GRAPHICS_OPM_NOT_SUPPORTED;
}

NTSTATUS NTAPI NtGdiDestroyOPMProtectedOutput(HANDLE output_handle)
{
  (void)output_handle;
  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiConfigureOPMProtectedOutput(
  HANDLE output_handle,
  PVOID user_params,
  ULONG extra_size,
  PVOID user_extra
)
{
  (void)output_handle;

  if (!user_params || (extra_size && !user_extra))
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiSetOPMSigningKeyAndSequenceNumbers(
  HANDLE output_handle,
  PVOID user_params
)
{
  (void)output_handle;

  if (!user_params)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiGetOPMInformation(
  HANDLE output_handle,
  PVOID user_params,
  PVOID user_info
)
{
  (void)output_handle;

  if (!user_params || !user_info)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiGetCOPPCompatibleOPMInformation(
  HANDLE output_handle,
  PVOID user_params,
  PVOID user_info
)
{
  (void)output_handle;

  if (!user_params || !user_info)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiGetOPMRandomNumber(
  HANDLE output_handle,
  PVOID user_random
)
{
  (void)output_handle;

  if (!user_random)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiGetCertificateSize(
  PUNICODE_STRING device_name,
  ULONG cert_type,
  PULONG user_length
)
{
  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_user_device(device_name, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  if (!user_length)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return opm_cert_unsupported_status(cert_type);
}

NTSTATUS NTAPI NtGdiGetCertificateSizeByHandle(
  HANDLE output_handle,
  ULONG cert_type,
  PULONG user_length
)
{
  (void)output_handle;
  (void)cert_type;

  if (!user_length)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}

NTSTATUS NTAPI NtGdiGetCertificate(
  PUNICODE_STRING device_name,
  ULONG cert_type,
  PUCHAR user_cert,
  ULONG cert_length
)
{
  ULONG monitor_index = 0;
  NTSTATUS status = monitor_from_user_device(device_name, &monitor_index);
  if (!NT_SUCCESS(status))
    return status;

  if (cert_length && !user_cert)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return opm_cert_unsupported_status(cert_type);
}

NTSTATUS NTAPI NtGdiGetCertificateByHandle(
  HANDLE output_handle,
  ULONG cert_type,
  PUCHAR user_cert,
  ULONG cert_length
)
{
  (void)output_handle;
  (void)cert_type;

  if (cert_length && !user_cert)
    return STATUS_GRAPHICS_INVALID_POINTER;

  return STATUS_GRAPHICS_OPM_INVALID_HANDLE;
}
