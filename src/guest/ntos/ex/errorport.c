/*
 * the error port of windows error reporting. the kernel makes \KernelObjects\SystemErrorPortReady, a notification event
 * as DbgkpInitializePhase1SiloState does; WerSvc names its port through SystemErrorPortInformation once it
 * listens and sets the event, and ntdll's SendMessageToWERService waits on it before it connects.
 */
#include "../ntos.h"
#include "../se/se.h"
#include <mime/ntrtlsec.h>

static WCHAR g_port[128];
static FAST_MUTEX g_lock;
static PKEVENT g_ready;
static HANDLE g_owner; /* the process that named the port, whose own errors are not sent to it. */
static PVOID g_hard_error_port;
static PEPROCESS g_hard_error_process;

extern POBJECT_TYPE ExAlpcPortType;

NTSTATUS NTAPI NtAlpcConnectPort(PHANDLE handle, PUNICODE_STRING port_name, POBJECT_ATTRIBUTES attributes,
                                 PVOID port_attributes, ULONG flags, PVOID required_sid, PVOID message,
                                 PSIZE_T length, PVOID out_attributes, PVOID in_attributes, PLARGE_INTEGER timeout);
NTSTATUS NTAPI NtAlpcSendWaitReceivePort(HANDLE handle, ULONG flags, PVOID send, PVOID send_attributes,
                                         PVOID receive_buffer, PSIZE_T length, PVOID receive_attributes,
                                         PLARGE_INTEGER timeout);

void ExpInitializeErrorPort(void)
{
    static const UCHAR world[] = {1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
    static const UCHAR system[] = {1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
    static const UCHAR admins[] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 32, 2, 0, 0};
    ExInitializeFastMutex(&g_lock);
    UCHAR acl[128];
    SECURITY_DESCRIPTOR sd;
    RtlCreateAcl((PACL)acl, sizeof(acl), 2);
    RtlAddAccessAllowedAce((PACL)acl, 2, READ_CONTROL | SYNCHRONIZE | EVENT_QUERY_STATE, (PSID)world);
    RtlAddAccessAllowedAce((PACL)acl, 2, EVENT_ALL_ACCESS, (PSID)admins);
    RtlAddAccessAllowedAce((PACL)acl, 2, EVENT_ALL_ACCESS, (PSID)system);
    RtlCreateSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(&sd, TRUE, (PACL)acl, FALSE);
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"\\KernelObjects\\SystemErrorPortReady");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_PERMANENT, nullptr, &sd);
    HANDLE handle;
    if (NT_SUCCESS(ZwCreateEvent(&handle, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE))) {
        ObReferenceHandle(handle, ExEventType, KernelMode, (PVOID *)&g_ready, nullptr);
        ZwClose(handle);
    } else
        KiLogPrintf("dbgk: \\KernelObjects\\SystemErrorPortReady is not made");
}

/* SystemErrorPortInformation: the name of the port, as DbgkRegisterErrorPort checks it. it takes the tcb privilege. */
NTSTATUS ExpSetErrorPort(PVOID info, ULONG length)
{
    if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, KeGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;
    if (!length || (length & 1) || length > 0xFFFF)
        return STATUS_INVALID_PARAMETER;
    if (length > sizeof(g_port) - sizeof(WCHAR))
        return STATUS_NAME_TOO_LONG;
    WCHAR name[RTL_NUMBER_OF(g_port)] = {};
    if (!NT_SUCCESS(KiCopyFromUser(name, info, length)))
        return STATUS_ACCESS_VIOLATION;
    ExAcquireFastMutex(&g_lock);
    memcpy(g_port, name, sizeof(g_port));
    g_owner = PsGetCurrentProcessId();
    ExReleaseFastMutex(&g_lock);
    return STATUS_SUCCESS;
}

#define ALPC_MSGFLG_SYNC_REQUEST_ 0x20000
#define LPC_EXCEPTION_ 7
#define LPC_KERNELMODE_MESSAGE_ 0x8000
#define DBGKM_ERROR_REPORT_API 7
#define ERROR_MESSAGE_SIZE 0x110
#define ERROR_MESSAGE_FLAGS 0x108

/*
 * DbgkpSendErrorMessage: WerSvc is started as DbgkpStartSystemErrorHandler starts it, with the event of its trigger
 * provider, then the DBGKM_APIMSG of DbgKmErrorReportApi goes to its port and the thread waits for the answer.
 */
void DbgkReportError(PEXCEPTION_RECORD record)
{
    static const GUID wer_trigger = {0xe46eead8, 0x0c54, 0x4489, {0x98, 0x98, 0x8f, 0xa7, 0x9d, 0x05, 0x9e, 0x0e}};
    PEPROCESS process = PsCurrentProcess();
    if (!g_ready || process->SystemProcess)
        return;
    /* as DbgkpStartSystemErrorHandler: WNF_WER_SERVICE_START is updated when it has subscribers, then the event. */
    static const WNF_STATE_NAME wer_start = {{0xA3BC0875, 0x41940B3A}};
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    ULONG subscribers = 0;
    if (NT_SUCCESS(NtQueryWnfStateNameInformation(&wer_start, WnfInfoSubscribersPresent, nullptr, &subscribers,
                                                  sizeof(subscribers))) &&
        subscribers)
        NtUpdateWnfStateData(&wer_start, nullptr, 0, nullptr, nullptr, 0, 0);
    t->PreviousMode = old;
    EtwWriteProviderEvent(&wer_trigger);
    /* the start timeout of SystemErrorPortTimeouts. */
    LARGE_INTEGER wait = {.QuadPart = -15000ll * 10000};
    if (KeWaitForSingleObject(g_ready, Executive, KernelMode, FALSE, &wait) != STATUS_SUCCESS)
        return;
    WCHAR port[RTL_NUMBER_OF(g_port)];
    ExAcquireFastMutex(&g_lock);
    memcpy(port, g_port, sizeof(port));
    BOOLEAN own = g_owner == PsGetCurrentProcessId();
    ExReleaseFastMutex(&g_lock);
    if (!port[0] || own)
        return;
    t->PreviousMode = KernelMode;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, port);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE connection = nullptr;
    LARGE_INTEGER timeout = {.QuadPart = -10000ll * 10000};
    NTSTATUS status = NtAlpcConnectPort(&connection, &name, &oa, nullptr, ALPC_MSGFLG_SYNC_REQUEST_, nullptr, nullptr,
                                        nullptr, nullptr, nullptr, &timeout);
    if (NT_SUCCESS(status)) {
        UCHAR message[ERROR_MESSAGE_SIZE] = {}, reply[ERROR_MESSAGE_SIZE + 0x40] = {};
        *(PUSHORT)message = ERROR_MESSAGE_SIZE - 0x28;
        *(PUSHORT)(message + 2) = ERROR_MESSAGE_SIZE;
        *(PUSHORT)(message + 4) = LPC_KERNELMODE_MESSAGE_ | LPC_EXCEPTION_;
        *(PULONG)(message + 0x28) = DBGKM_ERROR_REPORT_API;
        *(PULONG)(message + 0x2C) = 0x80010001; /* DBG_EXCEPTION_NOT_HANDLED */
        memcpy(message + 0x30, record, sizeof(EXCEPTION_RECORD));
        if (PspIsWow64Process(process))
            *(PULONG)(message + ERROR_MESSAGE_FLAGS) = 2;
        SIZE_T length = sizeof(reply);
        NtAlpcSendWaitReceivePort(connection, ALPC_MSGFLG_SYNC_REQUEST_, message, nullptr, reply, &length, nullptr,
                                  nullptr);
        ZwClose(connection);
    }
    t->PreviousMode = old;
}

NTSTATUS NTAPI NtSetDefaultHardErrorPort(HANDLE default_hard_error_port)
{
  if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, KeGetPreviousMode()))
    return STATUS_PRIVILEGE_NOT_HELD;

  PVOID port = nullptr;
  NTSTATUS status = ObReferenceHandle(default_hard_error_port, ExAlpcPortType,
                                      KeGetPreviousMode(), &port, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  PEPROCESS current = PsCurrentProcess();
  ObReferenceObject(current);

  ExAcquireFastMutex(&g_lock);
  PVOID old_port = g_hard_error_port;
  PEPROCESS old_process = g_hard_error_process;
  g_hard_error_port = port;
  g_hard_error_process = current;
  ExReleaseFastMutex(&g_lock);

  if (old_port)
    ObDereferenceObject(old_port);
  if (old_process)
    ObDereferenceObject(old_process);

  return STATUS_SUCCESS;
}
