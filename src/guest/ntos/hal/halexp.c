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
