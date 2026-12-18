#include "../ntos.h"

/* hal routines ntoskrnl exports, for the machine mime presents: one apic id per processor, its index. */

BOOLEAN NTAPI HalIsHyperThreadingEnabled(void)
{
    return KiProcessorSmtBits() != 0 && KeNumberProcessors > 1;
}

/* no partition table: the drives are the host's directories. */
void NTAPI HalExamineMBR(PDEVICE_OBJECT device, ULONG sector_size, ULONG type, PVOID *buffer)
{
    *buffer = nullptr;
}

NTSTATUS NTAPI HalGetProcessorIdByNtNumber(ULONG number, PULONG id)
{
    if (number >= KeNumberProcessors)
        return STATUS_INVALID_PARAMETER;
    *id = number;
    return STATUS_SUCCESS;
}

/* no processor is added to a running machine, so the most there can be are those there are. */
ULONG NTAPI HalQueryMaximumProcessorCount(void)
{
    return KeNumberProcessors;
}

BOOLEAN NTAPI HalAllProcessorsStarted(void)
{
    return TRUE;
}

/* the irql of a device interrupt is the high nibble of its vector, between 3 and 12. */
KIRQL NTAPI HalConvertDeviceIdtToIrql(ULONG vector)
{
    if (vector >= 0x100)
        return 3;
    UCHAR level = (UCHAR)vector >> 4;
    if (level < 3)
        return 3;
    return level > 12 ? 12 : level;
}

extern struct {
    ULONG Version;
    PVOID Routines[162];
} HalPrivateDispatchTable;

#define HAL_PCI_TRANSLATE_BUS_ADDRESS 6
#define PCI_BUS_INTERFACE 5

typedef BOOLEAN(NTAPI *PKI_TRANSLATE_BUS_ADDRESS)(ULONG interface, ULONG bus, PHYSICAL_ADDRESS address,
                                                  PULONG space, PPHYSICAL_ADDRESS translated);

/* a pci address is the hal's to translate, any other bus is the processor's own. */
BOOLEAN NTAPI HalTranslateBusAddress(ULONG interface, ULONG bus, PHYSICAL_ADDRESS address, PULONG space,
                                     PPHYSICAL_ADDRESS translated)
{
    if (interface == PCI_BUS_INTERFACE)
        return ((PKI_TRANSLATE_BUS_ADDRESS)HalPrivateDispatchTable.Routines[HAL_PCI_TRANSLATE_BUS_ADDRESS])(
            interface, bus, address, space, translated);
    *translated = address;
    return TRUE;
}

#define X86_BIOS_MEM_SIZE 0x10000

static PUCHAR g_x86_bios_mem;
static BOOLEAN g_x86_bios_buf_used;

static PUCHAR x86_bios_mem_get(BOOLEAN allocate)
{
  PUCHAR mem = __atomic_load_n(&g_x86_bios_mem, __ATOMIC_ACQUIRE);
  if (mem || !allocate)
    return mem;

  PUCHAR fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, X86_BIOS_MEM_SIZE,
                                 'soib');
  if (!fresh)
    return nullptr;

  PUCHAR expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_x86_bios_mem, &expected, fresh, false,
                                   __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
    ExFreePoolWithTag(fresh, 'soib');
    return expected;
  }

  return fresh;
}

NTSTATUS NTAPI x86BiosAllocateBuffer(PULONG size, PUSHORT segment,
                                     PUSHORT offset)
{
  if (!size || !segment || !offset || !*size || *size > X86_BIOS_MEM_SIZE)
    return STATUS_INVALID_PARAMETER;
  if (g_x86_bios_buf_used)
    return STATUS_INSUFFICIENT_RESOURCES;
  if (!x86_bios_mem_get(TRUE))
    return STATUS_INSUFFICIENT_RESOURCES;
  g_x86_bios_buf_used = TRUE;
  *segment = 0x2000;
  *offset = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI x86BiosFreeBuffer(USHORT segment, USHORT offset)
{
  if (segment != 0x2000 || offset != 0 || !g_x86_bios_buf_used)
    return STATUS_INVALID_PARAMETER;
  g_x86_bios_buf_used = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI x86BiosReadMemory(USHORT segment, USHORT offset, PVOID buffer,
                                 ULONG size)
{
  if (!buffer || !size)
    return STATUS_INVALID_PARAMETER;
  ULONG addr = ((ULONG)segment << 4) + offset;
  if (addr >= 0x20000 && addr - 0x20000 + size <= X86_BIOS_MEM_SIZE) {
    PUCHAR mem = x86_bios_mem_get(FALSE);
    if (mem) {
      memcpy(buffer, mem + (addr - 0x20000), size);
      return STATUS_SUCCESS;
    }
  }
  memset(buffer, 0, size);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI x86BiosWriteMemory(USHORT segment, USHORT offset, PVOID buffer,
                                  ULONG size)
{
  if (!buffer || !size)
    return STATUS_INVALID_PARAMETER;
  ULONG addr = ((ULONG)segment << 4) + offset;
  if (addr >= 0x20000 && addr - 0x20000 + size <= X86_BIOS_MEM_SIZE) {
    PUCHAR mem = x86_bios_mem_get(TRUE);
    if (mem)
      memcpy(mem + (addr - 0x20000), buffer, size);
  }
  return STATUS_SUCCESS;
}

typedef struct _X86_BIOS_REGISTERS {
  ULONG Eax;
  ULONG Ebx;
  ULONG Ecx;
  ULONG Edx;
  ULONG Esi;
  ULONG Edi;
  ULONG Ebp;
  USHORT SegDs;
  USHORT SegEs;
} X86_BIOS_REGISTERS;

BOOLEAN NTAPI x86BiosCall(ULONG interrupt, PVOID registers)
{
  if (!registers)
    return FALSE;
  X86_BIOS_REGISTERS *r = (X86_BIOS_REGISTERS *)registers;
  if (interrupt == 0x10u) {
    ULONG ah = (r->Eax >> 8) & 0xFFu;
    if (ah == 0x0Fu) {
      r->Eax = (r->Eax & ~0xFFFFu) | 0x5003u;
      r->Ebx &= ~0xFF00u;
      return TRUE;
    }
    if (ah == 0x4Fu) {
      r->Eax = (r->Eax & ~0xFFFFu) | 0x014Fu;
      return TRUE;
    }
  }
  return FALSE;
}

/*
 * the performance counters of every processor go to one owner at a time, as windows grants them to a caller
 * that names no processors and no resources: a flag in each processor block, and a handle from a running number.
 * single counters come from the profile interface of a hal, which mime has none of, so asking for some finds no
 * resources as it does on windows then.
 */
static volatile LONG g_pmu_request;
static ULONG64 g_pmu_handle = 0x80000000ull;

static volatile LONG *pmu_owner(ULONG processor)
{
  return (volatile LONG *)&KiProcessorBlock[processor]->HalReserved[3];
}

NTSTATUS NTAPI HalAllocateHardwareCounters(PVOID affinity, ULONG count, PVOID resources, PHANDLE handle)
{
  if (!handle)
    return STATUS_INVALID_PARAMETER;
  *handle = nullptr;
  LONG idle = 0;
  if (!__atomic_compare_exchange_n(&g_pmu_request, &idle, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
    return STATUS_DEVICE_BUSY;
  NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
  if (!affinity && !resources) {
    ULONG taken = 0;
    for (; taken < KeNumberProcessors; taken++) {
      LONG unowned = 0;
      if (!__atomic_compare_exchange_n(pmu_owner(taken), &unowned, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        break;
    }
    if (taken == KeNumberProcessors) {
      if (++g_pmu_handle == 0xC0000000ull)
        g_pmu_handle = 0x80000000ull;
      *handle = (HANDLE)g_pmu_handle;
      status = STATUS_SUCCESS;
    }
    else {
      while (taken)
        __atomic_sub_fetch(pmu_owner(--taken), 1, __ATOMIC_ACQ_REL);
    }
  }
  __atomic_store_n(&g_pmu_request, 0, __ATOMIC_RELEASE);
  return status;
}

NTSTATUS NTAPI HalFreeHardwareCounters(HANDLE handle)
{
  if (handle != (HANDLE)g_pmu_handle || !(*pmu_owner(KeGetCurrentPrcb()->Number) & 1))
    return STATUS_INVALID_PARAMETER;
  for (ULONG i = 0; i < KeNumberProcessors; i++)
    __atomic_sub_fetch(pmu_owner(i), 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

PUCHAR KdComPortInUse = nullptr;
BOOLEAN KdHvComPortInUse = FALSE;

static ULONG64 g_interrupt_enabled_mask[4];

void NTAPI KeFlushWriteBuffer(void)
{
#ifdef __x86_64__
  __asm__ volatile("mfence" ::: "memory");
#else
  __asm__ volatile("dsb sy" ::: "memory");
#endif
}

NTSTATUS NTAPI NtFlushWriteBuffer(void)
{
  KeFlushWriteBuffer();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HalEnableInterrupt(PVOID line_info, ULONG flags)
{
  (void)flags;
  if (!line_info)
    return STATUS_INVALID_PARAMETER;
  ULONG vector = *(const ULONG *)line_info;
  if (vector < 256)
    g_interrupt_enabled_mask[vector >> 6] |= 1ull << (vector & 63);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HalDisableInterrupt(PVOID line_info, ULONG flags)
{
  (void)flags;
  if (!line_info)
    return STATUS_INVALID_PARAMETER;
  ULONG vector = *(const ULONG *)line_info;
  if (vector < 256)
    g_interrupt_enabled_mask[vector >> 6] &= ~(1ull << (vector & 63));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HalDmaAllocateCrashDumpRegistersEx(PVOID adapter,
                                                  ULONG count, ULONG flags,
                                                  PVOID *map_register_base,
                                                  PULONG allocated_count)
{
  (void)adapter;
  (void)flags;
  if (!map_register_base || !count)
    return STATUS_INVALID_PARAMETER;
  PVOID buf =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)count * sizeof(PVOID),
                      KI_TAG('H', 'l', 'D', 'm'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  *map_register_base = buf;
  if (allocated_count)
    *allocated_count = count;
  return STATUS_SUCCESS;
}

void NTAPI HalDmaFreeCrashDumpRegistersEx(PVOID adapter,
                                          PVOID map_register_base, ULONG count)
{
  (void)adapter;
  (void)count;
  if (map_register_base)
    ExFreePool(map_register_base);
}

NTSTATUS NTAPI HalGetInterruptTargetInformation(ULONG target_type,
                                                ULONG vector,
                                                PVOID target_info)
{
  (void)target_type;
  if (!target_info)
    return STATUS_INVALID_PARAMETER;
  struct {
    ULONG Target;
    ULONG PhysicalTarget;
    ULONG Vector;
    USHORT Group;
    USHORT Reserved;
    ULONG64 Mask;
  } *out = (typeof(out))target_info;
  out->Target = 0;
  out->PhysicalTarget = 0;
  out->Vector = vector;
  out->Group = 0;
  out->Reserved = 0;
  out->Mask = 1ull;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HalGetMessageRoutingInfo(ULONG vector, ULONG flags,
                                        PVOID target, PVOID routing_info)
{
  (void)flags;
  (void)target;
  if (!routing_info)
    return STATUS_INVALID_PARAMETER;
  struct {
    ULONG64 MessageAddress;
    ULONG MessageData;
    ULONG Reserved;
  } *out = (typeof(out))routing_info;
  out->MessageAddress = 0xFEE00000ull;
  out->MessageData = vector & 0xFFu;
  out->Reserved = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HalGetMemoryCachingRequirements(PHYSICAL_ADDRESS base,
                                               ULONG64 length,
                                               PULONG caching_type)
{
  (void)base;
  if (!length || !caching_type)
    return STATUS_INVALID_PARAMETER;
  *caching_type = (ULONG)MmCached;
  return STATUS_SUCCESS;
}

void NTAPI InbvNotifyDisplayOwnershipLost(PVOID callback);
BOOLEAN NTAPI InbvDisplayString(PCSTR str);
NTSTATUS NTAPI NtQuerySystemEnvironmentValueEx(PUNICODE_STRING name,
                                               PGUID vendor, PVOID value,
                                               PULONG length, PULONG attrs);
NTSTATUS NTAPI NtSetSystemEnvironmentValueEx(PUNICODE_STRING name, PGUID vendor,
                                             PVOID value, ULONG length,
                                             ULONG attrs);
NTSTATUS NTAPI NtQueryEnvironmentVariableInfoEx(ULONG attrs, PULONG64 max_store,
                                                PULONG64 rem_store,
                                                PULONG64 max_var);
NTSTATUS NTAPI NtSetSystemTime(PLARGE_INTEGER system_time,
                               PLARGE_INTEGER previous_time);
BOOLEAN NTAPI RtlTimeFieldsToTime(PTIME_FIELDS fields, PLARGE_INTEGER time);
PVOID NTAPI IoGetDmaAdapter(PDEVICE_OBJECT pdo, PVOID description,
                            PULONG registers);

ULONG HalProfileInterval = 10000u;
BOOLEAN HalProfileActive;
BOOLEAN HalInitialized;
PVOID HalErrataCallbacks;
ULONG HalCmciPolicy;
static ULONG g_hal_display_cols = 80u;
static ULONG g_hal_display_rows = 25u;
static ULONG g_hal_cursor_col;
static ULONG g_hal_cursor_row;
static ULONG g_hal_sw_irq_mask;
static volatile LONG64 g_hal_ipi_count;

void NTAPI HalAcquireDisplayOwnership(PVOID reset_callback)
{
  InbvNotifyDisplayOwnershipLost(reset_callback);
}

void NTAPI HalDisplayString(PCSTR str)
{
  if (!str)
    return;
  InbvDisplayString(str);
}

void NTAPI HalQueryDisplayParameters(PULONG width, PULONG height,
                                     PULONG cursor_col, PULONG cursor_row)
{
  if (width)
    *width = g_hal_display_cols;
  if (height)
    *height = g_hal_display_rows;
  if (cursor_col)
    *cursor_col = g_hal_cursor_col;
  if (cursor_row)
    *cursor_row = g_hal_cursor_row;
}

void NTAPI HalSetDisplayParameters(ULONG cursor_col, ULONG cursor_row)
{
  g_hal_cursor_col = cursor_col;
  g_hal_cursor_row = cursor_row;
}

BOOLEAN NTAPI HalQueryRealTimeClock(PTIME_FIELDS fields)
{
  if (!fields)
    return FALSE;
  LARGE_INTEGER now;
  KeQuerySystemTime(&now);
  RtlTimeToTimeFields(&now, fields);
  return TRUE;
}

BOOLEAN NTAPI HalSetRealTimeClock(PTIME_FIELDS fields)
{
  if (!fields)
    return FALSE;
  LARGE_INTEGER t;
  if (!RtlTimeFieldsToTime(fields, &t))
    return FALSE;
  return NT_SUCCESS(NtSetSystemTime(&t, nullptr));
}

ULONG NTAPI HalGetEnvironmentVariable(PCSTR name, USHORT value_len, PSTR value)
{
  if (!name || !value || !value_len)
    return 1u;
  WCHAR wname[128];
  ULONG i = 0;
  while (name[i] && i < 127u) {
    wname[i] = (WCHAR)(UCHAR)name[i];
    i++;
  }
  wname[i] = L'\0';
  UNICODE_STRING us;
  RtlInitUnicodeString(&us, wname);
  GUID efi_global = {0x8BE4DF61u, 0x93CAu, 0x11D2u,
                     {0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C}};
  ULONG len = value_len;
  ULONG attrs = 0;
  NTSTATUS st = NtQuerySystemEnvironmentValueEx(&us, &efi_global, value, &len,
                                                &attrs);
  return NT_SUCCESS(st) ? 0u : 1u;
}

ULONG NTAPI HalSetEnvironmentVariable(PCSTR name, PCSTR value)
{
  if (!name || !value)
    return 1u;
  WCHAR wname[128];
  ULONG i = 0;
  while (name[i] && i < 127u) {
    wname[i] = (WCHAR)(UCHAR)name[i];
    i++;
  }
  wname[i] = L'\0';
  UNICODE_STRING us;
  RtlInitUnicodeString(&us, wname);
  GUID efi_global = {0x8BE4DF61u, 0x93CAu, 0x11D2u,
                     {0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C}};
  NTSTATUS st = NtSetSystemEnvironmentValueEx(&us, &efi_global, (PVOID)value,
                                              (ULONG)strlen(value) + 1u, 7u);
  return NT_SUCCESS(st) ? 0u : 1u;
}

NTSTATUS NTAPI HalSetEnvironmentVariableEx(PCWSTR name, PGUID vendor,
                                           PVOID value, ULONG length,
                                           ULONG attrs)
{
  if (!name || !vendor)
    return STATUS_INVALID_PARAMETER;
  UNICODE_STRING us;
  RtlInitUnicodeString(&us, name);
  return NtSetSystemEnvironmentValueEx(&us, vendor, value, length, attrs);
}

NTSTATUS NTAPI HalQueryEnvironmentVariableInfoEx(ULONG attrs,
                                                 PULONG64 max_store,
                                                 PULONG64 rem_store,
                                                 PULONG64 max_var)
{
  return NtQueryEnvironmentVariableInfoEx(attrs, max_store, rem_store, max_var);
}

PVOID NTAPI HalAllocateCommonBuffer(PVOID adapter, ULONG length,
                                    PPHYSICAL_ADDRESS logical_addr,
                                    BOOLEAN cache_enabled)
{
  (void)adapter;
  (void)cache_enabled;
  if (!length || !logical_addr)
    return nullptr;
  PHYSICAL_ADDRESS highest = {.QuadPart = 0xFFFFFFFFFFFFFFFFll};
  PVOID buf = MmAllocateContiguousMemory(length, highest);
  if (!buf) {
    logical_addr->QuadPart = 0;
    return nullptr;
  }
  *logical_addr = MmGetPhysicalAddress(buf);
  return buf;
}

void NTAPI HalFreeCommonBuffer(PVOID adapter, ULONG length,
                               PHYSICAL_ADDRESS logical_addr, PVOID va,
                               BOOLEAN cache_enabled)
{
  (void)adapter;
  (void)length;
  (void)logical_addr;
  (void)cache_enabled;
  if (va)
    MmFreeContiguousMemory(va);
}

BOOLEAN NTAPI HalFlushCommonBuffer(PVOID adapter, ULONG length,
                                   PHYSICAL_ADDRESS logical_addr, PVOID va)
{
  (void)adapter;
  (void)length;
  (void)logical_addr;
  if (!va)
    return FALSE;
  KiMemoryBarrierFull();
  return TRUE;
}

PVOID NTAPI HalGetAdapter(PVOID description, PULONG registers)
{
  return IoGetDmaAdapter(nullptr, description, registers);
}

NTSTATUS NTAPI HalAllocateAdapterChannel(PVOID adapter, PVOID wcb,
                                         ULONG num_regs, PVOID exec_routine)
{
  (void)num_regs;
  if (!adapter || !wcb || !exec_routine)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

ULONG NTAPI HalReadDmaCounter(PVOID adapter)
{
  if (!adapter)
    return 0;
  return *(const ULONG *)adapter & 0xFFFFu;
}

PVOID NTAPI HalAllocateCrashDumpRegisters(PVOID adapter, PULONG num_regs)
{
  if (!adapter || !num_regs)
    return nullptr;
  *num_regs = 0;
  return nullptr;
}

NTSTATUS NTAPI HalAdjustResourceList(PVOID *resource_list)
{
  if (!resource_list)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HalAssignSlotResources(PUNICODE_STRING reg_path,
                                      PUNICODE_STRING driver_class,
                                      PDRIVER_OBJECT driver,
                                      PDEVICE_OBJECT device, ULONG bus_type,
                                      ULONG bus_number, ULONG slot_number,
                                      PVOID *allocated_resources)
{
  (void)reg_path;
  (void)driver_class;
  (void)driver;
  (void)device;
  (void)bus_type;
  (void)bus_number;
  (void)slot_number;
  if (!allocated_resources)
    return STATUS_INVALID_PARAMETER;
  *allocated_resources = nullptr;
  return STATUS_SUCCESS;
}

ULONG NTAPI HalGetInterruptVector(ULONG iface_type, ULONG bus_number,
                                  ULONG bus_level, ULONG bus_vector,
                                  PKIRQL irql_out, KAFFINITY *affinity_out)
{
  (void)iface_type;
  (void)bus_number;
  if (irql_out)
    *irql_out = (KIRQL)(bus_level > 15u ? 15u : bus_level);
  if (affinity_out)
    *affinity_out = 1ull;
  return (bus_vector & 0xFFu) + 0x30u;
}

ULONG NTAPI HalGetVectorInput(ULONG vector)
{
  return vector >= 0x30u ? (vector - 0x30u) : vector;
}

NTSTATUS NTAPI HalReportResourceUsage(void)
{
  __atomic_store_n(&HalInitialized, TRUE, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

void NTAPI HalPerformEndOfInterrupt(ULONG vector)
{
  HalEndOfInterrupt(vector);
}

void FASTCALL HalRequestSoftwareInterrupt(KIRQL irql)
{
  __atomic_or_fetch(&g_hal_sw_irq_mask, 1u << (irql & 15u), __ATOMIC_RELEASE);
}

void NTAPI HalSendSoftwareInterrupt(KAFFINITY target, KIRQL irql)
{
  (void)target;
  __atomic_or_fetch(&g_hal_sw_irq_mask, 1u << (irql & 15u), __ATOMIC_RELEASE);
}

void FASTCALL HalClearSoftwareInterrupt(KIRQL irql)
{
  __atomic_and_fetch(&g_hal_sw_irq_mask, ~(1u << (irql & 15u)),
                     __ATOMIC_RELEASE);
}

void NTAPI HalRequestIpi(KAFFINITY mask)
{
  if (mask)
    __atomic_add_fetch(&g_hal_ipi_count, 1, __ATOMIC_RELAXED);
}

void NTAPI HalRequestIpiSpecifyVector(KAFFINITY mask, ULONG vector)
{
  (void)vector;
  if (mask)
    __atomic_add_fetch(&g_hal_ipi_count, 1, __ATOMIC_RELAXED);
}

void NTAPI HalRequestClockInterrupt(ULONG vector, PVOID target)
{
  (void)vector;
  (void)target;
  __atomic_add_fetch(&g_hal_ipi_count, 1, __ATOMIC_RELAXED);
}

void NTAPI HalRequestDeferredRecoveryServiceInterrupt(void)
{
  __atomic_add_fetch(&g_hal_ipi_count, 1, __ATOMIC_RELAXED);
}

ULONG_PTR NTAPI HalSetProfileInterval(ULONG_PTR interval)
{
  if (interval < 1221u)
    interval = 1221u;
  if (interval > 10000000u)
    interval = 10000000u;
  __atomic_store_n(&HalProfileInterval, (ULONG)interval, __ATOMIC_RELEASE);
  return interval;
}

void NTAPI HalStartProfileInterrupt(ULONG source)
{
  (void)source;
  __atomic_store_n(&HalProfileActive, TRUE, __ATOMIC_RELEASE);
}

void NTAPI HalStopProfileInterrupt(ULONG source)
{
  (void)source;
  __atomic_store_n(&HalProfileActive, FALSE, __ATOMIC_RELEASE);
}

void NTAPI HalCalibratePerformanceCounter(volatile LONG *count,
                                          ULONG_PTR new_count)
{
  (void)new_count;
  if (count)
    __atomic_sub_fetch(count, 1, __ATOMIC_ACQ_REL);
  KiMemoryBarrierFull();
}

void NTAPI HalProcessorIdle(void)
{
  KiPause();
}

BOOLEAN NTAPI HalMakeBeep(ULONG frequency)
{
  if (frequency && (frequency < 20u || frequency > 20000u))
    return FALSE;
  return TRUE;
}

void NTAPI HalBugCheckSystem(PVOID record)
{
  KeBugCheckEx(0x9Cu, (ULONG_PTR)record, 0, 0, 0);
}

void NTAPI HalHandleMcheck(PVOID trap_frame, PVOID exception_frame)
{
  KeBugCheckEx(0x9Cu, (ULONG_PTR)trap_frame, (ULONG_PTR)exception_frame, 0, 0);
}

void NTAPI HalHandleNMI(PVOID nmi_info)
{
  if (!nmi_info)
    return;
  KiMemoryBarrierFull();
}

void NTAPI HalReturnToFirmware(ULONG routine)
{
  KeBugCheckEx(0x000000E2u, routine, 0, 0, 0);
}

NTSTATUS NTAPI HalEnumerateProcessors(PULONG count_out)
{
  if (!count_out)
    return STATUS_INVALID_PARAMETER;
  *count_out = HalBootInfo ? HalBootInfo->cpu_count : (ULONG)KeNumberProcessors;
  return STATUS_SUCCESS;
}

static volatile LONG g_hal_started_procs = 1;

BOOLEAN NTAPI HalStartNextProcessor(PVOID loader_block, PVOID proc_state)
{
  (void)loader_block;
  if (!proc_state)
    return FALSE;
  ULONG max_cpus =
      HalBootInfo ? HalBootInfo->cpu_count : (ULONG)KeNumberProcessors;
  LONG cur = __atomic_load_n(&g_hal_started_procs, __ATOMIC_ACQUIRE);
  if ((ULONG)cur >= max_cpus)
    return FALSE;
  __atomic_add_fetch(&g_hal_started_procs, 1, __ATOMIC_RELEASE);
  return TRUE;
}

NTSTATUS NTAPI HalStartDynamicProcessor(PVOID loader_block, PVOID proc_state,
                                        ULONG proc_num)
{
  (void)loader_block;
  if (!proc_state || proc_num >= MAXIMUM_PROCESSORS)
    return STATUS_INVALID_PARAMETER;
  return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI HalRegisterDynamicProcessor(ULONG proc_num, PVOID proc_info)
{
  if (!proc_info || proc_num >= MAXIMUM_PROCESSORS)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI HalInitSystem(ULONG phase, PVOID loader_block)
{
  (void)loader_block;
  if (phase <= 1u)
    __atomic_store_n(&HalInitialized, TRUE, __ATOMIC_RELEASE);
  return TRUE;
}

void NTAPI HalInitializeBios(ULONG phase, PVOID loader_block)
{
  (void)phase;
  (void)loader_block;
  (void)x86_bios_mem_get(FALSE);
}

void NTAPI HalInitializeOnResume(PVOID context)
{
  (void)context;
  __atomic_store_n(&HalInitialized, TRUE, __ATOMIC_RELEASE);
}

void NTAPI HalRegisterErrataCallbacks(PVOID callbacks)
{
  __atomic_store_n(&HalErrataCallbacks, callbacks, __ATOMIC_RELEASE);
}

void NTAPI HalSystemVectorDispatchEntry(ULONG vector, PVOID *dispatch,
                                        PVOID *flat_dispatch)
{
  (void)vector;
  if (dispatch)
    *dispatch = nullptr;
  if (flat_dispatch)
    *flat_dispatch = nullptr;
}

NTSTATUS NTAPI HalWheaUpdateCmciPolicy(ULONG policy)
{
  __atomic_store_n(&HalCmciPolicy, policy, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}
