#include <mime/ddk.h>

#define KD_PACKET_TIMED_OUT 1

/*
 * KdInitialize of kd 26300, the transport of a machine started without a debugger: the three phases of the start
 * fail, which tells the kernel nothing is on the other end. the phases after them are not known to it.
 */
NTSTATUS NTAPI KdInitialize(ULONG phase, PVOID loader_block, PVOID context)
{
    return phase <= 2 ? STATUS_UNSUCCESSFUL : STATUS_INVALID_PARAMETER;
}

/* going to sleep and waking up need nothing from a transport that has no device. */
NTSTATUS NTAPI KdPower(ULONG action, PVOID context)
{
    return action == 1 || action == 4 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

ULONG NTAPI KdReceivePacket(ULONG type, PVOID header, PVOID data, PULONG length, PVOID context)
{
    return KD_PACKET_TIMED_OUT;
}

void NTAPI KdSendPacket(ULONG type, PVOID header, PVOID data, PVOID context)
{
}

/* windows marks the library for the boot phase of the hibernation file here. this kernel has no such file. */
NTSTATUS NTAPI KdSetHiberRange(PVOID context)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
