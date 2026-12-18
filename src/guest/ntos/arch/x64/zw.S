#include "mime_svc_nt.h"

/*
 * the Zw form of the services the kernel has no routine of its own for: the service of the nt table, called as a
 * driver calls it, with KernelMode as the previous mode and the stack arguments copied below, see KiZwBegin.
 */
    .text

    .p2align 4
    .seh_proc KiZwDispatch
KiZwDispatch:
    addq    $0x30, %rsp
    sti
    pushq   %rbx
    .seh_pushreg %rbx
    pushq   %rsi
    .seh_pushreg %rsi
    pushq   %rdi
    .seh_pushreg %rdi
    subq    $0xA0, %rsp
    .seh_stackalloc 0xA0
    .seh_endprologue
    /* the register arguments go to the caller's home space, the stack ones start past it. */
    movq    %rcx, 0xC0(%rsp)
    movq    %rdx, 0xC8(%rsp)
    movq    %r8, 0xD0(%rsp)
    movq    %r9, 0xD8(%rsp)
    movl    %eax, %ecx
    leaq    0x20(%rsp), %rdx
    call    KiZwBegin
    movq    %rax, %rdi
    movq    0x20(%rsp), %rbx            /* the previous mode in bl, the count of stack arguments in bh */
    movzbl  %bh, %ecx
    xorl    %edx, %edx
1:  cmpl    %ecx, %edx
    jae     2f
    movq    0xE0(%rsp,%rdx,8), %rax
    movq    %rax, 0x20(%rsp,%rdx,8)
    incl    %edx
    jmp     1b
2:  movq    0xC0(%rsp), %rcx
    movq    0xC8(%rsp), %rdx
    movq    0xD0(%rsp), %r8
    movq    0xD8(%rsp), %r9
    callq   *%rdi
    movq    %rax, %rsi
    movzbl  %bl, %ecx
    call    KiZwEnd
    movq    %rsi, %rax
    addq    $0xA0, %rsp
    popq    %rdi
    popq    %rsi
    popq    %rbx
    ret
    .seh_endproc

    .p2align 4
KiZwLinkage:
    ret

#define ZW(name)                                                                                                       \
    .globl Zw##name;                                                                                                   \
    .p2align 5;                                                                                                        \
    Zw##name:                                                                                                          \
    .byte 0x48, 0x8B, 0xC4;                                                                                            \
    cli;                                                                                                               \
    subq $0x10, %rsp;                                                                                                  \
    pushq %rax;                                                                                                        \
    pushfq;                                                                                                            \
    pushq $0x10;                                                                                                       \
    leaq KiZwLinkage(%rip), %rax;                                                                                      \
    pushq %rax;                                                                                                        \
    .byte 0xB8;                                                                                                        \
    .long MIME_SVC_Nt##name;                                                                                           \
    .byte 0xE9;                                                                                                        \
    .long KiZwDispatch - . - 4

ZW(AdjustPrivilegesToken)
ZW(AlertThread)
ZW(AllocateLocallyUniqueId)
ZW(AllocateVirtualMemoryEx)
ZW(AlpcAcceptConnectPort)
ZW(AlpcCancelMessage)
ZW(AlpcConnectPort)
ZW(AlpcConnectPortEx)
ZW(AlpcCreatePort)
ZW(AlpcCreatePortSection)
ZW(AlpcCreateResourceReserve)
ZW(AlpcCreateSectionView)
ZW(AlpcCreateSecurityContext)
ZW(AlpcDeletePortSection)
ZW(AlpcDeleteResourceReserve)
ZW(AlpcDeleteSectionView)
ZW(AlpcDeleteSecurityContext)
ZW(AlpcDisconnectPort)
ZW(AlpcOpenSenderProcess)
ZW(AlpcOpenSenderThread)
ZW(AlpcQueryInformation)
ZW(AlpcQueryInformationMessage)
ZW(AlpcSendWaitReceivePort)
ZW(AlpcSetInformation)
ZW(AssignProcessToJobObject)
ZW(AssociateWaitCompletionPacket)
ZW(CancelIoFile)
ZW(CancelIoFileEx)
ZW(CancelTimer)
ZW(CancelWaitCompletionPacket)
ZW(ClearEvent)
ZW(CommitComplete)
ZW(CommitEnlistment)
ZW(CommitRegistryTransaction)
ZW(CommitTransaction)
ZW(CompareTokens)
ZW(ConnectPort)
ZW(CreateCrossVmEvent)
ZW(CreateDirectoryObject)
ZW(CreateEnlistment)
ZW(CreateIoCompletion)
ZW(CreateJobObject)
ZW(CreateKeyTransacted)
ZW(CreatePartition)
ZW(CreateRegistryTransaction)
ZW(CreateResourceManager)
ZW(CreateSemaphore)
ZW(CreateSymbolicLinkObject)
ZW(CreateTimer)
ZW(CreateTransaction)
ZW(CreateTransactionManager)
ZW(CreateWaitCompletionPacket)
ZW(CreateWnfStateName)
ZW(DeleteFile)
ZW(DeleteWnfStateData)
ZW(DeleteWnfStateName)
ZW(DisplayString)
ZW(DuplicateObject)
ZW(DuplicateToken)
ZW(EnumerateTransactionObject)
ZW(FlushBuffersFileEx)
ZW(FlushInstructionCache)
ZW(FlushVirtualMemory)
ZW(FsControlFile)
ZW(GetCachedSigningLevel)
ZW(GetNextProcess)
ZW(GetNextThread)
ZW(GetNotificationResourceManager)
ZW(GetWriteWatch)
ZW(ImpersonateAnonymousToken)
ZW(InitiatePowerAction)
ZW(IsProcessInJob)
ZW(LoadKey)
ZW(LoadKeyEx)
ZW(LockFile)
ZW(LockVirtualMemory)
ZW(MakeTemporaryObject)
ZW(ManagePartition)
ZW(MapViewOfSectionEx)
ZW(NotifyChangeDirectoryFile)
ZW(NotifyChangeDirectoryFileEx)
ZW(NotifyChangeKey)
ZW(OpenEnlistment)
ZW(OpenEvent)
ZW(OpenJobObject)
ZW(OpenKeyTransacted)
ZW(OpenKeyTransactedEx)
ZW(OpenPartition)
ZW(OpenProcess)
ZW(OpenProcessToken)
ZW(OpenProcessTokenEx)
ZW(OpenRegistryTransaction)
ZW(OpenResourceManager)
ZW(OpenSymbolicLinkObject)
ZW(OpenThreadToken)
ZW(OpenThreadTokenEx)
ZW(OpenTimer)
ZW(OpenTransaction)
ZW(OpenTransactionManager)
ZW(PowerInformation)
ZW(PrePrepareComplete)
ZW(PrePrepareEnlistment)
ZW(PrepareComplete)
ZW(PrepareEnlistment)
ZW(PropagationComplete)
ZW(PropagationFailed)
ZW(ProtectVirtualMemory)
ZW(PulseEvent)
ZW(QueryDefaultLocale)
ZW(QueryDefaultUILanguage)
ZW(QueryDirectoryFileEx)
ZW(QueryEaFile)
ZW(QueryFullAttributesFile)
ZW(QueryInformationByName)
ZW(QueryInformationEnlistment)
ZW(QueryInformationJobObject)
ZW(QueryInformationProcess)
ZW(QueryInformationResourceManager)
ZW(QueryInformationToken)
ZW(QueryInformationTransaction)
ZW(QueryInformationTransactionManager)
ZW(QueryInstallUILanguage)
ZW(QueryLicenseValue)
ZW(QueryObject)
ZW(QueryQuotaInformationFile)
ZW(QuerySection)
ZW(QuerySecurityAttributesToken)
ZW(QuerySecurityPolicy)
ZW(QuerySymbolicLinkObject)
ZW(QuerySystemEnvironmentValueEx)
ZW(QuerySystemInformationEx)
ZW(QueryTimerResolution)
ZW(QueryVirtualMemory)
ZW(QueryVolumeInformationFile)
ZW(QueryWnfStateData)
ZW(QueryWnfStateNameInformation)
ZW(ReadOnlyEnlistment)
ZW(RecoverEnlistment)
ZW(RecoverResourceManager)
ZW(RecoverTransactionManager)
ZW(ReleaseSemaphore)
ZW(RemoveIoCompletion)
ZW(RemoveIoCompletionEx)
ZW(ResetEvent)
ZW(ResetWriteWatch)
ZW(ResumeThread)
ZW(RollbackComplete)
ZW(RollbackEnlistment)
ZW(RollbackRegistryTransaction)
ZW(RollbackTransaction)
ZW(SetCachedSigningLevel)
ZW(SetEaFile)
ZW(SetInformationEnlistment)
ZW(SetInformationFile)
ZW(SetInformationJobObject)
ZW(SetInformationKey)
ZW(SetInformationObject)
ZW(SetInformationProcess)
ZW(SetInformationResourceManager)
ZW(SetInformationThread)
ZW(SetInformationToken)
ZW(SetInformationTransaction)
ZW(SetInformationVirtualMemory)
ZW(SetIoCompletion)
ZW(SetIoCompletionEx)
ZW(SetQuotaInformationFile)
ZW(SetSystemEnvironmentValueEx)
ZW(SetSystemInformation)
ZW(SetTimer)
ZW(SetTimerEx)
ZW(SetTimerResolution)
ZW(SetVolumeInformationFile)
ZW(SuspendThread)
ZW(SystemDebugControl)
ZW(TerminateJobObject)
ZW(TraceEvent)
ZW(UnloadKey)
ZW(UnloadKey2)
ZW(UnloadKeyEx)
ZW(UnlockFile)
ZW(UnlockVirtualMemory)
ZW(UpdateWnfStateData)
ZW(WaitForMultipleObjects)
ZW(YieldExecution)
ZW(AccessCheckAndAuditAlarm)
ZW(AddBootEntry)
ZW(AddDriverEntry)
ZW(CloseObjectAuditAlarm)
ZW(CreateCpuPartition)
ZW(CreateProcessEx)
ZW(CreateProfileEx)
ZW(CreateSectionEx)
ZW(DeleteBootEntry)
ZW(DeleteDriverEntry)
ZW(EnumerateBootEntries)
ZW(EnumerateDriverEntries)
ZW(LockProductActivationKeys)
ZW(ModifyBootEntry)
ZW(ModifyDriverEntry)
ZW(NotifyChangeSession)
ZW(OpenCpuPartition)
ZW(OpenSession)
ZW(QueryBootEntryOrder)
ZW(QueryBootOptions)
ZW(QueryDriverEntryOrder)
ZW(QueryInformationCpuPartition)
ZW(QueryIntervalProfile)
ZW(RenameKey)
ZW(ReplaceKey)
ZW(RequestPort)
ZW(RequestWaitReplyPort)
ZW(RestoreKey)
ZW(SaveKey)
ZW(SaveKeyEx)
ZW(SetBootEntryOrder)
ZW(SetBootOptions)
ZW(SetDriverEntryOrder)
ZW(SetInformationCpuPartition)
ZW(SetIntervalProfile)
ZW(SetSystemTime)
ZW(StartProfile)
ZW(StopProfile)
ZW(TranslateFilePath)
