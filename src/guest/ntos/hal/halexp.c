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

/*
 * the real mode emulator of video bioses, which windows sets up only on a machine whose firmware has one: the
 * machine is uefi without a compatibility module, so there is no transfer buffer and no call reaches a bios.
 */
NTSTATUS NTAPI x86BiosAllocateBuffer(PULONG size, PUSHORT segment, PUSHORT offset)
{
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI x86BiosFreeBuffer(USHORT segment, USHORT offset)
{
    return STATUS_INVALID_PARAMETER;
}

BOOLEAN NTAPI x86BiosCall(ULONG interrupt, PVOID registers)
{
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
