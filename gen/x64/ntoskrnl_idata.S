/*
 * what the file binds an import of an extension that may be missing to, and what the guard pointers name while
 * nothing enforces control flow guard.
 */
    .text
    .p2align 4, 0xCC
KiExtensionNothing:
    retq    $0
    .p2align 4, 0xCC
KiExtensionNotImplemented:
    movl    $0xC00000BB, %eax
    retq
    .p2align 4, 0xCC
KiExtensionFalse:
    xorb    %al, %al
    retq
    .p2align 4, 0xCC
KiExtensionZero:
    xorl    %eax, %eax
    retq
    .p2align 4, 0xCC
KiGuardDispatchNothing:
    jmpq    *%rax
    .p2align 4, 0xCC
KiGuardXfgDispatchNothing:
    jmpq    *__guard_dispatch_icall_fptr(%rip)

/* the system services that live in another image: the service table reaches each through its import. */
    .p2align 4, 0xCC
    .globl  NtCommitComplete
NtCommitComplete:
    jmpq    *__imp_NtCommitComplete(%rip)
    .p2align 4, 0xCC
    .globl  NtCommitEnlistment
NtCommitEnlistment:
    jmpq    *__imp_NtCommitEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtCommitTransaction
NtCommitTransaction:
    jmpq    *__imp_NtCommitTransaction(%rip)
    .p2align 4, 0xCC
    .globl  NtCreateEnlistment
NtCreateEnlistment:
    jmpq    *__imp_NtCreateEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtCreateResourceManager
NtCreateResourceManager:
    jmpq    *__imp_NtCreateResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  NtCreateTransaction
NtCreateTransaction:
    jmpq    *__imp_NtCreateTransaction(%rip)
    .p2align 4, 0xCC
    .globl  NtCreateTransactionManager
NtCreateTransactionManager:
    jmpq    *__imp_NtCreateTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtEnumerateTransactionObject
NtEnumerateTransactionObject:
    jmpq    *__imp_NtEnumerateTransactionObject(%rip)
    .p2align 4, 0xCC
    .globl  NtFreezeTransactions
NtFreezeTransactions:
    jmpq    *__imp_NtFreezeTransactions(%rip)
    .p2align 4, 0xCC
    .globl  NtGetNotificationResourceManager
NtGetNotificationResourceManager:
    jmpq    *__imp_NtGetNotificationResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  NtOpenEnlistment
NtOpenEnlistment:
    jmpq    *__imp_NtOpenEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtOpenResourceManager
NtOpenResourceManager:
    jmpq    *__imp_NtOpenResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  NtOpenTransaction
NtOpenTransaction:
    jmpq    *__imp_NtOpenTransaction(%rip)
    .p2align 4, 0xCC
    .globl  NtOpenTransactionManager
NtOpenTransactionManager:
    jmpq    *__imp_NtOpenTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtPrePrepareComplete
NtPrePrepareComplete:
    jmpq    *__imp_NtPrePrepareComplete(%rip)
    .p2align 4, 0xCC
    .globl  NtPrePrepareEnlistment
NtPrePrepareEnlistment:
    jmpq    *__imp_NtPrePrepareEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtPrepareComplete
NtPrepareComplete:
    jmpq    *__imp_NtPrepareComplete(%rip)
    .p2align 4, 0xCC
    .globl  NtPrepareEnlistment
NtPrepareEnlistment:
    jmpq    *__imp_NtPrepareEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtPropagationComplete
NtPropagationComplete:
    jmpq    *__imp_NtPropagationComplete(%rip)
    .p2align 4, 0xCC
    .globl  NtPropagationFailed
NtPropagationFailed:
    jmpq    *__imp_NtPropagationFailed(%rip)
    .p2align 4, 0xCC
    .globl  NtQueryInformationEnlistment
NtQueryInformationEnlistment:
    jmpq    *__imp_NtQueryInformationEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtQueryInformationResourceManager
NtQueryInformationResourceManager:
    jmpq    *__imp_NtQueryInformationResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  NtQueryInformationTransaction
NtQueryInformationTransaction:
    jmpq    *__imp_NtQueryInformationTransaction(%rip)
    .p2align 4, 0xCC
    .globl  NtQueryInformationTransactionManager
NtQueryInformationTransactionManager:
    jmpq    *__imp_NtQueryInformationTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtReadOnlyEnlistment
NtReadOnlyEnlistment:
    jmpq    *__imp_NtReadOnlyEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtRecoverEnlistment
NtRecoverEnlistment:
    jmpq    *__imp_NtRecoverEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtRecoverResourceManager
NtRecoverResourceManager:
    jmpq    *__imp_NtRecoverResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  NtRecoverTransactionManager
NtRecoverTransactionManager:
    jmpq    *__imp_NtRecoverTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtRegisterProtocolAddressInformation
NtRegisterProtocolAddressInformation:
    jmpq    *__imp_NtRegisterProtocolAddressInformation(%rip)
    .p2align 4, 0xCC
    .globl  NtRenameTransactionManager
NtRenameTransactionManager:
    jmpq    *__imp_NtRenameTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtRollbackComplete
NtRollbackComplete:
    jmpq    *__imp_NtRollbackComplete(%rip)
    .p2align 4, 0xCC
    .globl  NtRollbackEnlistment
NtRollbackEnlistment:
    jmpq    *__imp_NtRollbackEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtRollbackTransaction
NtRollbackTransaction:
    jmpq    *__imp_NtRollbackTransaction(%rip)
    .p2align 4, 0xCC
    .globl  NtRollforwardTransactionManager
NtRollforwardTransactionManager:
    jmpq    *__imp_NtRollforwardTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtSetInformationEnlistment
NtSetInformationEnlistment:
    jmpq    *__imp_NtSetInformationEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  NtSetInformationResourceManager
NtSetInformationResourceManager:
    jmpq    *__imp_NtSetInformationResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  NtSetInformationTransaction
NtSetInformationTransaction:
    jmpq    *__imp_NtSetInformationTransaction(%rip)
    .p2align 4, 0xCC
    .globl  NtSetInformationTransactionManager
NtSetInformationTransactionManager:
    jmpq    *__imp_NtSetInformationTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  NtSinglePhaseReject
NtSinglePhaseReject:
    jmpq    *__imp_NtSinglePhaseReject(%rip)
    .p2align 4, 0xCC
    .globl  NtThawTransactions
NtThawTransactions:
    jmpq    *__imp_NtThawTransactions(%rip)

/* the linker folds a section named .idata into .rdata, so the image tool names this one. */
    .section IDATA,"dr"

/* the addresses. */
.Laddress5:
    .globl  __imp_VidScreenToBufferBlt
__imp_VidScreenToBufferBlt:
    .long   .Lname123@IMGREL, 0
    .globl  __imp_VidResetDisplay
__imp_VidResetDisplay:
    .long   .Lname124@IMGREL, 0
    .globl  __imp_VidBitBltEx
__imp_VidBitBltEx:
    .long   .Lname125@IMGREL, 0
    .globl  __imp_VidDisplayString
__imp_VidDisplayString:
    .long   .Lname126@IMGREL, 0
    .globl  __imp_VidInitialize
__imp_VidInitialize:
    .long   .Lname127@IMGREL, 0
    .globl  __imp_VidSetScrollRegion
__imp_VidSetScrollRegion:
    .long   .Lname128@IMGREL, 0
    .globl  __imp_VidSetTextColor
__imp_VidSetTextColor:
    .long   .Lname129@IMGREL, 0
    .globl  __imp_VidCleanUp
__imp_VidCleanUp:
    .long   .Lname130@IMGREL, 0
    .globl  __imp_VidBufferToScreenBlt
__imp_VidBufferToScreenBlt:
    .long   .Lname131@IMGREL, 0
    .globl  __imp_VidSolidColorFill
__imp_VidSolidColorFill:
    .long   .Lname132@IMGREL, 0
    .globl  __imp_VidBitBlt
__imp_VidBitBlt:
    .long   .Lname133@IMGREL, 0
    .quad   0
.Laddress18:
    .globl  __imp_CiInitialize
__imp_CiInitialize:
    .long   .Lname199@IMGREL, 0
    .quad   0
.Laddress4:
    .globl  __imp_PshedAllocateMemory
__imp_PshedAllocateMemory:
    .long   .Lname92@IMGREL, 0
    .globl  __imp_PshedGetBootErrorPacket
__imp_PshedGetBootErrorPacket:
    .long   .Lname93@IMGREL, 0
    .globl  __imp_PshedInitialize
__imp_PshedInitialize:
    .long   .Lname94@IMGREL, 0
    .globl  __imp_PshedGetAllErrorSources
__imp_PshedGetAllErrorSources:
    .long   .Lname95@IMGREL, 0
    .globl  __imp_PshedAttemptErrorRecovery
__imp_PshedAttemptErrorRecovery:
    .long   .Lname96@IMGREL, 0
    .globl  __imp_PshedWriteErrorRecord
__imp_PshedWriteErrorRecord:
    .long   .Lname97@IMGREL, 0
    .globl  __imp_PshedBugCheckSystem
__imp_PshedBugCheckSystem:
    .long   .Lname98@IMGREL, 0
    .globl  __imp_PshedFinalizeErrorRecord
__imp_PshedFinalizeErrorRecord:
    .long   .Lname99@IMGREL, 0
    .globl  __imp_PshedSetHalEnlightenments
__imp_PshedSetHalEnlightenments:
    .long   .Lname100@IMGREL, 0
    .globl  __imp_PshedClearErrorRecord
__imp_PshedClearErrorRecord:
    .long   .Lname101@IMGREL, 0
    .globl  __imp_PshedArePluginsPresent
__imp_PshedArePluginsPresent:
    .long   .Lname102@IMGREL, 0
    .globl  __imp_PshedTranslatePhysicalAddress
__imp_PshedTranslatePhysicalAddress:
    .long   .Lname103@IMGREL, 0
    .globl  __imp_PshedTranslateDimmAddress
__imp_PshedTranslateDimmAddress:
    .long   .Lname104@IMGREL, 0
    .globl  __imp_PshedEnableErrorSource
__imp_PshedEnableErrorSource:
    .long   .Lname105@IMGREL, 0
    .globl  __imp_PshedDoPluginCtl
__imp_PshedDoPluginCtl:
    .long   .Lname106@IMGREL, 0
    .globl  __imp_PshedDisableErrorSource
__imp_PshedDisableErrorSource:
    .long   .Lname107@IMGREL, 0
    .globl  __imp_PshedGetInjectionCapabilities
__imp_PshedGetInjectionCapabilities:
    .long   .Lname108@IMGREL, 0
    .globl  __imp_PshedInjectError
__imp_PshedInjectError:
    .long   .Lname109@IMGREL, 0
    .globl  __imp_PshedSetErrorSourceInfo
__imp_PshedSetErrorSourceInfo:
    .long   .Lname110@IMGREL, 0
    .globl  __imp_PshedMarkHiberPhase
__imp_PshedMarkHiberPhase:
    .long   .Lname111@IMGREL, 0
    .globl  __imp_PshedReadErrorRecord
__imp_PshedReadErrorRecord:
    .long   .Lname112@IMGREL, 0
    .globl  __imp_PshedGetMemoryDetails
__imp_PshedGetMemoryDetails:
    .long   .Lname113@IMGREL, 0
    .globl  __imp_PshedFreeMemory
__imp_PshedFreeMemory:
    .long   .Lname114@IMGREL, 0
    .globl  __imp_PshedInitProc
__imp_PshedInitProc:
    .long   .Lname115@IMGREL, 0
    .globl  __imp_PshedIsSystemWheaEnabled
__imp_PshedIsSystemWheaEnabled:
    .long   .Lname116@IMGREL, 0
    .globl  __imp_PshedInitGlobal
__imp_PshedInitGlobal:
    .long   .Lname117@IMGREL, 0
    .globl  __imp_PshedInitAvailable
__imp_PshedInitAvailable:
    .long   .Lname118@IMGREL, 0
    .globl  __imp_PshedGetErrorSourceInfo
__imp_PshedGetErrorSourceInfo:
    .long   .Lname119@IMGREL, 0
    .globl  __imp_PshedRetrieveErrorInfo
__imp_PshedRetrieveErrorInfo:
    .long   .Lname120@IMGREL, 0
    .globl  __imp_PshedAddToDefectList
__imp_PshedAddToDefectList:
    .long   .Lname121@IMGREL, 0
    .globl  __imp_PshedDoPfa
__imp_PshedDoPfa:
    .long   .Lname122@IMGREL, 0
    .quad   0
.Laddress20:
    .globl  __imp_BCryptExportKey
__imp_BCryptExportKey:
    .long   .Lname207@IMGREL, 0
    .quad   0
.Laddress3:
    .globl  __imp_AccelDestroyOffloadWorkspace
__imp_AccelDestroyOffloadWorkspace:
    .quad   KiExtensionNothing
    .globl  __imp_AccelInitializeOffloadWorkspace
__imp_AccelInitializeOffloadWorkspace:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelAcquireResourcesAsync
__imp_AccelAcquireResourcesAsync:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelCloseResource
__imp_AccelCloseResource:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelShareAddressSpaceWithResource
__imp_AccelShareAddressSpaceWithResource:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelEnumAccelerators
__imp_AccelEnumAccelerators:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelQueryResourceInformation
__imp_AccelQueryResourceInformation:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelStopSharingAddressSpaceWithResource
__imp_AccelStopSharingAddressSpaceWithResource:
    .quad   KiExtensionNotImplemented
    .globl  __imp_AccelAcquireResourcesSync
__imp_AccelAcquireResourcesSync:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress17:
    .globl  __imp_ClfsReadNextLogRecord
__imp_ClfsReadNextLogRecord:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsTerminateReadLog
__imp_ClfsTerminateReadLog:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsWriteRestartArea
__imp_ClfsWriteRestartArea:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsDeleteLogByPointer
__imp_ClfsDeleteLogByPointer:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsDeleteMarshallingArea
__imp_ClfsDeleteMarshallingArea:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsLsnEqual
__imp_ClfsLsnEqual:
    .quad   KiExtensionFalse
    .globl  __imp_ClfsLsnInvalid
__imp_ClfsLsnInvalid:
    .quad   KiExtensionFalse
    .globl  __imp_ClfsFlushToLsn
__imp_ClfsFlushToLsn:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsLsnContainer
__imp_ClfsLsnContainer:
    .quad   KiExtensionZero
    .globl  __imp_ClfsLsnLess
__imp_ClfsLsnLess:
    .quad   KiExtensionFalse
    .globl  __imp_ClfsCreateMarshallingArea
__imp_ClfsCreateMarshallingArea:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsAddLogContainer
__imp_ClfsAddLogContainer:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsLsnDifference
__imp_ClfsLsnDifference:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsReadRestartArea
__imp_ClfsReadRestartArea:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsGetLogFileInformation
__imp_ClfsGetLogFileInformation:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsMgmtDeregisterManagedClient
__imp_ClfsMgmtDeregisterManagedClient:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsCloseLogFileObject
__imp_ClfsCloseLogFileObject:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsMgmtInstallPolicy
__imp_ClfsMgmtInstallPolicy:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsMgmtRegisterManagedClient
__imp_ClfsMgmtRegisterManagedClient:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsCreateLogFile
__imp_ClfsCreateLogFile:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsReadLogRecord
__imp_ClfsReadLogRecord:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ClfsReserveAndAppendLog
__imp_ClfsReserveAndAppendLog:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress6:
    .globl  __imp_ClipSpInitialize
__imp_ClipSpInitialize:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress21:
    .globl  __imp_CimfsSetBootInformation
__imp_CimfsSetBootInformation:
    .quad   KiExtensionNotImplemented
    .globl  __imp_CimfsMountBootVolume
__imp_CimfsMountBootVolume:
    .quad   KiExtensionNotImplemented
    .globl  __imp_CompositefsSetBootInformation
__imp_CompositefsSetBootInformation:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress8:
    .globl  __imp_CmSetInitMachineConfig
__imp_CmSetInitMachineConfig:
    .quad   KiExtensionNotImplemented
    .globl  __imp_CmCompleteInitMachineConfig
__imp_CmCompleteInitMachineConfig:
    .quad   KiExtensionNothing
    .quad   0
.Laddress11:
    .globl  __imp_QueryUpdateFileEaAllowedExt
__imp_QueryUpdateFileEaAllowedExt:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress9:
    .globl  __imp_KsrInitSystem
__imp_KsrInitSystem:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrMdlToMemoryRuns
__imp_KsrMdlToMemoryRuns:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrClaimPersistedMemory
__imp_KsrClaimPersistedMemory:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrCleanupPageDatabase
__imp_KsrCleanupPageDatabase:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrInitPageDatabase
__imp_KsrInitPageDatabase:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrFreePersistedMemory
__imp_KsrFreePersistedMemory:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrPersistMemoryWithMetadata
__imp_KsrPersistMemoryWithMetadata:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrGetFirmwareInformation
__imp_KsrGetFirmwareInformation:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrFreePersistedMemoryBlock
__imp_KsrFreePersistedMemoryBlock:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrQueryMetadata
__imp_KsrQueryMetadata:
    .quad   KiExtensionNotImplemented
    .globl  __imp_KsrEnumeratePersistedMemory
__imp_KsrEnumeratePersistedMemory:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress0:
    .globl  __imp_PsGetProcessParameterOverrides
__imp_PsGetProcessParameterOverrides:
    .quad   KiExtensionNothing
    .globl  __imp_PsDestroyProcessParameterOverrides
__imp_PsDestroyProcessParameterOverrides:
    .quad   KiExtensionNothing
    .quad   0
.Laddress15:
    .globl  __imp_ExpInitializeRunLevel0
__imp_ExpInitializeRunLevel0:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress16:
    .globl  __imp_ExpInitializeStateSeparationPhase1
__imp_ExpInitializeStateSeparationPhase1:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ExpInitializeStateSeparationPhase2
__imp_ExpInitializeStateSeparationPhase2:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ExpInitializeStateSeparationPhase0
__imp_ExpInitializeStateSeparationPhase0:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress2:
    .globl  __imp_TmIsKTMCommitCoordinator
__imp_TmIsKTMCommitCoordinator:
    .quad   KiExtensionFalse
    .globl  __imp_TmInitializeTransactionManager
__imp_TmInitializeTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmGetTransactionId
__imp_TmGetTransactionId:
    .quad   KiExtensionNothing
    .globl  __imp_TmFreezeTransactions
__imp_TmFreezeTransactions:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmEndPropagationRequest
__imp_TmEndPropagationRequest:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmEnableCallbacks
__imp_TmEnableCallbacks:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmDereferenceEnlistmentKey
__imp_TmDereferenceEnlistmentKey:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmCurrentTransaction
__imp_TmCurrentTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmCreateEnlistment
__imp_TmCreateEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmCommitTransaction
__imp_TmCommitTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmCommitEnlistment
__imp_TmCommitEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmCommitComplete
__imp_TmCommitComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmCancelPropagationRequest
__imp_TmCancelPropagationRequest:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtThawTransactions
__imp_NtThawTransactions:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtSetInformationTransaction
__imp_NtSetInformationTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtSetInformationResourceManager
__imp_NtSetInformationResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtSetInformationEnlistment
__imp_NtSetInformationEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRollbackTransaction
__imp_NtRollbackTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRollbackEnlistment
__imp_NtRollbackEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRollbackComplete
__imp_NtRollbackComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRecoverTransactionManager
__imp_NtRecoverTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRecoverResourceManager
__imp_NtRecoverResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRecoverEnlistment
__imp_NtRecoverEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtReadOnlyEnlistment
__imp_NtReadOnlyEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtQueryInformationTransactionManager
__imp_NtQueryInformationTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmPrePrepareComplete
__imp_TmPrePrepareComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmPrePrepareEnlistment
__imp_TmPrePrepareEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmPrepareComplete
__imp_TmPrepareComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmInitSystemPhase2
__imp_TmInitSystemPhase2:
    .quad   KiExtensionNothing
    .globl  __imp_TmInitSystem
__imp_TmInitSystem:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtCommitComplete
__imp_NtCommitComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtCommitEnlistment
__imp_NtCommitEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmPrepareEnlistment
__imp_TmPrepareEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmPropagationComplete
__imp_TmPropagationComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmPropagationFailed
__imp_TmPropagationFailed:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmReadOnlyEnlistment
__imp_TmReadOnlyEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRecoverEnlistment
__imp_TmRecoverEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRecoverResourceManager
__imp_TmRecoverResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRecoverTransactionManager
__imp_TmRecoverTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmReferenceEnlistmentKey
__imp_TmReferenceEnlistmentKey:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRenameTransactionManager
__imp_TmRenameTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRequestOutcomeEnlistment
__imp_TmRequestOutcomeEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRollbackComplete
__imp_TmRollbackComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRollbackEnlistment
__imp_TmRollbackEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmRollbackTransaction
__imp_TmRollbackTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmSetCurrentTransaction
__imp_TmSetCurrentTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmSinglePhaseReject
__imp_TmSinglePhaseReject:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmThawTransactions
__imp_TmThawTransactions:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmShutdownSystem
__imp_TmShutdownSystem:
    .quad   KiExtensionNothing
    .globl  __imp_NtCommitTransaction
__imp_NtCommitTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRegisterProtocolAddressInformation
__imp_NtRegisterProtocolAddressInformation:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtSetInformationTransactionManager
__imp_NtSetInformationTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtCreateEnlistment
__imp_NtCreateEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtCreateResourceManager
__imp_NtCreateResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtCreateTransaction
__imp_NtCreateTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtCreateTransactionManager
__imp_NtCreateTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtEnumerateTransactionObject
__imp_NtEnumerateTransactionObject:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtFreezeTransactions
__imp_NtFreezeTransactions:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtGetNotificationResourceManager
__imp_NtGetNotificationResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtOpenEnlistment
__imp_NtOpenEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtOpenResourceManager
__imp_NtOpenResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtOpenTransaction
__imp_NtOpenTransaction:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtOpenTransactionManager
__imp_NtOpenTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtPrePrepareComplete
__imp_NtPrePrepareComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtPrePrepareEnlistment
__imp_NtPrePrepareEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtPrepareComplete
__imp_NtPrepareComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtPrepareEnlistment
__imp_NtPrepareEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtPropagationComplete
__imp_NtPropagationComplete:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtPropagationFailed
__imp_NtPropagationFailed:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtQueryInformationEnlistment
__imp_NtQueryInformationEnlistment:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtQueryInformationResourceManager
__imp_NtQueryInformationResourceManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_TmIsTransactionActive
__imp_TmIsTransactionActive:
    .quad   KiExtensionFalse
    .globl  __imp_NtRollforwardTransactionManager
__imp_NtRollforwardTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtRenameTransactionManager
__imp_NtRenameTransactionManager:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtSinglePhaseReject
__imp_NtSinglePhaseReject:
    .quad   KiExtensionNotImplemented
    .globl  __imp_NtQueryInformationTransaction
__imp_NtQueryInformationTransaction:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress10:
    .globl  __imp_TraceInitSystem
__imp_TraceInitSystem:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress13:
    .globl  __imp_ExpMicrocodeInformationUnload
__imp_ExpMicrocodeInformationUnload:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ExpMicrocodeInformationLoad
__imp_ExpMicrocodeInformationLoad:
    .quad   KiExtensionNotImplemented
    .globl  __imp_ExpMicrocodeInitialization
__imp_ExpMicrocodeInitialization:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress12:
    .globl  __imp_WerLiveKernelOpenDumpFile
__imp_WerLiveKernelOpenDumpFile:
    .quad   KiExtensionNotImplemented
    .globl  __imp_WerLiveKernelCloseHandle
__imp_WerLiveKernelCloseHandle:
    .quad   KiExtensionNotImplemented
    .globl  __imp_WerLiveKernelInitSystem
__imp_WerLiveKernelInitSystem:
    .quad   KiExtensionNotImplemented
    .globl  __imp_WerLiveKernelCancelReport
__imp_WerLiveKernelCancelReport:
    .quad   KiExtensionNotImplemented
    .globl  __imp_WerLiveKernelSubmitReport
__imp_WerLiveKernelSubmitReport:
    .quad   KiExtensionNotImplemented
    .globl  __imp_WerLiveKernelCreateReport
__imp_WerLiveKernelCreateReport:
    .quad   KiExtensionNotImplemented
    .quad   0
.Laddress14:
    .globl  __imp_Win32kJobAddProcessNotify
__imp_Win32kJobAddProcessNotify:
    .quad   KiExtensionNothing
    .globl  __imp_Win32kGetSupportedExportsVersion
__imp_Win32kGetSupportedExportsVersion:
    .quad   KiExtensionNotImplemented
    .globl  __imp_Win32kSystemTableAdd
__imp_Win32kSystemTableAdd:
    .quad   KiExtensionNotImplemented
    .globl  __imp_Win32kKernelExportsSet
__imp_Win32kKernelExportsSet:
    .quad   KiExtensionNotImplemented
    .globl  __imp_Win32kAsyncProcessFreezeThawSupportIsActive
__imp_Win32kAsyncProcessFreezeThawSupportIsActive:
    .quad   KiExtensionFalse
    .globl  __imp_Win32kJobTerminateNotify
__imp_Win32kJobTerminateNotify:
    .quad   KiExtensionNothing
    .globl  __imp_Win32kProcessFreezeChangeNotify
__imp_Win32kProcessFreezeChangeNotify:
    .quad   KiExtensionNotImplemented
    .globl  __imp_IsWin32kJobNotifyCallOutPresent
__imp_IsWin32kJobNotifyCallOutPresent:
    .quad   KiExtensionFalse
    .globl  __imp_Win32kJobUpdateUIRestrictionsNotify
__imp_Win32kJobUpdateUIRestrictionsNotify:
    .quad   KiExtensionNothing
    .quad   0
.Laddress7:
    .globl  __imp_KdPower
__imp_KdPower:
    .long   .Lname135@IMGREL, 0
    .globl  __imp_KdReceivePacket
__imp_KdReceivePacket:
    .long   .Lname136@IMGREL, 0
    .globl  __imp_KdInitialize
__imp_KdInitialize:
    .long   .Lname137@IMGREL, 0
    .globl  __imp_KdSendPacket
__imp_KdSendPacket:
    .long   .Lname138@IMGREL, 0
    .globl  __imp_KdSetHiberRange
__imp_KdSetHiberRange:
    .long   .Lname139@IMGREL, 0
    .quad   0
.Laddress19:
    .globl  __imp_RpcExceptionFilter
__imp_RpcExceptionFilter:
    .long   .Lname200@IMGREL, 0
    .globl  __imp_MesHandleFree
__imp_MesHandleFree:
    .long   .Lname201@IMGREL, 0
    .globl  __imp_MesEncodeIncrementalHandleCreate
__imp_MesEncodeIncrementalHandleCreate:
    .long   .Lname202@IMGREL, 0
    .globl  __imp_MesIncrementalHandleReset
__imp_MesIncrementalHandleReset:
    .long   .Lname203@IMGREL, 0
    .globl  __imp_NdrMesTypeDecode3
__imp_NdrMesTypeDecode3:
    .long   .Lname204@IMGREL, 0
    .globl  __imp_MesDecodeBufferHandleCreate
__imp_MesDecodeBufferHandleCreate:
    .long   .Lname205@IMGREL, 0
    .globl  __imp_NdrMesTypeEncode3
__imp_NdrMesTypeEncode3:
    .long   .Lname206@IMGREL, 0
    .quad   0
.Laddress1:
    .globl  __imp_SymCryptEntropyAccumulatorGlobalInitFromRegistry
__imp_SymCryptEntropyAccumulatorGlobalInitFromRegistry:
    .long   .Lname2@IMGREL, 0
    .globl  __imp_SymCryptEntropyAccumulatorInit1
__imp_SymCryptEntropyAccumulatorInit1:
    .long   .Lname3@IMGREL, 0
    .globl  __imp_SymCryptEntropyAccumulatorInit0
__imp_SymCryptEntropyAccumulatorInit0:
    .long   .Lname4@IMGREL, 0
    .globl  __imp_SymCryptModuleInit
__imp_SymCryptModuleInit:
    .long   .Lname5@IMGREL, 0
    .globl  __imp_SymCryptEntropyAccumulatorAccumulateSample
__imp_SymCryptEntropyAccumulatorAccumulateSample:
    .long   .Lname6@IMGREL, 0
    .quad   0
    .quad   0

/* the pointers of control flow guard. */
    .globl  __guard_check_icall_fptr
__guard_check_icall_fptr:
    .quad   KiExtensionNothing
    .globl  __guard_dispatch_icall_fptr
__guard_dispatch_icall_fptr:
    .quad   KiGuardDispatchNothing
    .globl  __guard_xfg_check_icall_fptr
__guard_xfg_check_icall_fptr:
    .quad   KiExtensionNothing
    .globl  __guard_xfg_dispatch_icall_fptr
__guard_xfg_dispatch_icall_fptr:
    .quad   KiGuardXfgDispatchNothing
    .globl  __guard_xfg_table_dispatch_icall_fptr
__guard_xfg_table_dispatch_icall_fptr:
    .quad   KiGuardXfgDispatchNothing
    .globl  KiCastGuardFailureMode
KiCastGuardFailureMode:
    .quad   0
    .globl  KiUmaFunctionPointers
KiUmaFunctionPointers:
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0
    .quad   0

/* the descriptors. */
    .long   .Llookup0@IMGREL, 0, 0, .Lmodule0@IMGREL, .Laddress0@IMGREL
    .long   .Llookup1@IMGREL, 0, 0, .Lmodule1@IMGREL, .Laddress1@IMGREL
    .long   .Llookup2@IMGREL, 0, 0, .Lmodule2@IMGREL, .Laddress2@IMGREL
    .long   .Llookup3@IMGREL, 0, 0, .Lmodule3@IMGREL, .Laddress3@IMGREL
    .long   .Llookup4@IMGREL, 0, 0, .Lmodule4@IMGREL, .Laddress4@IMGREL
    .long   .Llookup5@IMGREL, 0, 0, .Lmodule5@IMGREL, .Laddress5@IMGREL
    .long   .Llookup6@IMGREL, 0, 0, .Lmodule6@IMGREL, .Laddress6@IMGREL
    .long   .Llookup7@IMGREL, 0, 0, .Lmodule7@IMGREL, .Laddress7@IMGREL
    .long   .Llookup8@IMGREL, 0, 0, .Lmodule8@IMGREL, .Laddress8@IMGREL
    .long   .Llookup9@IMGREL, 0, 0, .Lmodule9@IMGREL, .Laddress9@IMGREL
    .long   .Llookup10@IMGREL, 0, 0, .Lmodule10@IMGREL, .Laddress10@IMGREL
    .long   .Llookup11@IMGREL, 0, 0, .Lmodule11@IMGREL, .Laddress11@IMGREL
    .long   .Llookup12@IMGREL, 0, 0, .Lmodule12@IMGREL, .Laddress12@IMGREL
    .long   .Llookup13@IMGREL, 0, 0, .Lmodule13@IMGREL, .Laddress13@IMGREL
    .long   .Llookup14@IMGREL, 0, 0, .Lmodule14@IMGREL, .Laddress14@IMGREL
    .long   .Llookup15@IMGREL, 0, 0, .Lmodule15@IMGREL, .Laddress15@IMGREL
    .long   .Llookup16@IMGREL, 0, 0, .Lmodule16@IMGREL, .Laddress16@IMGREL
    .long   .Llookup17@IMGREL, 0, 0, .Lmodule17@IMGREL, .Laddress17@IMGREL
    .long   .Llookup18@IMGREL, 0, 0, .Lmodule18@IMGREL, .Laddress18@IMGREL
    .long   .Llookup19@IMGREL, 0, 0, .Lmodule19@IMGREL, .Laddress19@IMGREL
    .long   .Llookup20@IMGREL, 0, 0, .Lmodule20@IMGREL, .Laddress20@IMGREL
    .long   .Llookup21@IMGREL, 0, 0, .Lmodule21@IMGREL, .Laddress21@IMGREL
    .zero   24

/* the names to look up, as the addresses are before they are bound. */
.Llookup5:
    .long   .Lname123@IMGREL, 0
    .long   .Lname124@IMGREL, 0
    .long   .Lname125@IMGREL, 0
    .long   .Lname126@IMGREL, 0
    .long   .Lname127@IMGREL, 0
    .long   .Lname128@IMGREL, 0
    .long   .Lname129@IMGREL, 0
    .long   .Lname130@IMGREL, 0
    .long   .Lname131@IMGREL, 0
    .long   .Lname132@IMGREL, 0
    .long   .Lname133@IMGREL, 0
    .quad   0
.Llookup18:
    .long   .Lname199@IMGREL, 0
    .quad   0
.Llookup4:
    .long   .Lname92@IMGREL, 0
    .long   .Lname93@IMGREL, 0
    .long   .Lname94@IMGREL, 0
    .long   .Lname95@IMGREL, 0
    .long   .Lname96@IMGREL, 0
    .long   .Lname97@IMGREL, 0
    .long   .Lname98@IMGREL, 0
    .long   .Lname99@IMGREL, 0
    .long   .Lname100@IMGREL, 0
    .long   .Lname101@IMGREL, 0
    .long   .Lname102@IMGREL, 0
    .long   .Lname103@IMGREL, 0
    .long   .Lname104@IMGREL, 0
    .long   .Lname105@IMGREL, 0
    .long   .Lname106@IMGREL, 0
    .long   .Lname107@IMGREL, 0
    .long   .Lname108@IMGREL, 0
    .long   .Lname109@IMGREL, 0
    .long   .Lname110@IMGREL, 0
    .long   .Lname111@IMGREL, 0
    .long   .Lname112@IMGREL, 0
    .long   .Lname113@IMGREL, 0
    .long   .Lname114@IMGREL, 0
    .long   .Lname115@IMGREL, 0
    .long   .Lname116@IMGREL, 0
    .long   .Lname117@IMGREL, 0
    .long   .Lname118@IMGREL, 0
    .long   .Lname119@IMGREL, 0
    .long   .Lname120@IMGREL, 0
    .long   .Lname121@IMGREL, 0
    .long   .Lname122@IMGREL, 0
    .quad   0
.Llookup20:
    .long   .Lname207@IMGREL, 0
    .quad   0
.Llookup3:
    .long   .Lname83@IMGREL, 0
    .long   .Lname84@IMGREL, 0
    .long   .Lname85@IMGREL, 0
    .long   .Lname86@IMGREL, 0
    .long   .Lname87@IMGREL, 0
    .long   .Lname88@IMGREL, 0
    .long   .Lname89@IMGREL, 0
    .long   .Lname90@IMGREL, 0
    .long   .Lname91@IMGREL, 0
    .quad   0
.Llookup17:
    .long   .Lname177@IMGREL, 0
    .long   .Lname178@IMGREL, 0
    .long   .Lname179@IMGREL, 0
    .long   .Lname180@IMGREL, 0
    .long   .Lname181@IMGREL, 0
    .long   .Lname182@IMGREL, 0
    .long   .Lname183@IMGREL, 0
    .long   .Lname184@IMGREL, 0
    .long   .Lname185@IMGREL, 0
    .long   .Lname186@IMGREL, 0
    .long   .Lname187@IMGREL, 0
    .long   .Lname188@IMGREL, 0
    .long   .Lname189@IMGREL, 0
    .long   .Lname190@IMGREL, 0
    .long   .Lname191@IMGREL, 0
    .long   .Lname192@IMGREL, 0
    .long   .Lname193@IMGREL, 0
    .long   .Lname194@IMGREL, 0
    .long   .Lname195@IMGREL, 0
    .long   .Lname196@IMGREL, 0
    .long   .Lname197@IMGREL, 0
    .long   .Lname198@IMGREL, 0
    .quad   0
.Llookup6:
    .long   .Lname134@IMGREL, 0
    .quad   0
.Llookup21:
    .long   .Lname208@IMGREL, 0
    .long   .Lname209@IMGREL, 0
    .long   .Lname210@IMGREL, 0
    .quad   0
.Llookup8:
    .long   .Lname140@IMGREL, 0
    .long   .Lname141@IMGREL, 0
    .quad   0
.Llookup11:
    .long   .Lname154@IMGREL, 0
    .quad   0
.Llookup9:
    .long   .Lname142@IMGREL, 0
    .long   .Lname143@IMGREL, 0
    .long   .Lname144@IMGREL, 0
    .long   .Lname145@IMGREL, 0
    .long   .Lname146@IMGREL, 0
    .long   .Lname147@IMGREL, 0
    .long   .Lname148@IMGREL, 0
    .long   .Lname149@IMGREL, 0
    .long   .Lname150@IMGREL, 0
    .long   .Lname151@IMGREL, 0
    .long   .Lname152@IMGREL, 0
    .quad   0
.Llookup0:
    .long   .Lname0@IMGREL, 0
    .long   .Lname1@IMGREL, 0
    .quad   0
.Llookup15:
    .long   .Lname173@IMGREL, 0
    .quad   0
.Llookup16:
    .long   .Lname174@IMGREL, 0
    .long   .Lname175@IMGREL, 0
    .long   .Lname176@IMGREL, 0
    .quad   0
.Llookup2:
    .long   .Lname7@IMGREL, 0
    .long   .Lname8@IMGREL, 0
    .long   .Lname9@IMGREL, 0
    .long   .Lname10@IMGREL, 0
    .long   .Lname11@IMGREL, 0
    .long   .Lname12@IMGREL, 0
    .long   .Lname13@IMGREL, 0
    .long   .Lname14@IMGREL, 0
    .long   .Lname15@IMGREL, 0
    .long   .Lname16@IMGREL, 0
    .long   .Lname17@IMGREL, 0
    .long   .Lname18@IMGREL, 0
    .long   .Lname19@IMGREL, 0
    .long   .Lname20@IMGREL, 0
    .long   .Lname21@IMGREL, 0
    .long   .Lname22@IMGREL, 0
    .long   .Lname23@IMGREL, 0
    .long   .Lname24@IMGREL, 0
    .long   .Lname25@IMGREL, 0
    .long   .Lname26@IMGREL, 0
    .long   .Lname27@IMGREL, 0
    .long   .Lname28@IMGREL, 0
    .long   .Lname29@IMGREL, 0
    .long   .Lname30@IMGREL, 0
    .long   .Lname31@IMGREL, 0
    .long   .Lname32@IMGREL, 0
    .long   .Lname33@IMGREL, 0
    .long   .Lname34@IMGREL, 0
    .long   .Lname35@IMGREL, 0
    .long   .Lname36@IMGREL, 0
    .long   .Lname37@IMGREL, 0
    .long   .Lname38@IMGREL, 0
    .long   .Lname39@IMGREL, 0
    .long   .Lname40@IMGREL, 0
    .long   .Lname41@IMGREL, 0
    .long   .Lname42@IMGREL, 0
    .long   .Lname43@IMGREL, 0
    .long   .Lname44@IMGREL, 0
    .long   .Lname45@IMGREL, 0
    .long   .Lname46@IMGREL, 0
    .long   .Lname47@IMGREL, 0
    .long   .Lname48@IMGREL, 0
    .long   .Lname49@IMGREL, 0
    .long   .Lname50@IMGREL, 0
    .long   .Lname51@IMGREL, 0
    .long   .Lname52@IMGREL, 0
    .long   .Lname53@IMGREL, 0
    .long   .Lname54@IMGREL, 0
    .long   .Lname55@IMGREL, 0
    .long   .Lname56@IMGREL, 0
    .long   .Lname57@IMGREL, 0
    .long   .Lname58@IMGREL, 0
    .long   .Lname59@IMGREL, 0
    .long   .Lname60@IMGREL, 0
    .long   .Lname61@IMGREL, 0
    .long   .Lname62@IMGREL, 0
    .long   .Lname63@IMGREL, 0
    .long   .Lname64@IMGREL, 0
    .long   .Lname65@IMGREL, 0
    .long   .Lname66@IMGREL, 0
    .long   .Lname67@IMGREL, 0
    .long   .Lname68@IMGREL, 0
    .long   .Lname69@IMGREL, 0
    .long   .Lname70@IMGREL, 0
    .long   .Lname71@IMGREL, 0
    .long   .Lname72@IMGREL, 0
    .long   .Lname73@IMGREL, 0
    .long   .Lname74@IMGREL, 0
    .long   .Lname75@IMGREL, 0
    .long   .Lname76@IMGREL, 0
    .long   .Lname77@IMGREL, 0
    .long   .Lname78@IMGREL, 0
    .long   .Lname79@IMGREL, 0
    .long   .Lname80@IMGREL, 0
    .long   .Lname81@IMGREL, 0
    .long   .Lname82@IMGREL, 0
    .quad   0
.Llookup10:
    .long   .Lname153@IMGREL, 0
    .quad   0
.Llookup13:
    .long   .Lname161@IMGREL, 0
    .long   .Lname162@IMGREL, 0
    .long   .Lname163@IMGREL, 0
    .quad   0
.Llookup12:
    .long   .Lname155@IMGREL, 0
    .long   .Lname156@IMGREL, 0
    .long   .Lname157@IMGREL, 0
    .long   .Lname158@IMGREL, 0
    .long   .Lname159@IMGREL, 0
    .long   .Lname160@IMGREL, 0
    .quad   0
.Llookup14:
    .long   .Lname164@IMGREL, 0
    .long   .Lname165@IMGREL, 0
    .long   .Lname166@IMGREL, 0
    .long   .Lname167@IMGREL, 0
    .long   .Lname168@IMGREL, 0
    .long   .Lname169@IMGREL, 0
    .long   .Lname170@IMGREL, 0
    .long   .Lname171@IMGREL, 0
    .long   .Lname172@IMGREL, 0
    .quad   0
.Llookup7:
    .long   .Lname135@IMGREL, 0
    .long   .Lname136@IMGREL, 0
    .long   .Lname137@IMGREL, 0
    .long   .Lname138@IMGREL, 0
    .long   .Lname139@IMGREL, 0
    .quad   0
.Llookup19:
    .long   .Lname200@IMGREL, 0
    .long   .Lname201@IMGREL, 0
    .long   .Lname202@IMGREL, 0
    .long   .Lname203@IMGREL, 0
    .long   .Lname204@IMGREL, 0
    .long   .Lname205@IMGREL, 0
    .long   .Lname206@IMGREL, 0
    .quad   0
.Llookup1:
    .long   .Lname2@IMGREL, 0
    .long   .Lname3@IMGREL, 0
    .long   .Lname4@IMGREL, 0
    .long   .Lname5@IMGREL, 0
    .long   .Lname6@IMGREL, 0
    .quad   0

/* the names. */
.Lname0:
    .short  1
    .asciz  "PsGetProcessParameterOverrides"
    .zero   1
.Lname1:
    .short  0
    .asciz  "PsDestroyProcessParameterOverrides"
    .zero   1
.Lmodule0:
    .asciz  "ext-ms-win-ntos-processparameters-l1-1-0.dll"
    .zero   1
.Lname3:
    .short  6
    .asciz  "SymCryptEntropyAccumulatorInit1"
.Lname2:
    .short  3
    .asciz  "SymCryptEntropyAccumulatorGlobalInitFromRegistry"
    .zero   1
.Lname5:
    .short  8
    .asciz  "SymCryptModuleInit"
    .zero   1
.Lname6:
    .short  2
    .asciz  "SymCryptEntropyAccumulatorAccumulateSample"
    .zero   1
.Lname4:
    .short  5
    .asciz  "SymCryptEntropyAccumulatorInit0"
.Lmodule1:
    .asciz  "symcryptk.dll"
.Lname35:
    .short  52
    .asciz  "TmInitSystemPhase2"
    .zero   1
.Lname36:
    .short  51
    .asciz  "TmInitSystem"
    .zero   1
.Lname37:
    .short  0
    .asciz  "NtCommitComplete"
    .zero   1
.Lname38:
    .short  1
    .asciz  "NtCommitEnlistment"
    .zero   1
.Lname56:
    .short  2
    .asciz  "NtCommitTransaction"
.Lname59:
    .short  3
    .asciz  "NtCreateEnlistment"
    .zero   1
.Lname60:
    .short  4
    .asciz  "NtCreateResourceManager"
.Lname61:
    .short  5
    .asciz  "NtCreateTransaction"
.Lname62:
    .short  6
    .asciz  "NtCreateTransactionManager"
    .zero   1
.Lname63:
    .short  7
    .asciz  "NtEnumerateTransactionObject"
    .zero   1
.Lname64:
    .short  8
    .asciz  "NtFreezeTransactions"
    .zero   1
.Lname65:
    .short  9
    .asciz  "NtGetNotificationResourceManager"
    .zero   1
.Lname66:
    .short  10
    .asciz  "NtOpenEnlistment"
    .zero   1
.Lname67:
    .short  11
    .asciz  "NtOpenResourceManager"
.Lname68:
    .short  12
    .asciz  "NtOpenTransaction"
.Lname69:
    .short  13
    .asciz  "NtOpenTransactionManager"
    .zero   1
.Lname70:
    .short  14
    .asciz  "NtPrePrepareComplete"
    .zero   1
.Lname71:
    .short  15
    .asciz  "NtPrePrepareEnlistment"
    .zero   1
.Lname72:
    .short  16
    .asciz  "NtPrepareComplete"
.Lname73:
    .short  17
    .asciz  "NtPrepareEnlistment"
.Lname74:
    .short  18
    .asciz  "NtPropagationComplete"
.Lname75:
    .short  19
    .asciz  "NtPropagationFailed"
.Lname76:
    .short  20
    .asciz  "NtQueryInformationEnlistment"
    .zero   1
.Lname77:
    .short  21
    .asciz  "NtQueryInformationResourceManager"
.Lname82:
    .short  22
    .asciz  "NtQueryInformationTransaction"
.Lname31:
    .short  23
    .asciz  "NtQueryInformationTransactionManager"
    .zero   1
.Lname30:
    .short  24
    .asciz  "NtReadOnlyEnlistment"
    .zero   1
.Lname29:
    .short  25
    .asciz  "NtRecoverEnlistment"
.Lname28:
    .short  26
    .asciz  "NtRecoverResourceManager"
    .zero   1
.Lname27:
    .short  27
    .asciz  "NtRecoverTransactionManager"
.Lname26:
    .short  30
    .asciz  "NtRollbackComplete"
    .zero   1
.Lname25:
    .short  31
    .asciz  "NtRollbackEnlistment"
    .zero   1
.Lname24:
    .short  32
    .asciz  "NtRollbackTransaction"
.Lname23:
    .short  34
    .asciz  "NtSetInformationEnlistment"
    .zero   1
.Lname22:
    .short  35
    .asciz  "NtSetInformationResourceManager"
.Lname21:
    .short  36
    .asciz  "NtSetInformationTransaction"
.Lname20:
    .short  39
    .asciz  "NtThawTransactions"
    .zero   1
.Lname19:
    .short  40
    .asciz  "TmCancelPropagationRequest"
    .zero   1
.Lname18:
    .short  41
    .asciz  "TmCommitComplete"
    .zero   1
.Lname17:
    .short  42
    .asciz  "TmCommitEnlistment"
    .zero   1
.Lname16:
    .short  43
    .asciz  "TmCommitTransaction"
.Lname15:
    .short  44
    .asciz  "TmCreateEnlistment"
    .zero   1
.Lname14:
    .short  45
    .asciz  "TmCurrentTransaction"
    .zero   1
.Lname13:
    .short  46
    .asciz  "TmDereferenceEnlistmentKey"
    .zero   1
.Lname12:
    .short  47
    .asciz  "TmEnableCallbacks"
.Lname11:
    .short  48
    .asciz  "TmEndPropagationRequest"
.Lname10:
    .short  49
    .asciz  "TmFreezeTransactions"
    .zero   1
.Lname9:
    .short  50
    .asciz  "TmGetTransactionId"
    .zero   1
.Lname8:
    .short  53
    .asciz  "TmInitializeTransactionManager"
    .zero   1
.Lname7:
    .short  54
    .asciz  "TmIsKTMCommitCoordinator"
    .zero   1
.Lname78:
    .short  55
    .asciz  "TmIsTransactionActive"
.Lname32:
    .short  56
    .asciz  "TmPrePrepareComplete"
    .zero   1
.Lname33:
    .short  57
    .asciz  "TmPrePrepareEnlistment"
    .zero   1
.Lname34:
    .short  58
    .asciz  "TmPrepareComplete"
.Lname39:
    .short  59
    .asciz  "TmPrepareEnlistment"
.Lname40:
    .short  60
    .asciz  "TmPropagationComplete"
.Lname41:
    .short  61
    .asciz  "TmPropagationFailed"
.Lname42:
    .short  62
    .asciz  "TmReadOnlyEnlistment"
    .zero   1
.Lname43:
    .short  63
    .asciz  "TmRecoverEnlistment"
.Lname44:
    .short  64
    .asciz  "TmRecoverResourceManager"
    .zero   1
.Lname45:
    .short  65
    .asciz  "TmRecoverTransactionManager"
.Lname46:
    .short  66
    .asciz  "TmReferenceEnlistmentKey"
    .zero   1
.Lname47:
    .short  67
    .asciz  "TmRenameTransactionManager"
    .zero   1
.Lname48:
    .short  68
    .asciz  "TmRequestOutcomeEnlistment"
    .zero   1
.Lname49:
    .short  69
    .asciz  "TmRollbackComplete"
    .zero   1
.Lname50:
    .short  70
    .asciz  "TmRollbackEnlistment"
    .zero   1
.Lname51:
    .short  71
    .asciz  "TmRollbackTransaction"
.Lname52:
    .short  72
    .asciz  "TmSetCurrentTransaction"
.Lname53:
    .short  74
    .asciz  "TmSinglePhaseReject"
.Lname54:
    .short  75
    .asciz  "TmThawTransactions"
    .zero   1
.Lname57:
    .short  28
    .asciz  "NtRegisterProtocolAddressInformation"
    .zero   1
.Lname58:
    .short  37
    .asciz  "NtSetInformationTransactionManager"
    .zero   1
.Lname79:
    .short  33
    .asciz  "NtRollforwardTransactionManager"
.Lname80:
    .short  29
    .asciz  "NtRenameTransactionManager"
    .zero   1
.Lname81:
    .short  38
    .asciz  "NtSinglePhaseReject"
.Lname55:
    .short  73
    .asciz  "TmShutdownSystem"
    .zero   1
.Lmodule2:
    .asciz  "ext-ms-win-ntos-tm-l1-1-0.dll"
.Lname87:
    .short  32
    .asciz  "AccelShareAddressSpaceWithResource"
    .zero   1
.Lname88:
    .short  17
    .asciz  "AccelEnumAccelerators"
.Lname89:
    .short  28
    .asciz  "AccelQueryResourceInformation"
.Lname90:
    .short  33
    .asciz  "AccelStopSharingAddressSpaceWithResource"
    .zero   1
.Lname84:
    .short  24
    .asciz  "AccelInitializeOffloadWorkspace"
.Lname83:
    .short  16
    .asciz  "AccelDestroyOffloadWorkspace"
    .zero   1
.Lname86:
    .short  11
    .asciz  "AccelCloseResource"
    .zero   1
.Lname91:
    .short  2
    .asciz  "AccelAcquireResourcesSync"
.Lmodule3:
    .asciz  "ext-ms-win-accel-api-km-l1-1-0.dll"
    .zero   1
.Lname120:
    .short  27
    .asciz  "PshedRetrieveErrorInfo"
    .zero   1
.Lname119:
    .short  14
    .asciz  "PshedGetErrorSourceInfo"
.Lname118:
    .short  18
    .asciz  "PshedInitAvailable"
    .zero   1
.Lname117:
    .short  19
    .asciz  "PshedInitGlobal"
.Lname116:
    .short  23
    .asciz  "PshedIsSystemWheaEnabled"
    .zero   1
.Lname115:
    .short  20
    .asciz  "PshedInitProc"
.Lname111:
    .short  24
    .asciz  "PshedMarkHiberPhase"
.Lname100:
    .short  29
    .asciz  "PshedSetHalEnlightenments"
.Lname114:
    .short  11
    .asciz  "PshedFreeMemory"
.Lname112:
    .short  25
    .asciz  "PshedReadErrorRecord"
    .zero   1
.Lname101:
    .short  5
    .asciz  "PshedClearErrorRecord"
.Lname92:
    .short  1
    .asciz  "PshedAllocateMemory"
.Lname93:
    .short  13
    .asciz  "PshedGetBootErrorPacket"
.Lname94:
    .short  21
    .asciz  "PshedInitialize"
.Lname95:
    .short  12
    .asciz  "PshedGetAllErrorSources"
.Lname96:
    .short  3
    .asciz  "PshedAttemptErrorRecovery"
.Lname97:
    .short  34
    .asciz  "PshedWriteErrorRecord"
.Lname98:
    .short  4
    .asciz  "PshedBugCheckSystem"
.Lname99:
    .short  10
    .asciz  "PshedFinalizeErrorRecord"
    .zero   1
.Lname121:
    .short  0
    .asciz  "PshedAddToDefectList"
    .zero   1
.Lname113:
    .short  17
    .asciz  "PshedGetMemoryDetails"
.Lname102:
    .short  2
    .asciz  "PshedArePluginsPresent"
    .zero   1
.Lname103:
    .short  32
    .asciz  "PshedTranslatePhysicalAddress"
.Lname104:
    .short  31
    .asciz  "PshedTranslateDimmAddress"
.Lname122:
    .short  7
    .asciz  "PshedDoPfa"
    .zero   1
.Lname105:
    .short  9
    .asciz  "PshedEnableErrorSource"
    .zero   1
.Lname106:
    .short  8
    .asciz  "PshedDoPluginCtl"
    .zero   1
.Lname107:
    .short  6
    .asciz  "PshedDisableErrorSource"
.Lname108:
    .short  16
    .asciz  "PshedGetInjectionCapabilities"
.Lname109:
    .short  22
    .asciz  "PshedInjectError"
    .zero   1
.Lname110:
    .short  28
    .asciz  "PshedSetErrorSourceInfo"
.Lmodule4:
    .asciz  "PSHED.dll"
.Lname132:
    .short  11
    .asciz  "VidSolidColorFill"
.Lname131:
    .short  2
    .asciz  "VidBufferToScreenBlt"
    .zero   1
.Lname123:
    .short  8
    .asciz  "VidScreenToBufferBlt"
    .zero   1
.Lname133:
    .short  0
    .asciz  "VidBitBlt"
.Lname124:
    .short  7
    .asciz  "VidResetDisplay"
.Lname125:
    .short  1
    .asciz  "VidBitBltEx"
.Lname126:
    .short  4
    .asciz  "VidDisplayString"
    .zero   1
.Lname127:
    .short  6
    .asciz  "VidInitialize"
.Lname128:
    .short  9
    .asciz  "VidSetScrollRegion"
    .zero   1
.Lname129:
    .short  10
    .asciz  "VidSetTextColor"
.Lname130:
    .short  3
    .asciz  "VidCleanUp"
    .zero   1
.Lmodule5:
    .asciz  "BOOTVID.dll"
.Lname134:
    .short  0
    .asciz  "ClipSpInitialize"
    .zero   1
.Lmodule6:
    .asciz  "ext-ms-win-ntos-clipsp-l1-1-0.dll"
.Lname137:
    .short  0
    .asciz  "KdInitialize"
    .zero   1
.Lname138:
    .short  3
    .asciz  "KdSendPacket"
    .zero   1
.Lname136:
    .short  2
    .asciz  "KdReceivePacket"
.Lname135:
    .short  1
    .asciz  "KdPower"
.Lname139:
    .short  4
    .asciz  "KdSetHiberRange"
.Lmodule7:
    .asciz  "kdcom.dll"
.Lname140:
    .short  1
    .asciz  "CmSetInitMachineConfig"
    .zero   1
.Lname141:
    .short  0
    .asciz  "CmCompleteInitMachineConfig"
.Lmodule8:
    .asciz  "ext-ms-win-ntos-kcminitcfg-l1-1-0.dll"
.Lname142:
    .short  10
    .asciz  "KsrInitSystem"
.Lname144:
    .short  0
    .asciz  "KsrClaimPersistedMemory"
.Lname149:
    .short  7
    .asciz  "KsrGetFirmwareInformation"
.Lname152:
    .short  3
    .asciz  "KsrEnumeratePersistedMemory"
.Lname151:
    .short  24
    .asciz  "KsrQueryMetadata"
    .zero   1
.Lname150:
    .short  6
    .asciz  "KsrFreePersistedMemoryBlock"
.Lname143:
    .short  11
    .asciz  "KsrMdlToMemoryRuns"
    .zero   1
.Lname148:
    .short  20
    .asciz  "KsrPersistMemoryWithMetadata"
    .zero   1
.Lname147:
    .short  5
    .asciz  "KsrFreePersistedMemory"
    .zero   1
.Lname146:
    .short  9
    .asciz  "KsrInitPageDatabase"
.Lname145:
    .short  1
    .asciz  "KsrCleanupPageDatabase"
    .zero   1
.Lmodule9:
    .asciz  "ext-ms-win-ntos-ksr-l1-1-5.dll"
    .zero   1
.Lname153:
    .short  3
    .asciz  "TraceInitSystem"
.Lmodule10:
    .asciz  "ext-ms-win-ntos-trace-l1-1-0.dll"
    .zero   1
.Lname154:
    .short  0
    .asciz  "QueryUpdateFileEaAllowedExt"
.Lmodule11:
    .asciz  "ext-ms-win-ntos-ksecurity-l1-1-1.dll"
    .zero   1
.Lname159:
    .short  5
    .asciz  "WerLiveKernelSubmitReport"
.Lname160:
    .short  2
    .asciz  "WerLiveKernelCreateReport"
.Lname158:
    .short  0
    .asciz  "WerLiveKernelCancelReport"
.Lname155:
    .short  4
    .asciz  "WerLiveKernelOpenDumpFile"
.Lname156:
    .short  1
    .asciz  "WerLiveKernelCloseHandle"
    .zero   1
.Lname157:
    .short  3
    .asciz  "WerLiveKernelInitSystem"
.Lmodule12:
    .asciz  "ext-ms-win-ntos-werkernel-l1-1-1.dll"
    .zero   1
.Lname162:
    .short  0
    .asciz  "ExpMicrocodeInformationLoad"
.Lname161:
    .short  1
    .asciz  "ExpMicrocodeInformationUnload"
.Lname163:
    .short  2
    .asciz  "ExpMicrocodeInitialization"
    .zero   1
.Lmodule13:
    .asciz  "ext-ms-win-ntos-ucode-l1-1-0.dll"
    .zero   1
.Lname165:
    .short  2
    .asciz  "Win32kGetSupportedExportsVersion"
    .zero   1
.Lname166:
    .short  8
    .asciz  "Win32kSystemTableAdd"
    .zero   1
.Lname167:
    .short  6
    .asciz  "Win32kKernelExportsSet"
    .zero   1
.Lname168:
    .short  1
    .asciz  "Win32kAsyncProcessFreezeThawSupportIsActive"
.Lname171:
    .short  0
    .asciz  "IsWin32kJobNotifyCallOutPresent"
.Lname169:
    .short  4
    .asciz  "Win32kJobTerminateNotify"
    .zero   1
.Lname164:
    .short  3
    .asciz  "Win32kJobAddProcessNotify"
.Lname172:
    .short  5
    .asciz  "Win32kJobUpdateUIRestrictionsNotify"
.Lname170:
    .short  7
    .asciz  "Win32kProcessFreezeChangeNotify"
.Lmodule14:
    .asciz  "ext-ms-win-ntos-win32k-l1-1-0.dll"
.Lname173:
    .short  0
    .asciz  "ExpInitializeRunLevel0"
    .zero   1
.Lmodule15:
    .asciz  "ext-ms-win-ntos-runlevels-l1-1-0.dll"
    .zero   1
.Lname174:
    .short  1
    .asciz  "ExpInitializeStateSeparationPhase1"
    .zero   1
.Lname176:
    .short  0
    .asciz  "ExpInitializeStateSeparationPhase0"
    .zero   1
.Lname175:
    .short  2
    .asciz  "ExpInitializeStateSeparationPhase2"
    .zero   1
.Lmodule16:
    .asciz  "ext-ms-win-ntos-stateseparation-l1-1-0.dll"
    .zero   1
.Lname196:
    .short  7
    .asciz  "ClfsCreateLogFile"
.Lname195:
    .short  37
    .asciz  "ClfsMgmtRegisterManagedClient"
.Lname194:
    .short  35
    .asciz  "ClfsMgmtInstallPolicy"
.Lname193:
    .short  6
    .asciz  "ClfsCloseLogFileObject"
    .zero   1
.Lname192:
    .short  33
    .asciz  "ClfsMgmtDeregisterManagedClient"
.Lname191:
    .short  20
    .asciz  "ClfsGetLogFileInformation"
.Lname190:
    .short  48
    .asciz  "ClfsReadRestartArea"
.Lname182:
    .short  27
    .asciz  "ClfsLsnEqual"
    .zero   1
.Lname197:
    .short  45
    .asciz  "ClfsReadLogRecord"
.Lname177:
    .short  46
    .asciz  "ClfsReadNextLogRecord"
.Lname178:
    .short  57
    .asciz  "ClfsTerminateReadLog"
    .zero   1
.Lname179:
    .short  58
    .asciz  "ClfsWriteRestartArea"
    .zero   1
.Lname180:
    .short  10
    .asciz  "ClfsDeleteLogByPointer"
    .zero   1
.Lname181:
    .short  12
    .asciz  "ClfsDeleteMarshallingArea"
.Lname198:
    .short  51
    .asciz  "ClfsReserveAndAppendLog"
.Lname183:
    .short  29
    .asciz  "ClfsLsnInvalid"
    .zero   1
.Lname184:
    .short  16
    .asciz  "ClfsFlushToLsn"
    .zero   1
.Lname185:
    .short  24
    .asciz  "ClfsLsnContainer"
    .zero   1
.Lname186:
    .short  30
    .asciz  "ClfsLsnLess"
.Lname187:
    .short  8
    .asciz  "ClfsCreateMarshallingArea"
.Lname188:
    .short  0
    .asciz  "ClfsAddLogContainer"
.Lname189:
    .short  26
    .asciz  "ClfsLsnDifference"
.Lmodule17:
    .asciz  "ext-ms-win-fs-clfs-l1-1-0.dll"
.Lname199:
    .short  0
    .asciz  "CiInitialize"
    .zero   1
.Lmodule18:
    .asciz  "CI.dll"
    .zero   1
.Lname205:
    .short  11
    .asciz  "MesDecodeBufferHandleCreate"
.Lname200:
    .short  64
    .asciz  "RpcExceptionFilter"
    .zero   1
.Lname201:
    .short  16
    .asciz  "MesHandleFree"
.Lname202:
    .short  15
    .asciz  "MesEncodeIncrementalHandleCreate"
    .zero   1
.Lname203:
    .short  17
    .asciz  "MesIncrementalHandleReset"
.Lname204:
    .short  45
    .asciz  "NdrMesTypeDecode3"
.Lname206:
    .short  48
    .asciz  "NdrMesTypeEncode3"
.Lmodule19:
    .asciz  "msrpc.sys"
.Lname207:
    .short  18
    .asciz  "BCryptExportKey"
.Lmodule20:
    .asciz  "cng.sys"
.Lname85:
    .short  1
    .asciz  "AccelAcquireResourcesAsync"
    .zero   1
.Lname208:
    .short  2
    .asciz  "CimfsSetBootInformation"
.Lname209:
    .short  0
    .asciz  "CimfsMountBootVolume"
    .zero   1
.Lname210:
    .short  6
    .asciz  "CompositefsSetBootInformation"
.Lmodule21:
    .asciz  "ext-ms-win-ntos-globmerger-l1-1-0.dll"
