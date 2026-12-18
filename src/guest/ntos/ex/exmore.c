#include "../ntos.h"

/* boot devices, shims, the verifier, boot video and licensing as drivers meet them in mime. */
#define STATUS_DIF_DISABLED_ ((NTSTATUS)0xC0000C74L)
#define BOOT_DEVICE_MAGIC 0x504E4442u /* "BDNP" */

void HalEndOfInterrupt(ULONG vector);

BOOLEAN VfVerifierEnabled;
ULONG VfVerifierFlags;
PVOID VfDispatchTables[8];
static volatile LONG64 g_vf_fail_count;
static ULONG g_vf_last_fail_code;

PVOID NTAPI VfQueryDispatchTable(ULONG type, ULONG version)
{
  (void)version;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return nullptr;
  if (type >= 8u)
    return nullptr;
  return __atomic_load_n(&VfDispatchTables[type], __ATOMIC_ACQUIRE);
}

NTSTATUS NTAPI DifRegisterClassDriverPlugin(ULONG klass, PVOID plugin,
                                            ULONG count, PVOID thunks)
{
  (void)klass;
  if (!plugin || (count && !thunks))
    return STATUS_INVALID_PARAMETER;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return STATUS_DIF_DISABLED_;
  return STATUS_SUCCESS;
}

void NTAPI HvlPerformEndOfInterrupt(ULONG vector)
{
  HalEndOfInterrupt(vector);
}

static EX_PUSH_LOCK g_license_lock;
static PVOID g_license_data;
static ULONG g_license_size;

NTSTATUS NTAPI ExUpdateLicenseData(ULONG size, PVOID data)
{
  if (size && !data)
    return STATUS_INVALID_PARAMETER;
  if (size > 0x100000u)
    return STATUS_INVALID_PARAMETER;

  PVOID copy = nullptr;
  if (size) {
    copy = ExAllocatePool2(POOL_FLAG_PAGED, size, KI_TAG('E', 'x', 'L', 'c'));
    if (!copy)
      return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(copy, data, size);
  }

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_license_lock);
  PVOID old = g_license_data;
  g_license_data = copy;
  g_license_size = size;
  ExfReleasePushLockExclusive(&g_license_lock);
  KeLeaveCriticalRegion();

  if (old)
    ExFreePool(old);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExFetchLicenseData(PVOID buffer, ULONG buffer_size,
                                  PULONG required_size)
{
  if (!required_size)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = STATUS_SUCCESS;
  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_license_lock);
  *required_size = g_license_size;
  if (g_license_size) {
    if (!buffer || buffer_size < g_license_size)
      status = STATUS_BUFFER_TOO_SMALL;
    else
      memcpy(buffer, g_license_data, g_license_size);
  }
  ExfReleasePushLockShared(&g_license_lock);
  KeLeaveCriticalRegion();
  return status;
}

typedef struct {
    ULONG Magic;
    volatile LONG Removed;
    PVOID Device;
} BOOT_DEVICE;

/*
 * a device the system boots from, whose removal windows waits out with the system stopped. mime keeps no system on a
 * removable boot device, so a removal is only counted.
 */
NTSTATUS NTAPI ExRegisterBootDevice(PULONG registration, PVOID *handle)
{
    if (registration[0] != 1 || !*(PVOID *)(registration + 2) || registration[1] || !*(PVOID *)(registration + 6))
        return STATUS_INVALID_PARAMETER;
    BOOT_DEVICE *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b), BOOT_DEVICE_MAGIC);
    if (!b)
        return STATUS_INSUFFICIENT_RESOURCES;
    b->Magic = BOOT_DEVICE_MAGIC;
    b->Device = *(PVOID *)(registration + 2);
    ObReferenceObject(b->Device);
    *handle = b;
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI ExNotifyBootDeviceRemoval(PVOID handle)
{
    BOOT_DEVICE *b = handle;
    if (b->Magic != BOOT_DEVICE_MAGIC)
        return FALSE;
    __atomic_add_fetch(&b->Removed, 1, __ATOMIC_ACQ_REL);
    return TRUE;
}

static BOOLEAN g_inbv_display_owned;
static BOOLEAN g_inbv_boot_driver_enabled;

BOOLEAN NTAPI InbvCheckDisplayOwnership(void)
{
  return __atomic_load_n(&g_inbv_display_owned, __ATOMIC_ACQUIRE);
}

void NTAPI InbvEnableBootDriver(BOOLEAN enable)
{
  __atomic_store_n(&g_inbv_boot_driver_enabled, enable != FALSE,
                   __ATOMIC_RELEASE);
  if (!enable)
    __atomic_store_n(&g_inbv_display_owned, FALSE, __ATOMIC_RELEASE);
}

typedef struct SHIM_REGISTRATION {
    struct SHIM_REGISTRATION *Next;
    PVOID Shim;
} SHIM_REGISTRATION;

static SHIM_REGISTRATION *g_shims;
static KSPIN_LOCK g_shim_lock;

/*
 * a shim a provider registers with the kernel shim engine. the engine applies shims to the drivers its database
 * names, and mime's has none, so a shim is kept until it goes and never applied.
 */
NTSTATUS NTAPI KseRegisterShimEx(PVOID shim, PVOID reserved, ULONG flags, PVOID object)
{
    if (!shim)
        return STATUS_INVALID_PARAMETER;
    SHIM_REGISTRATION *r = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*r), KI_TAG('K', 's', 'e', 'S'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    r->Shim = shim;
    KIRQL irql;
    KeAcquireSpinLock(&g_shim_lock, &irql);
    r->Next = g_shims;
    g_shims = r;
    KeReleaseSpinLock(&g_shim_lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KseUnregisterShim(PVOID shim)
{
    if (!shim)
        return STATUS_INVALID_PARAMETER;
    SHIM_REGISTRATION *found = nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&g_shim_lock, &irql);
    for (SHIM_REGISTRATION **at = &g_shims; *at; at = &(*at)->Next)
        if ((*at)->Shim == shim) {
            found = *at;
            *at = found->Next;
            break;
        }
    KeReleaseSpinLock(&g_shim_lock, irql);
    if (!found)
        return STATUS_UNSUCCESSFUL;
    ExFreePool(found);
    return STATUS_SUCCESS;
}

void NTAPI RtlPrefetchMemoryNonTemporal(PVOID source, SIZE_T length)
{
  if (!source || !length)
    return;
  const UCHAR *p = (const UCHAR *)source;
  const UCHAR *end = p + length;
  for (; p < end; p += 64)
    __builtin_prefetch(p, 0, 0);
}

void NTAPI RtlCopyString(PSTRING destination, const STRING *source)
{
    if (!source) {
        destination->Length = 0;
        return;
    }
    USHORT n = source->Length < destination->MaximumLength ? source->Length : destination->MaximumLength;
    memmove(destination->Buffer, source->Buffer, n);
    destination->Length = n;
}

/*
 * the debugger transport's power handlers, called around power transitions of the debug device. mime's debugger has
 * no device to power, so the list is kept and never walked.
 */
typedef struct {
    LIST_ENTRY Links;
    PVOID Routine;
    PVOID Context;
} KD_POWER_HANDLER;

static LIST_ENTRY g_kd_power = {&g_kd_power, &g_kd_power};
static KSPIN_LOCK g_kd_power_lock;

NTSTATUS NTAPI KdRegisterPowerHandler(PVOID routine, PVOID context, PVOID *handle)
{
    KD_POWER_HANDLER *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h), KI_TAG('K', 'd', 'I', 'o'));
    if (!h)
        return STATUS_INSUFFICIENT_RESOURCES;
    h->Routine = routine;
    h->Context = context;
    KIRQL irql;
    KeAcquireSpinLock(&g_kd_power_lock, &irql);
    InsertTailList(&g_kd_power, &h->Links);
    KeReleaseSpinLock(&g_kd_power_lock, irql);
    *handle = h;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KdDeregisterPowerHandler(PVOID handle)
{
    KIRQL irql;
    BOOLEAN found = FALSE;
    KeAcquireSpinLock(&g_kd_power_lock, &irql);
    for (PLIST_ENTRY e = g_kd_power.Flink; e != &g_kd_power; e = e->Flink)
        if (e == handle) {
            RemoveEntryList(e);
            found = TRUE;
            break;
        }
    KeReleaseSpinLock(&g_kd_power_lock, irql);
    if (!found)
        return (NTSTATUS)0xC0000225L; /* STATUS_NOT_FOUND. */
    ExFreePool(handle);
    return STATUS_SUCCESS;
}

/* a read of one byte the address sanitizer does not check. */
UCHAR NTAPI ExAccessByte(const UCHAR *address)
{
    return *address;
}

NTSTATUS NTAPI KseRegisterShim(PVOID shim, PVOID reserved, ULONG flags)
{
    return KseRegisterShimEx(shim, reserved, flags, nullptr);
}

/* waiters on a push lock blocked on its wait block are woken; mime's push locks never block that way. */
void NTAPI ExUnblockPushLockEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    if (flags & ~7u)
        KeBugCheckEx(0x152, flags, (ULONG_PTR)lock, 0, 0);
}

void NTAPI ExEnterCriticalRegionAndAcquireFastMutexUnsafe(PFAST_MUTEX mutex)
{
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(mutex);
}

void NTAPI ExReleaseFastMutexUnsafeAndLeaveCriticalRegion(PFAST_MUTEX mutex)
{
    ExReleaseFastMutexUnsafe(mutex);
    KeLeaveCriticalRegion();
}

/* the debugger's lock, which the transport of a kernel debugger shares; mime's debugger is the host's. */
static KSPIN_LOCK g_debugger_lock;

void NTAPI KdAcquireDebuggerLock(PKIRQL irql)
{
    KeAcquireSpinLock(&g_debugger_lock, irql);
}

void NTAPI KdReleaseDebuggerLock(KIRQL irql)
{
    KeReleaseSpinLock(&g_debugger_lock, irql);
}

typedef NTSTATUS(NTAPI *PKD_POWER_HANDLER)(ULONG state, PVOID context);

NTSTATUS NTAPI KdPowerTransitionEx(ULONG state, BOOLEAN lock)
{
  (void)lock;
  KD_POWER_HANDLER snap[16];
  ULONG count = 0;
  KIRQL irql;

  KeAcquireSpinLock(&g_kd_power_lock, &irql);
  for (PLIST_ENTRY e = g_kd_power.Flink;
       e != &g_kd_power && count < 16u; e = e->Flink) {
    KD_POWER_HANDLER *h = CONTAINING_RECORD(e, KD_POWER_HANDLER, Links);
    snap[count++] = *h;
  }
  KeReleaseSpinLock(&g_kd_power_lock, irql);

  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG i = 0; i < count; i++) {
    if (snap[i].Routine) {
      NTSTATUS st = ((PKD_POWER_HANDLER)snap[i].Routine)(state,
                                                         snap[i].Context);
      if (!NT_SUCCESS(st))
        status = st;
    }
  }
  return status;
}

BOOLEAN NTAPI VfIsVerificationEnabled(ULONG type, PDRIVER_OBJECT driver)
{
  (void)driver;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return FALSE;
  ULONG flags = __atomic_load_n(&VfVerifierFlags, __ATOMIC_ACQUIRE);
  return type == 0 || (flags & type) != 0;
}

void NTAPI VfFailDeviceNode(PDEVICE_OBJECT device, ULONG code, ULONG_PTR p1,
                            ULONG_PTR p2, ULONG_PTR p3, PVOID message,
                            PVOID format)
{
  (void)device;
  (void)p1;
  (void)p2;
  (void)p3;
  (void)message;
  (void)format;
  __atomic_store_n(&g_vf_last_fail_code, code, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_vf_fail_count, 1, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI VfFailSystemBIOS(ULONG code, ULONG_PTR p1, ULONG_PTR p2,
                               ULONG_PTR p3, ULONG_PTR p4, PVOID message,
                               PVOID format)
{
  (void)p1;
  (void)p2;
  (void)p3;
  (void)p4;
  (void)message;
  (void)format;
  __atomic_store_n(&g_vf_last_fail_code, code, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_vf_fail_count, 1, __ATOMIC_RELAXED);
  return __atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE);
}

/*
 * the emergency management services console of a headless machine, which mime has none of: its queries answer
 * zeros, the two that start a session fail.
 */
NTSTATUS NTAPI HeadlessDispatch(ULONG command, PVOID in, SIZE_T in_size, PVOID out, PSIZE_T out_size)
{
    if (command == 1 || command == 21)
        return STATUS_UNSUCCESSFUL;
    if (command > 16 || !((0x13804u >> command) & 1))
        return STATUS_SUCCESS;
    if (!out || !out_size)
        return STATUS_INVALID_PARAMETER;
    memset(out, 0, *out_size);
    return STATUS_SUCCESS;
}

static PVOID g_inbv_fb;
static ULONG g_inbv_owner_flags;
static ULONG g_bgk_cursor_x;
static ULONG g_bgk_cursor_y;
static ULONG g_bgk_console_state;

NTSTATUS NTAPI InbvNotifyDisplayOwnershipChange(PVOID parameters, ULONG flags)
{
  (void)parameters;
  __atomic_store_n(&g_inbv_owner_flags, flags, __ATOMIC_RELEASE);
  __atomic_store_n(&g_inbv_display_owned, (flags & 1u) != 0, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI InbvSetVirtualFrameBuffer(PVOID buffer, ULONG flags)
{
  if (!buffer && flags)
    return STATUS_INVALID_PARAMETER;
  g_inbv_fb = buffer;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BgkGetConsoleState(PULONG state)
{
  if (!state)
    return STATUS_INVALID_PARAMETER;
  *state = g_bgk_console_state | ((g_bgk_cursor_x | g_bgk_cursor_y) ? 1u : 0u);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BgkDisplayCharacter(USHORT character, ULONG flags)
{
  (void)flags;
  if (character == L'\n') {
    g_bgk_cursor_x = 0;
    g_bgk_cursor_y++;
  }
  else {
    g_bgk_cursor_x++;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BgkSetCursor(ULONG x, ULONG y)
{
  g_bgk_cursor_x = x;
  g_bgk_cursor_y = y;
  return STATUS_SUCCESS;
}

double __cdecl sqrt(double x)
{
  double r;
  __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
  return r;
}

CHAR NtBuildLab[] = "26300.ge_release.240331-1435";
const CHAR NtBuildGUID[] = "ffffffff-ffff-ffff-ffff-ffffffffffff";

PVOID InbvDisplayStringFilter;
ULONG InbvScrollRegion[4];
static ULONG g_license_tamper_state;
static BOOLEAN g_inbv_display_string_enabled = TRUE;
static ULONG g_inbv_text_color = 15u;

NTSTATUS NTAPI ExGetLicenseTamperState(PULONG state)
{
  if (!state)
    return STATUS_INVALID_PARAMETER;
  *state = __atomic_load_n(&g_license_tamper_state, __ATOMIC_ACQUIRE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExSetLicenseTamperState(ULONG state)
{
  __atomic_store_n(&g_license_tamper_state, state, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

void NTAPI ExRaiseException(PEXCEPTION_RECORD record)
{
  if (!record)
    ExRaiseStatus(STATUS_INVALID_PARAMETER);
  ExRaiseStatus(record->ExceptionCode);
}

NTSTATUS NTAPI ExGetPrmInterface(ULONG version, PVOID interface_out)
{
  if (!interface_out || version == 0 || version > 1u)
    return STATUS_INVALID_PARAMETER;
  memset(interface_out, 0, 32);
  *(PULONG)interface_out = version;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExInitializeDeviceAts(PDEVICE_OBJECT device, ULONG flags)
{
  (void)flags;
  if (!device)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExSvmBeginDeviceReset(PDEVICE_OBJECT device, PULONG state_out)
{
  if (!device)
    return STATUS_INVALID_PARAMETER;
  if (state_out)
    *state_out = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExSvmFinalizeDeviceReset(PDEVICE_OBJECT device)
{
  if (!device)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

typedef void(NTAPI *PINBV_RESET_CALLBACK)(void);
static PINBV_RESET_CALLBACK g_inbv_reset_cb;

void NTAPI InbvAcquireDisplayOwnership(void)
{
  __atomic_store_n(&g_inbv_display_owned, TRUE, __ATOMIC_RELEASE);
}

void NTAPI InbvNotifyDisplayOwnershipLost(PVOID callback)
{
  __atomic_store_n(&g_inbv_reset_cb, (PINBV_RESET_CALLBACK)callback,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&g_inbv_display_owned, FALSE, __ATOMIC_RELEASE);
}

BOOLEAN NTAPI InbvDisplayString(PCSTR str)
{
  if (!str)
    return FALSE;
  if (!__atomic_load_n(&g_inbv_display_string_enabled, __ATOMIC_ACQUIRE))
    return FALSE;
  g_bgk_cursor_x += (ULONG)strlen(str);
  return TRUE;
}

BOOLEAN NTAPI InbvEnableDisplayString(BOOLEAN enable)
{
  return __atomic_exchange_n(&g_inbv_display_string_enabled, enable != FALSE,
                             __ATOMIC_ACQ_REL);
}

void NTAPI InbvInstallDisplayStringFilter(PVOID filter)
{
  __atomic_store_n(&InbvDisplayStringFilter, filter, __ATOMIC_RELEASE);
}

BOOLEAN NTAPI InbvIsBootDriverInstalled(void)
{
  return __atomic_load_n(&g_inbv_boot_driver_enabled, __ATOMIC_ACQUIRE);
}

BOOLEAN NTAPI InbvResetDisplay(void)
{
  g_bgk_cursor_x = 0;
  g_bgk_cursor_y = 0;
  return __atomic_load_n(&g_inbv_display_owned, __ATOMIC_ACQUIRE);
}

void NTAPI InbvSetScrollRegion(ULONG x1, ULONG y1, ULONG x2, ULONG y2)
{
  InbvScrollRegion[0] = x1;
  InbvScrollRegion[1] = y1;
  InbvScrollRegion[2] = x2;
  InbvScrollRegion[3] = y2;
}

ULONG NTAPI InbvSetTextColor(ULONG color)
{
  return __atomic_exchange_n(&g_inbv_text_color, color, __ATOMIC_ACQ_REL);
}

void NTAPI InbvSolidColorFill(ULONG x1, ULONG y1, ULONG x2, ULONG y2,
                              ULONG color)
{
  InbvScrollRegion[0] = x1;
  InbvScrollRegion[1] = y1;
  InbvScrollRegion[2] = x2;
  InbvScrollRegion[3] = y2;
  __atomic_store_n(&g_inbv_text_color, color, __ATOMIC_RELEASE);
}

NTSTATUS NTAPI BgkGetCursorState(PULONG x_out, PULONG y_out, PBOOLEAN visible)
{
  if (x_out)
    *x_out = g_bgk_cursor_x;
  if (y_out)
    *y_out = g_bgk_cursor_y;
  if (visible)
    *visible = (g_bgk_console_state & 1u) != 0;
  return STATUS_SUCCESS;
}

typedef struct _KSE_DEVICE_FLAG_ENTRY {
  struct _KSE_DEVICE_FLAG_ENTRY *Next;
  ULONG64 Flags;
  WCHAR Key[64];
} KSE_DEVICE_FLAG_ENTRY;

static KSPIN_LOCK g_kse_dev_lock;
static KSE_DEVICE_FLAG_ENTRY *g_kse_dev_flags;

NTSTATUS NTAPI KseSetDeviceFlags(PCWSTR device_id, PCWSTR type_id,
                                 ULONG64 flags)
{
  (void)type_id;
  if (!device_id || !*device_id)
    return STATUS_INVALID_PARAMETER;
  SIZE_T len = wcslen(device_id);
  if (len >= 64u)
    len = 63u;
  KSE_DEVICE_FLAG_ENTRY *entry = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, sizeof(*entry), KI_TAG('K', 's', 'e', 'D'));
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;
  memcpy(entry->Key, device_id, len * sizeof(WCHAR));
  entry->Key[len] = L'\0';
  entry->Flags = flags;

  KIRQL irql;
  KeAcquireSpinLock(&g_kse_dev_lock, &irql);
  entry->Next = g_kse_dev_flags;
  g_kse_dev_flags = entry;
  KeReleaseSpinLock(&g_kse_dev_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KseQueryDeviceData(PCWSTR device_id, PCWSTR value_name,
                                  PULONG type_out, PVOID data, PULONG size)
{
  (void)value_name;
  if (!device_id || !size)
    return STATUS_INVALID_PARAMETER;
  if (type_out)
    *type_out = 0;
  if (data && *size)
    memset(data, 0, *size);
  *size = 0;
  return (NTSTATUS)0xC0000225L;
}

NTSTATUS NTAPI KseQueryDeviceDataList(PCWSTR device_id, PVOID *list_out,
                                      PULONG count_out)
{
  if (!device_id || !list_out || !count_out)
    return STATUS_INVALID_PARAMETER;
  *list_out = nullptr;
  *count_out = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQuerySystemEnvironmentValueEx(PUNICODE_STRING name,
                                               PGUID vendor, PVOID value,
                                               PULONG length, PULONG attrs);

NTSTATUS NTAPI NtGetEnvironmentVariableEx(PUNICODE_STRING name, PGUID vendor,
                                          PVOID value, PULONG length,
                                          PULONG attrs)
{
  return NtQuerySystemEnvironmentValueEx(name, vendor, value, length, attrs);
}

NTSTATUS NTAPI NtQueryEnvironmentVariableInfoEx(ULONG attrs, PULONG64 max_store,
                                                PULONG64 rem_store,
                                                PULONG64 max_var)
{
  (void)attrs;
  if (!max_store || !rem_store || !max_var)
    return STATUS_INVALID_PARAMETER;
  *max_store = 0x100000ull;
  *rem_store = 0xE0000ull;
  *max_var = 0x10000ull;
  return STATUS_SUCCESS;
}

float __cdecl sqrtf(float x)
{
  float r;
  __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
  return r;
}

static BOOLEAN g_lkg_enabled = TRUE;
static ULONG g_product_key_version = 1;
static ULONG g_product_safe_mode;

NTSTATUS NTAPI NtDisableLastKnownGood(void)
{
  g_lkg_enabled = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtEnableLastKnownGood(void)
{
  g_lkg_enabled = TRUE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSerializeBoot(void)
{
  return g_lkg_enabled ? STATUS_SUCCESS : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtLockProductActivationKeys(PULONG p_private_ver,
                                           PULONG p_safe_mode)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (p_private_ver) {
    ULONG v = g_product_key_version;
    NTSTATUS st = mode == UserMode
                      ? KiCopyToUser(p_private_ver, &v, sizeof(v))
                      : (*p_private_ver = v, STATUS_SUCCESS);
    if (!NT_SUCCESS(st))
      return st;
  }
  if (p_safe_mode) {
    ULONG s = g_product_safe_mode;
    NTSTATUS st = mode == UserMode
                      ? KiCopyToUser(p_safe_mode, &s, sizeof(s))
                      : (*p_safe_mode = s, STATUS_SUCCESS);
    if (!NT_SUCCESS(st))
      return st;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDrawText(PUNICODE_STRING text)
{
  if (!text)
    return STATUS_INVALID_PARAMETER;
  return NtDisplayString(text);
}

NTSTATUS NTAPI NtDirectGraphicsCall(ULONG op, PVOID in_buf, ULONG in_len,
                                    PVOID out_buf, ULONG out_len)
{
  if ((in_len && !in_buf) || (out_len && !out_buf))
    return STATUS_INVALID_PARAMETER;
  if (op == 0 && out_buf && out_len) {
    if (KeGetPreviousMode() == UserMode) {
      UCHAR zero = 0;
      if (!NT_SUCCESS(KiCopyToUser(out_buf, &zero, 1)))
        return STATUS_ACCESS_VIOLATION;
    }
    else {
      memset(out_buf, 0, out_len);
    }
  }
  return g_inbv_fb || g_inbv_owner_flags ? STATUS_SUCCESS : STATUS_SUCCESS;
}

/*
 * the file system's notifications to the prefetcher of the files and volumes it sees. mime runs no prefetcher, so
 * nothing traces them: the version is checked, a stream id is handed out, one client may listen, and a name that
 * would be logged has no partition to go to.
 */
#define PF_FILE_INFO_VERSION 15
#define STATUS_DISK_FULL_ ((NTSTATUS)0xC000007FL)

static volatile LONG g_pf_stream_ids, g_pf_client;

NTSTATUS NTAPI PfFileInfoNotify(PULONG info)
{
    if (info[0] != PF_FILE_INFO_VERSION)
        return STATUS_INVALID_PARAMETER;
    ULONG type = info[1], flags = info[2];
    if (flags & 8) {
        switch (type) {
        case 7:
            info[4] = (ULONG)__atomic_add_fetch(&g_pf_stream_ids, 1, __ATOMIC_RELAXED);
            return STATUS_SUCCESS;
        case 10: /* a client of the conflict notifications starts, one at a time. */
            return __atomic_exchange_n(&g_pf_client, 1, __ATOMIC_ACQ_REL) ? (NTSTATUS)0xC0000021L : STATUS_SUCCESS;
        case 11:
            return __atomic_exchange_n(&g_pf_client, 0, __ATOMIC_ACQ_REL) ? STATUS_SUCCESS : STATUS_NOT_FOUND;
        case 12:
            return STATUS_SUCCESS;
        default:
            return STATUS_NOT_SUPPORTED;
        }
    }
    if (!(flags & 1))
        return STATUS_SUCCESS;
    return type - 2 <= 2 ? STATUS_SUCCESS : STATUS_DISK_FULL_;
}
