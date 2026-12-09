#include "../ntos.h"

#define PCW_SERVICE_KEY L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\pcw"
#define REG_DWORD 4
#define STATUS_OBJECT_TYPE_MISMATCH_ ((NTSTATUS)0xC0000024L)

/*
 * the counters of the kernel are served by pcw.sys, the extension host windows calls the Pcw routines through. mime
 * loads no such host, so every call takes the path windows takes without it: ExpPcwDisabledStatus, which reads the
 * start of the pcw service once. a service that is not a boot one means counters are off and the calls succeed with
 * no registration; a boot one, or no service at all, means the host is missing and they are not implemented.
 */
#define PCW_STATE_UNKNOWN 0
#define PCW_STATE_DISABLED 1
#define PCW_STATE_MISSING 2

static volatile LONG g_state;

typedef struct PCW_START_QUERY {
    ULONG Start;
    NTSTATUS Status;
} PCW_START_QUERY;

static void start_value(PVOID context, PCWSTR name, ULONG name_chars, ULONG type, const void *data, ULONG length)
{
    PCW_START_QUERY *q = context;
    static const WCHAR start[] = L"Start";
    if (name_chars != RTL_NUMBER_OF(start) - 1)
        return;
    for (ULONG i = 0; i < name_chars; i++)
        if ((name[i] | 0x20) != (start[i] | 0x20))
            return;
    if (type != REG_DWORD || length != sizeof(ULONG)) {
        q->Status = STATUS_OBJECT_TYPE_MISMATCH_;
        return;
    }
    memcpy(&q->Start, data, sizeof(ULONG));
}

static NTSTATUS disabled_status(void)
{
    LONG state = g_state;
    if (state == PCW_STATE_UNKNOWN) {
        /* a value that is missing reads as the default of 0xFFFFFFFF, a key that is missing leaves 0. */
        PCW_START_QUERY q = {.Start = 0xFFFFFFFF, .Status = STATUS_SUCCESS};
        if (!NT_SUCCESS(CmEnumerateValues(PCW_SERVICE_KEY, start_value, &q)))
            q.Start = 0;
        if (!NT_SUCCESS(q.Status))
            return q.Status;
        state = q.Start ? PCW_STATE_DISABLED : PCW_STATE_MISSING;
        g_state = state;
    }
    return state == PCW_STATE_DISABLED ? STATUS_SUCCESS : STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI PcwRegister(PVOID *registration, PVOID info)
{
    (void)info;
    *registration = nullptr;
    return disabled_status();
}

void NTAPI PcwUnregister(PVOID registration)
{
    (void)registration;
}

NTSTATUS NTAPI PcwCreateInstance(PVOID *instance, PVOID registration, PCUNICODE_STRING name, ULONG count, PVOID data)
{
    (void)registration, (void)name, (void)count, (void)data;
    *instance = nullptr;
    return disabled_status();
}

void NTAPI PcwCloseInstance(PVOID instance)
{
    (void)instance;
}

/* a buffer only exists inside the query callback of a registration, which mime never makes. */
NTSTATUS NTAPI PcwAddInstance(PVOID buffer, PCUNICODE_STRING name, ULONG id, ULONG count, PVOID data)
{
    (void)buffer, (void)name, (void)id, (void)count, (void)data;
    return disabled_status();
}
