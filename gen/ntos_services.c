#if defined(__x86_64__)
#define REGISTER_ARGS 4
#else
#define REGISTER_ARGS 8
#endif
#define STACK_ARGS(n) ((n) > REGISTER_ARGS ? (n) - REGISTER_ARGS : 0)
#include "mime_svc_nt.h"

void KiRegisterService(unsigned int number, void *routine, unsigned char stack_args);
void NtAccessCheck(void);
void NtAccessCheckByType(void);
void NtCopyFileChunk(void);
void NtLoadDriver(void);
void NtUnloadDriver(void);
void NtAddAtom(void);
void NtAddAtomEx(void);
void NtAdjustGroupsToken(void);
void NtAdjustPrivilegesToken(void);
void NtPrivilegeCheck(void);
void NtAlertThread(void);
void NtAlertThreadByThreadId(void);
void NtAlertThreadByThreadIdEx(void);
void NtConnectPort(void);
void NtAlpcSendWaitReceivePort(void);
void NtAlpcAcceptConnectPort(void);
void NtAlpcCancelMessage(void);
void NtAlpcConnectPort(void);
void NtAlpcConnectPortEx(void);
void NtAlpcCreatePort(void);
void NtAlpcCreatePortSection(void);
void NtAlpcCreateResourceReserve(void);
void NtAlpcCreateSectionView(void);
void NtAlpcCreateSecurityContext(void);
void NtAlpcDeletePortSection(void);
void NtAlpcDeleteResourceReserve(void);
void NtAlpcDeleteSectionView(void);
void NtAlpcDeleteSecurityContext(void);
void NtAlpcDisconnectPort(void);
void NtAlpcImpersonateClientContainerOfPort(void);
void NtAlpcImpersonateClientOfPort(void);
void NtAlpcOpenSenderProcess(void);
void NtAlpcOpenSenderThread(void);
void NtAlpcQueryInformation(void);
void NtAlpcQueryInformationMessage(void);
void NtAlpcRevokeSecurityContext(void);
void NtAlpcSetInformation(void);
void NtAllocateLocallyUniqueId(void);
void NtAllocateReserveObject(void);
void NtCompareTokens(void);
void NtQuerySemaphore(void);
void NtQueryEvent(void);
void NtCreateWaitCompletionPacket(void);
void NtAssociateWaitCompletionPacket(void);
void NtCancelWaitCompletionPacket(void);
void NtAllocateVirtualMemory(void);
void NtAllocateVirtualMemoryEx(void);
void NtApphelpCacheControl(void);
void NtAssignProcessToJobObject(void);
void NtCallbackReturn(void);
void NtCancelIoFile(void);
void NtCancelIoFileEx(void);
void NtCancelSynchronousIoFile(void);
void NtCancelTimer(void);
void NtClearEvent(void);
void NtClose(void);
void NtContinue(void);
void NtContinueEx(void);
void NtCreateDirectoryObject(void);
void NtCreateEvent(void);
void NtCreateKeyedEvent(void);
void NtOpenKeyedEvent(void);
void NtWaitForKeyedEvent(void);
void NtReleaseKeyedEvent(void);
void NtCreateFile(void);
void NtCreateIoCompletion(void);
void NtCreateJobObject(void);
void NtCreateKey(void);
void NtCreateLowBoxToken(void);
void NtCreateMutant(void);
void NtCreateNamedPipeFile(void);
void NtCreateSection(void);
void NtCreateSemaphore(void);
void NtCreateDebugObject(void);
void NtLockVirtualMemory(void);
void NtUnlockVirtualMemory(void);
void NtSetInformationDebugObject(void);
void NtWaitForDebugEvent(void);
void NtDebugActiveProcess(void);
void NtDebugContinue(void);
void NtRemoveProcessDebug(void);
void NtCreateSymbolicLinkObject(void);
void NtCreateThreadEx(void);
void NtCreateTimer(void);
void NtCreateToken(void);
void NtCreateUserProcess(void);
void NtCreateWnfStateName(void);
void NtDelayExecution(void);
void NtDeleteAtom(void);
void NtDeleteKey(void);
void NtDeleteValueKey(void);
void NtDeleteWnfStateData(void);
void NtDeleteWnfStateName(void);
void NtDeviceIoControlFile(void);
void NtDisplayString(void);
void NtRaiseHardError(void);
void NtDuplicateObject(void);
void NtDuplicateToken(void);
void NtEnumerateKey(void);
void NtEnumerateSystemEnvironmentValuesEx(void);
void NtEnumerateValueKey(void);
void NtQueryMultipleValueKey(void);
void NtFilterToken(void);
void NtFindAtom(void);
void NtFlushBuffersFile(void);
void NtFlushBuffersFileEx(void);
void NtFlushInstructionCache(void);
void NtFlushKey(void);
void NtFlushProcessWriteBuffers(void);
void NtFlushVirtualMemory(void);
void NtFreeVirtualMemory(void);
void NtFsControlFile(void);
void NtGetCompleteWnfStateSubscription(void);
void NtGetContextThread(void);
void NtGetCurrentProcessorNumber(void);
void NtGetTickCount(void);
void NtGetWriteWatch(void);
void NtImpersonateAnonymousToken(void);
void NtInitiatePowerAction(void);
void NtPowerInformation(void);
void NtIsProcessInJob(void);
void NtLoadKey(void);
void NtLoadKey2(void);
void NtLoadKeyEx(void);
void NtMakeTemporaryObject(void);
void NtMapViewOfSection(void);
void NtMapViewOfSectionEx(void);
void NtNotifyChangeDirectoryFile(void);
void NtNotifyChangeDirectoryFileEx(void);
void NtNotifyChangeKey(void);
void NtNotifyChangeMultipleKeys(void);
void NtOpenDirectoryObject(void);
void NtOpenEvent(void);
void NtOpenFile(void);
void NtOpenIoCompletion(void);
void NtOpenJobObject(void);
void NtOpenKey(void);
void NtOpenKeyEx(void);
void NtOpenMutant(void);
void NtOpenProcess(void);
void NtOpenProcessToken(void);
void NtOpenProcessTokenEx(void);
void NtOpenSection(void);
void NtOpenSemaphore(void);
void NtOpenSymbolicLinkObject(void);
void NtOpenThread(void);
void NtOpenThreadToken(void);
void NtOpenThreadTokenEx(void);
void NtOpenTimer(void);
void NtPlugPlayControl(void);
void NtProtectVirtualMemory(void);
void NtPulseEvent(void);
void NtQueryAttributesFile(void);
void NtQueryDebugFilterState(void);
void NtSystemDebugControl(void);
void NtSetDebugFilterState(void);
void NtQueryDefaultLocale(void);
void NtQueryDefaultUILanguage(void);
void NtQueryDirectoryFile(void);
void NtQueryDirectoryFileEx(void);
void NtQueryDirectoryObject(void);
void NtQueryFullAttributesFile(void);
void NtQueryInformationAtom(void);
void NtQueryInformationFile(void);
void NtQueryInformationJobObject(void);
void NtQueryInformationProcess(void);
void NtQueryInformationThread(void);
void NtQueryInformationToken(void);
void NtQueryInstallUILanguage(void);
void NtQueryIoCompletion(void);
void NtQueryKey(void);
void NtSetInformationKey(void);
void NtQueryLicenseValue(void);
void NtQuerySecurityPolicy(void);
void NtCreatePrivateNamespace(void);
void NtSetCachedSigningLevel(void);
void NtGetCachedSigningLevel(void);
void NtOpenPrivateNamespace(void);
void NtDeletePrivateNamespace(void);
void NtGetNlsSectionPtr(void);
void NtInitializeNlsFiles(void);
void NtInitializeRegistry(void);
void NtIsUILanguageComitted(void);
void NtGetMUIRegistryInfo(void);
void NtManageHotPatch(void);
void NtCreateTimer2(void);
void NtSetTimer2(void);
void NtCancelTimer2(void);
void NtCreateWorkerFactory(void);
void NtQueryInformationWorkerFactory(void);
void NtSetInformationWorkerFactory(void);
void NtShutdownWorkerFactory(void);
void NtReleaseWorkerFactoryWorker(void);
void NtWorkerFactoryWorkerReady(void);
void NtWaitForWorkViaWorkerFactory(void);
void NtQueryObject(void);
void NtQueryPerformanceCounter(void);
void NtQueryAuxiliaryCounterFrequency(void);
void NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(void);
void NtQuerySection(void);
void NtQuerySecurityObject(void);
void NtQuerySecurityAttributesToken(void);
void NtQuerySymbolicLinkObject(void);
void NtQuerySystemInformation(void);
void NtQuerySystemEnvironmentValue(void);
void NtQuerySystemEnvironmentValueEx(void);
void NtSetSystemEnvironmentValue(void);
void NtSetSystemEnvironmentValueEx(void);
void NtQuerySystemTime(void);
void NtQueryTimerResolution(void);
void NtQueryValueKey(void);
void NtQueryVirtualMemory(void);
void NtQueryVolumeInformationFile(void);
void NtSetVolumeInformationFile(void);
void NtQueryWnfStateData(void);
void NtQueryWnfStateNameInformation(void);
void NtQueueApcThread(void);
void NtQueueApcThreadEx(void);
void NtQueueApcThreadEx2(void);
void NtRaiseException(void);
void NtReadFile(void);
void NtReadFileScatter(void);
void NtWriteFileGather(void);
void NtLockFile(void);
void NtUnlockFile(void);
void NtReadVirtualMemory(void);
void NtReleaseMutant(void);
void NtReleaseSemaphore(void);
void NtRemoveIoCompletion(void);
void NtRemoveIoCompletionEx(void);
void NtResetEvent(void);
void NtResetWriteWatch(void);
void NtResumeProcess(void);
void NtResumeThread(void);
void NtSetContextThread(void);
void NtSetEvent(void);
void NtSetInformationFile(void);
void NtSetInformationJobObject(void);
void NtSetInformationObject(void);
void NtSetInformationProcess(void);
void NtSetInformationThread(void);
void NtSetInformationToken(void);
void NtSetInformationVirtualMemory(void);
void NtSetIoCompletion(void);
void NtSetIoCompletionEx(void);
void NtSetSecurityObject(void);
void NtSetSystemInformation(void);
void NtSetTimer(void);
void NtSetTimerEx(void);
void NtSetTimerResolution(void);
void NtSetValueKey(void);
void NtSetWnfProcessNotificationEvent(void);
void NtShutdownSystem(void);
void NtSignalAndWaitForSingleObject(void);
void NtSubscribeWnfStateChange(void);
void NtSuspendProcess(void);
void NtSuspendThread(void);
void NtTerminateJobObject(void);
void NtTerminateProcess(void);
void NtTerminateThread(void);
void NtTestAlert(void);
void NtTraceControl(void);
void NtTraceEvent(void);
void NtUnloadKey(void);
void NtUnloadKey2(void);
void NtUnloadKeyEx(void);
void NtAreMappedFilesTheSame(void);
void NtUnmapViewOfSection(void);
void NtUnmapViewOfSectionEx(void);
void NtUnsubscribeWnfStateChange(void);
void NtUpdateWnfStateData(void);
void NtWaitForAlertByThreadId(void);
void NtWaitForMultipleObjects(void);
void NtWaitForMultipleObjects32(void);
void NtWaitForSingleObject(void);
void NtWriteFile(void);
void NtWriteVirtualMemory(void);
void NtYieldExecution(void);
void NtCompareObjects(void);
void NtGetNextProcess(void);
void NtGetNextThread(void);
void NtQueryMutant(void);

#ifdef MIME_KERNEL_LAYOUT
void NtCreateTransactionManager(void);
void NtOpenTransactionManager(void);
void NtRenameTransactionManager(void);
void NtRollforwardTransactionManager(void);
void NtRecoverTransactionManager(void);
void NtQueryInformationTransactionManager(void);
void NtSetInformationTransactionManager(void);
void NtEnumerateTransactionObject(void);
void NtCreateTransaction(void);
void NtOpenTransaction(void);
void NtQueryInformationTransaction(void);
void NtSetInformationTransaction(void);
void NtCommitTransaction(void);
void NtRollbackTransaction(void);
void NtCreateEnlistment(void);
void NtOpenEnlistment(void);
void NtQueryInformationEnlistment(void);
void NtSetInformationEnlistment(void);
void NtRecoverEnlistment(void);
void NtPrePrepareEnlistment(void);
void NtPrepareEnlistment(void);
void NtCommitEnlistment(void);
void NtRollbackEnlistment(void);
void NtPrePrepareComplete(void);
void NtPrepareComplete(void);
void NtCommitComplete(void);
void NtReadOnlyEnlistment(void);
void NtRollbackComplete(void);
void NtSinglePhaseReject(void);
void NtCreateResourceManager(void);
void NtDeleteFile(void);
void NtQueryEaFile(void);
void NtCreatePartition(void);
void NtOpenPartition(void);
void NtSetQuotaInformationFile(void);
void NtQueryQuotaInformationFile(void);
void NtSetEaFile(void);
void NtQueryInformationByName(void);
void NtManagePartition(void);
void NtOpenResourceManager(void);
void NtRecoverResourceManager(void);
void NtGetNotificationResourceManager(void);
void NtQueryInformationResourceManager(void);
void NtSetInformationResourceManager(void);
void NtRegisterProtocolAddressInformation(void);
void NtPropagationComplete(void);
void NtPropagationFailed(void);
void NtFreezeTransactions(void);
void NtThawTransactions(void);
#endif
void NtQueryTimer(void);
void NtSetSystemTime(void);
void NtSetThreadExecutionState(void);
void NtCreateSectionEx(void);
void NtExtendSection(void);
void NtImpersonateThread(void);
void NtAllocateUuids(void);
void NtSetUuidSeed(void);
void NtCreateProcess(void);
void NtCreateProcessEx(void);
void NtCreateThread(void);
void NtSetEventEx(void);
void NtSetEventBoostPriority(void);
void NtGetCurrentProcessorNumberEx(void);
void NtReadVirtualMemoryEx(void);
void NtCreateIRTimer(void);
void NtSetIRTimer(void);
void NtFlushWriteBuffer(void);
void NtCreatePort(void);
void NtCreateWaitablePort(void);
void NtSecureConnectPort(void);
void NtListenPort(void);
void NtAcceptConnectPort(void);
void NtCompleteConnectPort(void);
void NtRequestPort(void);
void NtRequestWaitReplyPort(void);
void NtReplyPort(void);
void NtReplyWaitReplyPort(void);
void NtReplyWaitReceivePort(void);
void NtReplyWaitReceivePortEx(void);
void NtReadRequestData(void);
void NtWriteRequestData(void);
void NtImpersonateClientOfPort(void);
void NtQueryInformationPort(void);
void NtQueryPortInformationProcess(void);
void NtRegisterThreadTerminatePort(void);
void NtSetDefaultHardErrorPort(void);
void NtCreateIoRing(void);
void NtSubmitIoRing(void);
void NtQueryIoRingCapabilities(void);
void NtSetInformationIoRing(void);
void NtCreateDirectoryObjectEx(void);
void NtMakePermanentObject(void);
void NtSetInformationSymbolicLink(void);
void NtSetDefaultLocale(void);
void NtSetDefaultUILanguage(void);
void NtFlushInstallUILanguage(void);
void NtSetCachedSigningLevel2(void);
void NtCompareSigningLevels(void);
void NtCreateEventPair(void);
void NtOpenEventPair(void);
void NtSetHighEventPair(void);
void NtSetLowEventPair(void);
void NtWaitHighEventPair(void);
void NtWaitLowEventPair(void);
void NtSetHighWaitLowEventPair(void);
void NtSetLowWaitHighEventPair(void);
void NtGetDevicePowerState(void);
void NtIsSystemResumeAutomatic(void);
void NtSetSystemPowerState(void);
void NtSaveKey(void);
void NtSaveKeyEx(void);
void NtSaveMergedKeys(void);
void NtRestoreKey(void);
void NtReplaceKey(void);
void NtRenameKey(void);
void NtLoadKey3(void);
void NtCompactKeys(void);
void NtCompressKey(void);
void NtLockRegistryKey(void);
void NtFreezeRegistry(void);
void NtThawRegistry(void);
void NtQueryOpenSubKeys(void);
void NtQueryOpenSubKeysEx(void);
void NtCreateRegistryTransaction(void);
void NtOpenRegistryTransaction(void);
void NtCommitRegistryTransaction(void);
void NtRollbackRegistryTransaction(void);
void NtCreateKeyTransacted(void);
void NtOpenKeyTransacted(void);
void NtOpenKeyTransactedEx(void);
void NtCreateJobSet(void);
void NtAlertResumeThread(void);
void NtAlertMultipleThreadByThreadId(void);
void NtCreateThreadStateChange(void);
void NtChangeThreadState(void);
void NtCreateProcessStateChange(void);
void NtChangeProcessState(void);
void NtAcquireProcessActivityReference(void);
void NtCreateCrossVmEvent(void);
void NtCreateCrossVmMutant(void);
void NtAcquireCrossVmMutant(void);
void NtOpenSession(void);
void NtNotifyChangeSession(void);
void NtDisableLastKnownGood(void);
void NtEnableLastKnownGood(void);
void NtSerializeBoot(void);
void NtLockProductActivationKeys(void);
void NtDrawText(void);
void NtDirectGraphicsCall(void);
void NtAccessCheckAndAuditAlarm(void);
void NtAccessCheckByTypeAndAuditAlarm(void);
void NtAccessCheckByTypeResultList(void);
void NtAccessCheckByTypeResultListAndAuditAlarm(void);
void NtAccessCheckByTypeResultListAndAuditAlarmByHandle(void);
void NtCloseObjectAuditAlarm(void);
void NtDeleteObjectAuditAlarm(void);
void NtOpenObjectAuditAlarm(void);
void NtPrivilegeObjectAuditAlarm(void);
void NtPrivilegedServiceAuditAlarm(void);
void NtCreateTokenEx(void);
void NtFilterTokenEx(void);
void NtAdjustTokenClaimsAndDeviceGroups(void);
void NtRevertContainerImpersonation(void);
void NtAddBootEntry(void);
void NtDeleteBootEntry(void);
void NtModifyBootEntry(void);
void NtEnumerateBootEntries(void);
void NtQueryBootEntryOrder(void);
void NtSetBootEntryOrder(void);
void NtQueryBootOptions(void);
void NtSetBootOptions(void);
void NtAddDriverEntry(void);
void NtDeleteDriverEntry(void);
void NtModifyDriverEntry(void);
void NtEnumerateDriverEntries(void);
void NtQueryDriverEntryOrder(void);
void NtSetDriverEntryOrder(void);
void NtTranslateFilePath(void);
void NtFilterBootOption(void);
void NtAllocateUserPhysicalPages(void);
void NtAllocateUserPhysicalPagesEx(void);
void NtFreeUserPhysicalPages(void);
void NtMapUserPhysicalPages(void);
void NtMapUserPhysicalPagesScatter(void);
void NtCreatePagingFile(void);
void NtPssCaptureVaSpaceBulk(void);
void NtMapCMFModule(void);
void NtCreateEnclave(void);
void NtLoadEnclaveData(void);
void NtInitializeEnclave(void);
void NtCallEnclave(void);
void NtTerminateEnclave(void);
void NtCreateProfile(void);
void NtCreateProfileEx(void);
void NtStartProfile(void);
void NtStopProfile(void);
void NtQueryIntervalProfile(void);
void NtSetIntervalProfile(void);
void NtCreateCpuPartition(void);
void NtOpenCpuPartition(void);
void NtQueryInformationCpuPartition(void);
void NtSetInformationCpuPartition(void);
void NtReplacePartitionUnit(void);
void NtSetLdtEntries(void);
void NtVdmControl(void);
void NtUmsThreadYield(void);
void NtCreateMailslotFile(void);

void KiInitializeSystemServices(void)
{
#ifdef MIME_SVC_NtAccessCheck
    KiRegisterService(MIME_SVC_NtAccessCheck, (void *)NtAccessCheck, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtAccessCheckByType
    KiRegisterService(MIME_SVC_NtAccessCheckByType, (void *)NtAccessCheckByType, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtCopyFileChunk
    KiRegisterService(MIME_SVC_NtCopyFileChunk, (void *)NtCopyFileChunk, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtAddAtom
    KiRegisterService(MIME_SVC_NtAddAtom, (void *)NtAddAtom, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAddAtomEx
    KiRegisterService(MIME_SVC_NtAddAtomEx, (void *)NtAddAtomEx, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtAdjustGroupsToken
    KiRegisterService(MIME_SVC_NtAdjustGroupsToken, (void *)NtAdjustGroupsToken, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAdjustPrivilegesToken
    KiRegisterService(MIME_SVC_NtAdjustPrivilegesToken, (void *)NtAdjustPrivilegesToken, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtPrivilegeCheck
    KiRegisterService(MIME_SVC_NtPrivilegeCheck, (void *)NtPrivilegeCheck, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlertThread
    KiRegisterService(MIME_SVC_NtAlertThread, (void *)NtAlertThread, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtAlertThreadByThreadId
    KiRegisterService(MIME_SVC_NtAlertThreadByThreadId, (void *)NtAlertThreadByThreadId, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtConnectPort
    KiRegisterService(MIME_SVC_NtConnectPort, (void *)NtConnectPort, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtAlpcSendWaitReceivePort
    KiRegisterService(MIME_SVC_NtAlpcSendWaitReceivePort, (void *)NtAlpcSendWaitReceivePort, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtAlpcAcceptConnectPort
    KiRegisterService(MIME_SVC_NtAlpcAcceptConnectPort, (void *)NtAlpcAcceptConnectPort, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtAlpcCancelMessage
    KiRegisterService(MIME_SVC_NtAlpcCancelMessage, (void *)NtAlpcCancelMessage, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcConnectPort
    KiRegisterService(MIME_SVC_NtAlpcConnectPort, (void *)NtAlpcConnectPort, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtAlpcConnectPortEx
    KiRegisterService(MIME_SVC_NtAlpcConnectPortEx, (void *)NtAlpcConnectPortEx, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtAlpcCreatePort
    KiRegisterService(MIME_SVC_NtAlpcCreatePort, (void *)NtAlpcCreatePort, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcCreatePortSection
    KiRegisterService(MIME_SVC_NtAlpcCreatePortSection, (void *)NtAlpcCreatePortSection, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAlpcCreateResourceReserve
    KiRegisterService(MIME_SVC_NtAlpcCreateResourceReserve, (void *)NtAlpcCreateResourceReserve, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtAlpcCreateSectionView
    KiRegisterService(MIME_SVC_NtAlpcCreateSectionView, (void *)NtAlpcCreateSectionView, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcCreateSecurityContext
    KiRegisterService(MIME_SVC_NtAlpcCreateSecurityContext, (void *)NtAlpcCreateSecurityContext, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcDeletePortSection
    KiRegisterService(MIME_SVC_NtAlpcDeletePortSection, (void *)NtAlpcDeletePortSection, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcDeleteResourceReserve
    KiRegisterService(MIME_SVC_NtAlpcDeleteResourceReserve, (void *)NtAlpcDeleteResourceReserve, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcDeleteSectionView
    KiRegisterService(MIME_SVC_NtAlpcDeleteSectionView, (void *)NtAlpcDeleteSectionView, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcDeleteSecurityContext
    KiRegisterService(MIME_SVC_NtAlpcDeleteSecurityContext, (void *)NtAlpcDeleteSecurityContext, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcDisconnectPort
    KiRegisterService(MIME_SVC_NtAlpcDisconnectPort, (void *)NtAlpcDisconnectPort, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAlpcImpersonateClientContainerOfPort
    KiRegisterService(MIME_SVC_NtAlpcImpersonateClientContainerOfPort, (void *)NtAlpcImpersonateClientContainerOfPort, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcImpersonateClientOfPort
    KiRegisterService(MIME_SVC_NtAlpcImpersonateClientOfPort, (void *)NtAlpcImpersonateClientOfPort, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcOpenSenderProcess
    KiRegisterService(MIME_SVC_NtAlpcOpenSenderProcess, (void *)NtAlpcOpenSenderProcess, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAlpcOpenSenderThread
    KiRegisterService(MIME_SVC_NtAlpcOpenSenderThread, (void *)NtAlpcOpenSenderThread, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAlpcQueryInformation
    KiRegisterService(MIME_SVC_NtAlpcQueryInformation, (void *)NtAlpcQueryInformation, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtAlpcQueryInformationMessage
    KiRegisterService(MIME_SVC_NtAlpcQueryInformationMessage, (void *)NtAlpcQueryInformationMessage, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAlpcRevokeSecurityContext
    KiRegisterService(MIME_SVC_NtAlpcRevokeSecurityContext, (void *)NtAlpcRevokeSecurityContext, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlpcSetInformation
    KiRegisterService(MIME_SVC_NtAlpcSetInformation, (void *)NtAlpcSetInformation, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtAlertThreadByThreadIdEx
    KiRegisterService(MIME_SVC_NtAlertThreadByThreadIdEx, (void *)NtAlertThreadByThreadIdEx, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAllocateLocallyUniqueId
    KiRegisterService(MIME_SVC_NtAllocateLocallyUniqueId, (void *)NtAllocateLocallyUniqueId, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtCompareTokens
    KiRegisterService(MIME_SVC_NtCompareTokens, (void *)NtCompareTokens, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtQuerySemaphore
    KiRegisterService(MIME_SVC_NtQuerySemaphore, (void *)NtQuerySemaphore, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryEvent
    KiRegisterService(MIME_SVC_NtQueryEvent, (void *)NtQueryEvent, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateWaitCompletionPacket
    KiRegisterService(MIME_SVC_NtCreateWaitCompletionPacket, (void *)NtCreateWaitCompletionPacket, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAssociateWaitCompletionPacket
    KiRegisterService(MIME_SVC_NtAssociateWaitCompletionPacket, (void *)NtAssociateWaitCompletionPacket, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtCancelWaitCompletionPacket
    KiRegisterService(MIME_SVC_NtCancelWaitCompletionPacket, (void *)NtCancelWaitCompletionPacket, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAllocateVirtualMemory
    KiRegisterService(MIME_SVC_NtAllocateVirtualMemory, (void *)NtAllocateVirtualMemory, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAllocateVirtualMemoryEx
    KiRegisterService(MIME_SVC_NtAllocateVirtualMemoryEx, (void *)NtAllocateVirtualMemoryEx, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtApphelpCacheControl
    KiRegisterService(MIME_SVC_NtApphelpCacheControl, (void *)NtApphelpCacheControl, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAssignProcessToJobObject
    KiRegisterService(MIME_SVC_NtAssignProcessToJobObject, (void *)NtAssignProcessToJobObject, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCallbackReturn
    KiRegisterService(MIME_SVC_NtCallbackReturn, (void *)NtCallbackReturn, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCancelIoFile
    KiRegisterService(MIME_SVC_NtCancelIoFile, (void *)NtCancelIoFile, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCancelIoFileEx
    KiRegisterService(MIME_SVC_NtCancelIoFileEx, (void *)NtCancelIoFileEx, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCancelSynchronousIoFile
    KiRegisterService(MIME_SVC_NtCancelSynchronousIoFile, (void *)NtCancelSynchronousIoFile, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCancelTimer
    KiRegisterService(MIME_SVC_NtCancelTimer, (void *)NtCancelTimer, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtClearEvent
    KiRegisterService(MIME_SVC_NtClearEvent, (void *)NtClearEvent, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtClose
    KiRegisterService(MIME_SVC_NtClose, (void *)NtClose, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtContinue
    KiRegisterService(MIME_SVC_NtContinue, (void *)NtContinue, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtContinueEx
    KiRegisterService(MIME_SVC_NtContinueEx, (void *)NtContinueEx, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateDirectoryObject
    KiRegisterService(MIME_SVC_NtCreateDirectoryObject, (void *)NtCreateDirectoryObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCreateEvent
    KiRegisterService(MIME_SVC_NtCreateEvent, (void *)NtCreateEvent, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateKeyedEvent
    KiRegisterService(MIME_SVC_NtCreateKeyedEvent, (void *)NtCreateKeyedEvent, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenKeyedEvent
    KiRegisterService(MIME_SVC_NtOpenKeyedEvent, (void *)NtOpenKeyedEvent, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtWaitForKeyedEvent
    KiRegisterService(MIME_SVC_NtWaitForKeyedEvent, (void *)NtWaitForKeyedEvent, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtReleaseKeyedEvent
    KiRegisterService(MIME_SVC_NtReleaseKeyedEvent, (void *)NtReleaseKeyedEvent, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtLoadDriver
    KiRegisterService(MIME_SVC_NtLoadDriver, (void *)NtLoadDriver, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtUnloadDriver
    KiRegisterService(MIME_SVC_NtUnloadDriver, (void *)NtUnloadDriver, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtCreateFile
    KiRegisterService(MIME_SVC_NtCreateFile, (void *)NtCreateFile, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtCreateIoCompletion
    KiRegisterService(MIME_SVC_NtCreateIoCompletion, (void *)NtCreateIoCompletion, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateJobObject
    KiRegisterService(MIME_SVC_NtCreateJobObject, (void *)NtCreateJobObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCreateKey
    KiRegisterService(MIME_SVC_NtCreateKey, (void *)NtCreateKey, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtCreateLowBoxToken
    KiRegisterService(MIME_SVC_NtCreateLowBoxToken, (void *)NtCreateLowBoxToken, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtCreateMutant
    KiRegisterService(MIME_SVC_NtCreateMutant, (void *)NtCreateMutant, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateNamedPipeFile
    KiRegisterService(MIME_SVC_NtCreateNamedPipeFile, (void *)NtCreateNamedPipeFile, STACK_ARGS(14));
#endif
#ifdef MIME_SVC_NtCreateSection
    KiRegisterService(MIME_SVC_NtCreateSection, (void *)NtCreateSection, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtCreateSemaphore
    KiRegisterService(MIME_SVC_NtCreateSemaphore, (void *)NtCreateSemaphore, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtLockVirtualMemory
    KiRegisterService(MIME_SVC_NtLockVirtualMemory, (void *)NtLockVirtualMemory, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtUnlockVirtualMemory
    KiRegisterService(MIME_SVC_NtUnlockVirtualMemory, (void *)NtUnlockVirtualMemory, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateDebugObject
    KiRegisterService(MIME_SVC_NtCreateDebugObject, (void *)NtCreateDebugObject, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetInformationDebugObject
    KiRegisterService(MIME_SVC_NtSetInformationDebugObject, (void *)NtSetInformationDebugObject, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtWaitForDebugEvent
    KiRegisterService(MIME_SVC_NtWaitForDebugEvent, (void *)NtWaitForDebugEvent, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtDebugActiveProcess
    KiRegisterService(MIME_SVC_NtDebugActiveProcess, (void *)NtDebugActiveProcess, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDebugContinue
    KiRegisterService(MIME_SVC_NtDebugContinue, (void *)NtDebugContinue, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtRemoveProcessDebug
    KiRegisterService(MIME_SVC_NtRemoveProcessDebug, (void *)NtRemoveProcessDebug, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateSymbolicLinkObject
    KiRegisterService(MIME_SVC_NtCreateSymbolicLinkObject, (void *)NtCreateSymbolicLinkObject, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateThreadEx
    KiRegisterService(MIME_SVC_NtCreateThreadEx, (void *)NtCreateThreadEx, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtCreateTimer
    KiRegisterService(MIME_SVC_NtCreateTimer, (void *)NtCreateTimer, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateToken
    KiRegisterService(MIME_SVC_NtCreateToken, (void *)NtCreateToken, STACK_ARGS(13));
#endif
#ifdef MIME_SVC_NtCreateUserProcess
    KiRegisterService(MIME_SVC_NtCreateUserProcess, (void *)NtCreateUserProcess, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtCreateWnfStateName
    KiRegisterService(MIME_SVC_NtCreateWnfStateName, (void *)NtCreateWnfStateName, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtDelayExecution
    KiRegisterService(MIME_SVC_NtDelayExecution, (void *)NtDelayExecution, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDeleteAtom
    KiRegisterService(MIME_SVC_NtDeleteAtom, (void *)NtDeleteAtom, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtDeleteKey
    KiRegisterService(MIME_SVC_NtDeleteKey, (void *)NtDeleteKey, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtDeleteValueKey
    KiRegisterService(MIME_SVC_NtDeleteValueKey, (void *)NtDeleteValueKey, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDeleteWnfStateData
    KiRegisterService(MIME_SVC_NtDeleteWnfStateData, (void *)NtDeleteWnfStateData, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDeleteWnfStateName
    KiRegisterService(MIME_SVC_NtDeleteWnfStateName, (void *)NtDeleteWnfStateName, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtDeviceIoControlFile
    KiRegisterService(MIME_SVC_NtDeviceIoControlFile, (void *)NtDeviceIoControlFile, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtDisplayString
    KiRegisterService(MIME_SVC_NtDisplayString, (void *)NtDisplayString, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtRaiseHardError
    KiRegisterService(MIME_SVC_NtRaiseHardError, (void *)NtRaiseHardError, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtDuplicateObject
    KiRegisterService(MIME_SVC_NtDuplicateObject, (void *)NtDuplicateObject, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtDuplicateToken
    KiRegisterService(MIME_SVC_NtDuplicateToken, (void *)NtDuplicateToken, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtEnumerateKey
    KiRegisterService(MIME_SVC_NtEnumerateKey, (void *)NtEnumerateKey, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtEnumerateSystemEnvironmentValuesEx
    KiRegisterService(MIME_SVC_NtEnumerateSystemEnvironmentValuesEx, (void *)NtEnumerateSystemEnvironmentValuesEx, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtEnumerateValueKey
    KiRegisterService(MIME_SVC_NtEnumerateValueKey, (void *)NtEnumerateValueKey, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueryMultipleValueKey
    KiRegisterService(MIME_SVC_NtQueryMultipleValueKey, (void *)NtQueryMultipleValueKey, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtFilterToken
    KiRegisterService(MIME_SVC_NtFilterToken, (void *)NtFilterToken, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtFindAtom
    KiRegisterService(MIME_SVC_NtFindAtom, (void *)NtFindAtom, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtFlushBuffersFile
    KiRegisterService(MIME_SVC_NtFlushBuffersFile, (void *)NtFlushBuffersFile, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtFlushBuffersFileEx
    KiRegisterService(MIME_SVC_NtFlushBuffersFileEx, (void *)NtFlushBuffersFileEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtFlushInstructionCache
    KiRegisterService(MIME_SVC_NtFlushInstructionCache, (void *)NtFlushInstructionCache, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtFlushKey
    KiRegisterService(MIME_SVC_NtFlushKey, (void *)NtFlushKey, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtFlushProcessWriteBuffers
    KiRegisterService(MIME_SVC_NtFlushProcessWriteBuffers, (void *)NtFlushProcessWriteBuffers, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtFlushVirtualMemory
    KiRegisterService(MIME_SVC_NtFlushVirtualMemory, (void *)NtFlushVirtualMemory, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtFreeVirtualMemory
    KiRegisterService(MIME_SVC_NtFreeVirtualMemory, (void *)NtFreeVirtualMemory, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtFsControlFile
    KiRegisterService(MIME_SVC_NtFsControlFile, (void *)NtFsControlFile, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtGetCompleteWnfStateSubscription
    KiRegisterService(MIME_SVC_NtGetCompleteWnfStateSubscription, (void *)NtGetCompleteWnfStateSubscription, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtGetContextThread
    KiRegisterService(MIME_SVC_NtGetContextThread, (void *)NtGetContextThread, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtGetCurrentProcessorNumber
    KiRegisterService(MIME_SVC_NtGetCurrentProcessorNumber, (void *)NtGetCurrentProcessorNumber, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtGetTickCount
    KiRegisterService(MIME_SVC_NtGetTickCount, (void *)NtGetTickCount, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtGetWriteWatch
    KiRegisterService(MIME_SVC_NtGetWriteWatch, (void *)NtGetWriteWatch, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtImpersonateAnonymousToken
    KiRegisterService(MIME_SVC_NtImpersonateAnonymousToken, (void *)NtImpersonateAnonymousToken, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtInitiatePowerAction
    KiRegisterService(MIME_SVC_NtInitiatePowerAction, (void *)NtInitiatePowerAction, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtPowerInformation
    KiRegisterService(MIME_SVC_NtPowerInformation, (void *)NtPowerInformation, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtIsProcessInJob
    KiRegisterService(MIME_SVC_NtIsProcessInJob, (void *)NtIsProcessInJob, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtLoadKey
    KiRegisterService(MIME_SVC_NtLoadKey, (void *)NtLoadKey, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtLoadKey2
    KiRegisterService(MIME_SVC_NtLoadKey2, (void *)NtLoadKey2, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtLoadKeyEx
    KiRegisterService(MIME_SVC_NtLoadKeyEx, (void *)NtLoadKeyEx, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtMakeTemporaryObject
    KiRegisterService(MIME_SVC_NtMakeTemporaryObject, (void *)NtMakeTemporaryObject, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtMapViewOfSection
    KiRegisterService(MIME_SVC_NtMapViewOfSection, (void *)NtMapViewOfSection, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtMapViewOfSectionEx
    KiRegisterService(MIME_SVC_NtMapViewOfSectionEx, (void *)NtMapViewOfSectionEx, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtNotifyChangeDirectoryFile
    KiRegisterService(MIME_SVC_NtNotifyChangeDirectoryFile, (void *)NtNotifyChangeDirectoryFile, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtNotifyChangeDirectoryFileEx
    KiRegisterService(MIME_SVC_NtNotifyChangeDirectoryFileEx, (void *)NtNotifyChangeDirectoryFileEx, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtNotifyChangeKey
    KiRegisterService(MIME_SVC_NtNotifyChangeKey, (void *)NtNotifyChangeKey, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtNotifyChangeMultipleKeys
    KiRegisterService(MIME_SVC_NtNotifyChangeMultipleKeys, (void *)NtNotifyChangeMultipleKeys, STACK_ARGS(12));
#endif
#ifdef MIME_SVC_NtOpenDirectoryObject
    KiRegisterService(MIME_SVC_NtOpenDirectoryObject, (void *)NtOpenDirectoryObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenEvent
    KiRegisterService(MIME_SVC_NtOpenEvent, (void *)NtOpenEvent, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenFile
    KiRegisterService(MIME_SVC_NtOpenFile, (void *)NtOpenFile, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtOpenIoCompletion
    KiRegisterService(MIME_SVC_NtOpenIoCompletion, (void *)NtOpenIoCompletion, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenJobObject
    KiRegisterService(MIME_SVC_NtOpenJobObject, (void *)NtOpenJobObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenKey
    KiRegisterService(MIME_SVC_NtOpenKey, (void *)NtOpenKey, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenKeyEx
    KiRegisterService(MIME_SVC_NtOpenKeyEx, (void *)NtOpenKeyEx, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenMutant
    KiRegisterService(MIME_SVC_NtOpenMutant, (void *)NtOpenMutant, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenProcess
    KiRegisterService(MIME_SVC_NtOpenProcess, (void *)NtOpenProcess, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenProcessToken
    KiRegisterService(MIME_SVC_NtOpenProcessToken, (void *)NtOpenProcessToken, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenProcessTokenEx
    KiRegisterService(MIME_SVC_NtOpenProcessTokenEx, (void *)NtOpenProcessTokenEx, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenSection
    KiRegisterService(MIME_SVC_NtOpenSection, (void *)NtOpenSection, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenSemaphore
    KiRegisterService(MIME_SVC_NtOpenSemaphore, (void *)NtOpenSemaphore, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenSymbolicLinkObject
    KiRegisterService(MIME_SVC_NtOpenSymbolicLinkObject, (void *)NtOpenSymbolicLinkObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenThread
    KiRegisterService(MIME_SVC_NtOpenThread, (void *)NtOpenThread, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenThreadToken
    KiRegisterService(MIME_SVC_NtOpenThreadToken, (void *)NtOpenThreadToken, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenThreadTokenEx
    KiRegisterService(MIME_SVC_NtOpenThreadTokenEx, (void *)NtOpenThreadTokenEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtOpenTimer
    KiRegisterService(MIME_SVC_NtOpenTimer, (void *)NtOpenTimer, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtPlugPlayControl
    KiRegisterService(MIME_SVC_NtPlugPlayControl, (void *)NtPlugPlayControl, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtProtectVirtualMemory
    KiRegisterService(MIME_SVC_NtProtectVirtualMemory, (void *)NtProtectVirtualMemory, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtPulseEvent
    KiRegisterService(MIME_SVC_NtPulseEvent, (void *)NtPulseEvent, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryAttributesFile
    KiRegisterService(MIME_SVC_NtQueryAttributesFile, (void *)NtQueryAttributesFile, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetDebugFilterState
    KiRegisterService(MIME_SVC_NtSetDebugFilterState, (void *)NtSetDebugFilterState, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSystemDebugControl
    KiRegisterService(MIME_SVC_NtSystemDebugControl, (void *)NtSystemDebugControl, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueryDebugFilterState
    KiRegisterService(MIME_SVC_NtQueryDebugFilterState, (void *)NtQueryDebugFilterState, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryDefaultLocale
    KiRegisterService(MIME_SVC_NtQueryDefaultLocale, (void *)NtQueryDefaultLocale, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryDefaultUILanguage
    KiRegisterService(MIME_SVC_NtQueryDefaultUILanguage, (void *)NtQueryDefaultUILanguage, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtQueryDirectoryFile
    KiRegisterService(MIME_SVC_NtQueryDirectoryFile, (void *)NtQueryDirectoryFile, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtQueryDirectoryFileEx
    KiRegisterService(MIME_SVC_NtQueryDirectoryFileEx, (void *)NtQueryDirectoryFileEx, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtQueryDirectoryObject
    KiRegisterService(MIME_SVC_NtQueryDirectoryObject, (void *)NtQueryDirectoryObject, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtQueryFullAttributesFile
    KiRegisterService(MIME_SVC_NtQueryFullAttributesFile, (void *)NtQueryFullAttributesFile, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryInformationAtom
    KiRegisterService(MIME_SVC_NtQueryInformationAtom, (void *)NtQueryInformationAtom, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationFile
    KiRegisterService(MIME_SVC_NtQueryInformationFile, (void *)NtQueryInformationFile, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationJobObject
    KiRegisterService(MIME_SVC_NtQueryInformationJobObject, (void *)NtQueryInformationJobObject, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationProcess
    KiRegisterService(MIME_SVC_NtQueryInformationProcess, (void *)NtQueryInformationProcess, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationThread
    KiRegisterService(MIME_SVC_NtQueryInformationThread, (void *)NtQueryInformationThread, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationToken
    KiRegisterService(MIME_SVC_NtQueryInformationToken, (void *)NtQueryInformationToken, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInstallUILanguage
    KiRegisterService(MIME_SVC_NtQueryInstallUILanguage, (void *)NtQueryInstallUILanguage, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtQueryIoCompletion
    KiRegisterService(MIME_SVC_NtQueryIoCompletion, (void *)NtQueryIoCompletion, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryKey
    KiRegisterService(MIME_SVC_NtQueryKey, (void *)NtQueryKey, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationKey
    KiRegisterService(MIME_SVC_NtSetInformationKey, (void *)NtSetInformationKey, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtGetNlsSectionPtr
    KiRegisterService(MIME_SVC_NtGetNlsSectionPtr, (void *)NtGetNlsSectionPtr, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtInitializeNlsFiles
    KiRegisterService(MIME_SVC_NtInitializeNlsFiles, (void *)NtInitializeNlsFiles, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtInitializeRegistry
    KiRegisterService(MIME_SVC_NtInitializeRegistry, (void *)NtInitializeRegistry, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtIsUILanguageComitted
    KiRegisterService(MIME_SVC_NtIsUILanguageComitted, (void *)NtIsUILanguageComitted, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtGetMUIRegistryInfo
    KiRegisterService(MIME_SVC_NtGetMUIRegistryInfo, (void *)NtGetMUIRegistryInfo, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtManageHotPatch
    KiRegisterService(MIME_SVC_NtManageHotPatch, (void *)NtManageHotPatch, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateWorkerFactory
    KiRegisterService(MIME_SVC_NtCreateWorkerFactory, (void *)NtCreateWorkerFactory, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtQueryInformationWorkerFactory
    KiRegisterService(MIME_SVC_NtQueryInformationWorkerFactory, (void *)NtQueryInformationWorkerFactory, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationWorkerFactory
    KiRegisterService(MIME_SVC_NtSetInformationWorkerFactory, (void *)NtSetInformationWorkerFactory, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtShutdownWorkerFactory
    KiRegisterService(MIME_SVC_NtShutdownWorkerFactory, (void *)NtShutdownWorkerFactory, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtReleaseWorkerFactoryWorker
    KiRegisterService(MIME_SVC_NtReleaseWorkerFactoryWorker, (void *)NtReleaseWorkerFactoryWorker, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtWorkerFactoryWorkerReady
    KiRegisterService(MIME_SVC_NtWorkerFactoryWorkerReady, (void *)NtWorkerFactoryWorkerReady, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtWaitForWorkViaWorkerFactory
    KiRegisterService(MIME_SVC_NtWaitForWorkViaWorkerFactory, (void *)NtWaitForWorkViaWorkerFactory, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateTimer2
    KiRegisterService(MIME_SVC_NtCreateTimer2, (void *)NtCreateTimer2, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetTimer2
    KiRegisterService(MIME_SVC_NtSetTimer2, (void *)NtSetTimer2, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCancelTimer2
    KiRegisterService(MIME_SVC_NtCancelTimer2, (void *)NtCancelTimer2, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQuerySecurityPolicy
    KiRegisterService(MIME_SVC_NtQuerySecurityPolicy, (void *)NtQuerySecurityPolicy, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtSetCachedSigningLevel
    KiRegisterService(MIME_SVC_NtSetCachedSigningLevel, (void *)NtSetCachedSigningLevel, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtGetCachedSigningLevel
    KiRegisterService(MIME_SVC_NtGetCachedSigningLevel, (void *)NtGetCachedSigningLevel, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCreatePrivateNamespace
    KiRegisterService(MIME_SVC_NtCreatePrivateNamespace, (void *)NtCreatePrivateNamespace, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenPrivateNamespace
    KiRegisterService(MIME_SVC_NtOpenPrivateNamespace, (void *)NtOpenPrivateNamespace, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtDeletePrivateNamespace
    KiRegisterService(MIME_SVC_NtDeletePrivateNamespace, (void *)NtDeletePrivateNamespace, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtQueryLicenseValue
    KiRegisterService(MIME_SVC_NtQueryLicenseValue, (void *)NtQueryLicenseValue, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryObject
    KiRegisterService(MIME_SVC_NtQueryObject, (void *)NtQueryObject, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryPerformanceCounter
    KiRegisterService(MIME_SVC_NtQueryPerformanceCounter, (void *)NtQueryPerformanceCounter, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryAuxiliaryCounterFrequency
    KiRegisterService(MIME_SVC_NtQueryAuxiliaryCounterFrequency, (void *)NtQueryAuxiliaryCounterFrequency, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtConvertBetweenAuxiliaryCounterAndPerformanceCounter
    KiRegisterService(MIME_SVC_NtConvertBetweenAuxiliaryCounterAndPerformanceCounter,
                      (void *)NtConvertBetweenAuxiliaryCounterAndPerformanceCounter, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtQuerySection
    KiRegisterService(MIME_SVC_NtQuerySection, (void *)NtQuerySection, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQuerySecurityObject
    KiRegisterService(MIME_SVC_NtQuerySecurityObject, (void *)NtQuerySecurityObject, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQuerySecurityAttributesToken
    KiRegisterService(MIME_SVC_NtQuerySecurityAttributesToken, (void *)NtQuerySecurityAttributesToken, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQuerySymbolicLinkObject
    KiRegisterService(MIME_SVC_NtQuerySymbolicLinkObject, (void *)NtQuerySymbolicLinkObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtQuerySystemInformation
    KiRegisterService(MIME_SVC_NtQuerySystemInformation, (void *)NtQuerySystemInformation, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtQuerySystemEnvironmentValue
    KiRegisterService(MIME_SVC_NtQuerySystemEnvironmentValue, (void *)NtQuerySystemEnvironmentValue, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtQuerySystemEnvironmentValueEx
    KiRegisterService(MIME_SVC_NtQuerySystemEnvironmentValueEx, (void *)NtQuerySystemEnvironmentValueEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetSystemEnvironmentValue
    KiRegisterService(MIME_SVC_NtSetSystemEnvironmentValue, (void *)NtSetSystemEnvironmentValue, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetSystemEnvironmentValueEx
    KiRegisterService(MIME_SVC_NtSetSystemEnvironmentValueEx, (void *)NtSetSystemEnvironmentValueEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQuerySystemTime
    KiRegisterService(MIME_SVC_NtQuerySystemTime, (void *)NtQuerySystemTime, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtQueryTimerResolution
    KiRegisterService(MIME_SVC_NtQueryTimerResolution, (void *)NtQueryTimerResolution, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtQueryValueKey
    KiRegisterService(MIME_SVC_NtQueryValueKey, (void *)NtQueryValueKey, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueryVirtualMemory
    KiRegisterService(MIME_SVC_NtQueryVirtualMemory, (void *)NtQueryVirtualMemory, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueryVolumeInformationFile
    KiRegisterService(MIME_SVC_NtQueryVolumeInformationFile, (void *)NtQueryVolumeInformationFile, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetVolumeInformationFile
    KiRegisterService(MIME_SVC_NtSetVolumeInformationFile, (void *)NtSetVolumeInformationFile, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryWnfStateData
    KiRegisterService(MIME_SVC_NtQueryWnfStateData, (void *)NtQueryWnfStateData, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueryWnfStateNameInformation
    KiRegisterService(MIME_SVC_NtQueryWnfStateNameInformation, (void *)NtQueryWnfStateNameInformation, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueueApcThread
    KiRegisterService(MIME_SVC_NtQueueApcThread, (void *)NtQueueApcThread, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueueApcThreadEx
    KiRegisterService(MIME_SVC_NtQueueApcThreadEx, (void *)NtQueueApcThreadEx, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueueApcThreadEx2
    KiRegisterService(MIME_SVC_NtQueueApcThreadEx2, (void *)NtQueueApcThreadEx2, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtRaiseException
    KiRegisterService(MIME_SVC_NtRaiseException, (void *)NtRaiseException, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtLockFile
    KiRegisterService(MIME_SVC_NtLockFile, (void *)NtLockFile, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtUnlockFile
    KiRegisterService(MIME_SVC_NtUnlockFile, (void *)NtUnlockFile, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtReadFile
    KiRegisterService(MIME_SVC_NtReadFile, (void *)NtReadFile, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtReadFileScatter
    KiRegisterService(MIME_SVC_NtReadFileScatter, (void *)NtReadFileScatter, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtWriteFileGather
    KiRegisterService(MIME_SVC_NtWriteFileGather, (void *)NtWriteFileGather, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtReadVirtualMemory
    KiRegisterService(MIME_SVC_NtReadVirtualMemory, (void *)NtReadVirtualMemory, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtReleaseMutant
    KiRegisterService(MIME_SVC_NtReleaseMutant, (void *)NtReleaseMutant, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtReleaseSemaphore
    KiRegisterService(MIME_SVC_NtReleaseSemaphore, (void *)NtReleaseSemaphore, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtRemoveIoCompletion
    KiRegisterService(MIME_SVC_NtRemoveIoCompletion, (void *)NtRemoveIoCompletion, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtRemoveIoCompletionEx
    KiRegisterService(MIME_SVC_NtRemoveIoCompletionEx, (void *)NtRemoveIoCompletionEx, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtResetEvent
    KiRegisterService(MIME_SVC_NtResetEvent, (void *)NtResetEvent, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtResetWriteWatch
    KiRegisterService(MIME_SVC_NtResetWriteWatch, (void *)NtResetWriteWatch, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtResumeProcess
    KiRegisterService(MIME_SVC_NtResumeProcess, (void *)NtResumeProcess, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtResumeThread
    KiRegisterService(MIME_SVC_NtResumeThread, (void *)NtResumeThread, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetContextThread
    KiRegisterService(MIME_SVC_NtSetContextThread, (void *)NtSetContextThread, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetEvent
    KiRegisterService(MIME_SVC_NtSetEvent, (void *)NtSetEvent, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetInformationFile
    KiRegisterService(MIME_SVC_NtSetInformationFile, (void *)NtSetInformationFile, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationJobObject
    KiRegisterService(MIME_SVC_NtSetInformationJobObject, (void *)NtSetInformationJobObject, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetInformationObject
    KiRegisterService(MIME_SVC_NtSetInformationObject, (void *)NtSetInformationObject, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetInformationProcess
    KiRegisterService(MIME_SVC_NtSetInformationProcess, (void *)NtSetInformationProcess, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetInformationThread
    KiRegisterService(MIME_SVC_NtSetInformationThread, (void *)NtSetInformationThread, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetInformationToken
    KiRegisterService(MIME_SVC_NtSetInformationToken, (void *)NtSetInformationToken, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetInformationVirtualMemory
    KiRegisterService(MIME_SVC_NtSetInformationVirtualMemory, (void *)NtSetInformationVirtualMemory, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtSetIoCompletion
    KiRegisterService(MIME_SVC_NtSetIoCompletion, (void *)NtSetIoCompletion, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetIoCompletionEx
    KiRegisterService(MIME_SVC_NtSetIoCompletionEx, (void *)NtSetIoCompletionEx, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAllocateReserveObject
    KiRegisterService(MIME_SVC_NtAllocateReserveObject, (void *)NtAllocateReserveObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetSecurityObject
    KiRegisterService(MIME_SVC_NtSetSecurityObject, (void *)NtSetSecurityObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetSystemInformation
    KiRegisterService(MIME_SVC_NtSetSystemInformation, (void *)NtSetSystemInformation, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetTimerEx
    KiRegisterService(MIME_SVC_NtSetTimerEx, (void *)NtSetTimerEx, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetTimer
    KiRegisterService(MIME_SVC_NtSetTimer, (void *)NtSetTimer, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtSetTimerResolution
    KiRegisterService(MIME_SVC_NtSetTimerResolution, (void *)NtSetTimerResolution, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetValueKey
    KiRegisterService(MIME_SVC_NtSetValueKey, (void *)NtSetValueKey, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtSetWnfProcessNotificationEvent
    KiRegisterService(MIME_SVC_NtSetWnfProcessNotificationEvent, (void *)NtSetWnfProcessNotificationEvent, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtShutdownSystem
    KiRegisterService(MIME_SVC_NtShutdownSystem, (void *)NtShutdownSystem, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSignalAndWaitForSingleObject
    KiRegisterService(MIME_SVC_NtSignalAndWaitForSingleObject, (void *)NtSignalAndWaitForSingleObject, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSubscribeWnfStateChange
    KiRegisterService(MIME_SVC_NtSubscribeWnfStateChange, (void *)NtSubscribeWnfStateChange, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSuspendProcess
    KiRegisterService(MIME_SVC_NtSuspendProcess, (void *)NtSuspendProcess, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSuspendThread
    KiRegisterService(MIME_SVC_NtSuspendThread, (void *)NtSuspendThread, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtTerminateJobObject
    KiRegisterService(MIME_SVC_NtTerminateJobObject, (void *)NtTerminateJobObject, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtTerminateProcess
    KiRegisterService(MIME_SVC_NtTerminateProcess, (void *)NtTerminateProcess, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtTerminateThread
    KiRegisterService(MIME_SVC_NtTerminateThread, (void *)NtTerminateThread, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtTestAlert
    KiRegisterService(MIME_SVC_NtTestAlert, (void *)NtTestAlert, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtTraceControl
    KiRegisterService(MIME_SVC_NtTraceControl, (void *)NtTraceControl, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtTraceEvent
    KiRegisterService(MIME_SVC_NtTraceEvent, (void *)NtTraceEvent, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtUnloadKey
    KiRegisterService(MIME_SVC_NtUnloadKey, (void *)NtUnloadKey, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtUnloadKey2
    KiRegisterService(MIME_SVC_NtUnloadKey2, (void *)NtUnloadKey2, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtUnloadKeyEx
    KiRegisterService(MIME_SVC_NtUnloadKeyEx, (void *)NtUnloadKeyEx, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAreMappedFilesTheSame
    KiRegisterService(MIME_SVC_NtAreMappedFilesTheSame, (void *)NtAreMappedFilesTheSame, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtUnmapViewOfSection
    KiRegisterService(MIME_SVC_NtUnmapViewOfSection, (void *)NtUnmapViewOfSection, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtUnmapViewOfSectionEx
    KiRegisterService(MIME_SVC_NtUnmapViewOfSectionEx, (void *)NtUnmapViewOfSectionEx, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtUnsubscribeWnfStateChange
    KiRegisterService(MIME_SVC_NtUnsubscribeWnfStateChange, (void *)NtUnsubscribeWnfStateChange, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtUpdateWnfStateData
    KiRegisterService(MIME_SVC_NtUpdateWnfStateData, (void *)NtUpdateWnfStateData, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtWaitForAlertByThreadId
    KiRegisterService(MIME_SVC_NtWaitForAlertByThreadId, (void *)NtWaitForAlertByThreadId, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtWaitForMultipleObjects
    KiRegisterService(MIME_SVC_NtWaitForMultipleObjects, (void *)NtWaitForMultipleObjects, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtWaitForMultipleObjects32
    KiRegisterService(MIME_SVC_NtWaitForMultipleObjects32, (void *)NtWaitForMultipleObjects32, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtWaitForSingleObject
    KiRegisterService(MIME_SVC_NtWaitForSingleObject, (void *)NtWaitForSingleObject, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtWriteFile
    KiRegisterService(MIME_SVC_NtWriteFile, (void *)NtWriteFile, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtWriteVirtualMemory
    KiRegisterService(MIME_SVC_NtWriteVirtualMemory, (void *)NtWriteVirtualMemory, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtYieldExecution
    KiRegisterService(MIME_SVC_NtYieldExecution, (void *)NtYieldExecution, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtCompareObjects
    KiRegisterService(MIME_SVC_NtCompareObjects, (void *)NtCompareObjects, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtGetNextProcess
    KiRegisterService(MIME_SVC_NtGetNextProcess, (void *)NtGetNextProcess, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtGetNextThread
    KiRegisterService(MIME_SVC_NtGetNextThread, (void *)NtGetNextThread, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtQueryMutant
    KiRegisterService(MIME_SVC_NtQueryMutant, (void *)NtQueryMutant, STACK_ARGS(5));
#endif
    /*
     * the services of transactions live in tm.sys: the kernel has a jump through its import table for each, see
     * gen/x64/ntoskrnl_idata.S, which answers STATUS_NOT_IMPLEMENTED while that image is not loaded.
     */
#ifdef MIME_KERNEL_LAYOUT
#ifdef MIME_SVC_NtCreateTransactionManager
    KiRegisterService(MIME_SVC_NtCreateTransactionManager, (void *)NtCreateTransactionManager, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtOpenTransactionManager
    KiRegisterService(MIME_SVC_NtOpenTransactionManager, (void *)NtOpenTransactionManager, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtRenameTransactionManager
    KiRegisterService(MIME_SVC_NtRenameTransactionManager, (void *)NtRenameTransactionManager, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRollforwardTransactionManager
    KiRegisterService(MIME_SVC_NtRollforwardTransactionManager, (void *)NtRollforwardTransactionManager, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRecoverTransactionManager
    KiRegisterService(MIME_SVC_NtRecoverTransactionManager, (void *)NtRecoverTransactionManager, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtQueryInformationTransactionManager
    KiRegisterService(MIME_SVC_NtQueryInformationTransactionManager, (void *)NtQueryInformationTransactionManager, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationTransactionManager
    KiRegisterService(MIME_SVC_NtSetInformationTransactionManager, (void *)NtSetInformationTransactionManager, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtEnumerateTransactionObject
    KiRegisterService(MIME_SVC_NtEnumerateTransactionObject, (void *)NtEnumerateTransactionObject, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateTransaction
    KiRegisterService(MIME_SVC_NtCreateTransaction, (void *)NtCreateTransaction, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtOpenTransaction
    KiRegisterService(MIME_SVC_NtOpenTransaction, (void *)NtOpenTransaction, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationTransaction
    KiRegisterService(MIME_SVC_NtQueryInformationTransaction, (void *)NtQueryInformationTransaction, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationTransaction
    KiRegisterService(MIME_SVC_NtSetInformationTransaction, (void *)NtSetInformationTransaction, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCommitTransaction
    KiRegisterService(MIME_SVC_NtCommitTransaction, (void *)NtCommitTransaction, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRollbackTransaction
    KiRegisterService(MIME_SVC_NtRollbackTransaction, (void *)NtRollbackTransaction, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateEnlistment
    KiRegisterService(MIME_SVC_NtCreateEnlistment, (void *)NtCreateEnlistment, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtOpenEnlistment
    KiRegisterService(MIME_SVC_NtOpenEnlistment, (void *)NtOpenEnlistment, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryInformationEnlistment
    KiRegisterService(MIME_SVC_NtQueryInformationEnlistment, (void *)NtQueryInformationEnlistment, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationEnlistment
    KiRegisterService(MIME_SVC_NtSetInformationEnlistment, (void *)NtSetInformationEnlistment, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtRecoverEnlistment
    KiRegisterService(MIME_SVC_NtRecoverEnlistment, (void *)NtRecoverEnlistment, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtPrePrepareEnlistment
    KiRegisterService(MIME_SVC_NtPrePrepareEnlistment, (void *)NtPrePrepareEnlistment, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtPrepareEnlistment
    KiRegisterService(MIME_SVC_NtPrepareEnlistment, (void *)NtPrepareEnlistment, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCommitEnlistment
    KiRegisterService(MIME_SVC_NtCommitEnlistment, (void *)NtCommitEnlistment, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRollbackEnlistment
    KiRegisterService(MIME_SVC_NtRollbackEnlistment, (void *)NtRollbackEnlistment, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtPrePrepareComplete
    KiRegisterService(MIME_SVC_NtPrePrepareComplete, (void *)NtPrePrepareComplete, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtPrepareComplete
    KiRegisterService(MIME_SVC_NtPrepareComplete, (void *)NtPrepareComplete, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCommitComplete
    KiRegisterService(MIME_SVC_NtCommitComplete, (void *)NtCommitComplete, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtReadOnlyEnlistment
    KiRegisterService(MIME_SVC_NtReadOnlyEnlistment, (void *)NtReadOnlyEnlistment, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRollbackComplete
    KiRegisterService(MIME_SVC_NtRollbackComplete, (void *)NtRollbackComplete, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSinglePhaseReject
    KiRegisterService(MIME_SVC_NtSinglePhaseReject, (void *)NtSinglePhaseReject, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDeleteFile
    KiRegisterService(MIME_SVC_NtDeleteFile, (void *)NtDeleteFile, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSetEaFile
    KiRegisterService(MIME_SVC_NtSetEaFile, (void *)NtSetEaFile, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtQueryQuotaInformationFile
    KiRegisterService(MIME_SVC_NtQueryQuotaInformationFile, (void *)NtQueryQuotaInformationFile, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtSetQuotaInformationFile
    KiRegisterService(MIME_SVC_NtSetQuotaInformationFile, (void *)NtSetQuotaInformationFile, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenPartition
    KiRegisterService(MIME_SVC_NtOpenPartition, (void *)NtOpenPartition, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCreatePartition
    KiRegisterService(MIME_SVC_NtCreatePartition, (void *)NtCreatePartition, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryEaFile
    KiRegisterService(MIME_SVC_NtQueryEaFile, (void *)NtQueryEaFile, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtQueryInformationByName
    KiRegisterService(MIME_SVC_NtQueryInformationByName, (void *)NtQueryInformationByName, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtManagePartition
    KiRegisterService(MIME_SVC_NtManagePartition, (void *)NtManagePartition, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateResourceManager
    KiRegisterService(MIME_SVC_NtCreateResourceManager, (void *)NtCreateResourceManager, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtOpenResourceManager
    KiRegisterService(MIME_SVC_NtOpenResourceManager, (void *)NtOpenResourceManager, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtRecoverResourceManager
    KiRegisterService(MIME_SVC_NtRecoverResourceManager, (void *)NtRecoverResourceManager, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtGetNotificationResourceManager
    KiRegisterService(MIME_SVC_NtGetNotificationResourceManager, (void *)NtGetNotificationResourceManager, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtQueryInformationResourceManager
    KiRegisterService(MIME_SVC_NtQueryInformationResourceManager, (void *)NtQueryInformationResourceManager, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationResourceManager
    KiRegisterService(MIME_SVC_NtSetInformationResourceManager, (void *)NtSetInformationResourceManager, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtRegisterProtocolAddressInformation
    KiRegisterService(MIME_SVC_NtRegisterProtocolAddressInformation, (void *)NtRegisterProtocolAddressInformation, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtPropagationComplete
    KiRegisterService(MIME_SVC_NtPropagationComplete, (void *)NtPropagationComplete, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtPropagationFailed
    KiRegisterService(MIME_SVC_NtPropagationFailed, (void *)NtPropagationFailed, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtFreezeTransactions
    KiRegisterService(MIME_SVC_NtFreezeTransactions, (void *)NtFreezeTransactions, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtThawTransactions
    KiRegisterService(MIME_SVC_NtThawTransactions, (void *)NtThawTransactions, STACK_ARGS(0));
#endif
#endif
#ifdef MIME_SVC_NtQueryTimer
    KiRegisterService(MIME_SVC_NtQueryTimer, (void *)NtQueryTimer, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetSystemTime
    KiRegisterService(MIME_SVC_NtSetSystemTime, (void *)NtSetSystemTime, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetThreadExecutionState
    KiRegisterService(MIME_SVC_NtSetThreadExecutionState, (void *)NtSetThreadExecutionState, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateSectionEx
    KiRegisterService(MIME_SVC_NtCreateSectionEx, (void *)NtCreateSectionEx, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtExtendSection
    KiRegisterService(MIME_SVC_NtExtendSection, (void *)NtExtendSection, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtImpersonateThread
    KiRegisterService(MIME_SVC_NtImpersonateThread, (void *)NtImpersonateThread, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAllocateUuids
    KiRegisterService(MIME_SVC_NtAllocateUuids, (void *)NtAllocateUuids, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetUuidSeed
    KiRegisterService(MIME_SVC_NtSetUuidSeed, (void *)NtSetUuidSeed, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtCreateProcess
    KiRegisterService(MIME_SVC_NtCreateProcess, (void *)NtCreateProcess, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtCreateProcessEx
    KiRegisterService(MIME_SVC_NtCreateProcessEx, (void *)NtCreateProcessEx, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtCreateThread
    KiRegisterService(MIME_SVC_NtCreateThread, (void *)NtCreateThread, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtSetEventEx
    KiRegisterService(MIME_SVC_NtSetEventEx, (void *)NtSetEventEx, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetEventBoostPriority
    KiRegisterService(MIME_SVC_NtSetEventBoostPriority, (void *)NtSetEventBoostPriority, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtGetCurrentProcessorNumberEx
    KiRegisterService(MIME_SVC_NtGetCurrentProcessorNumberEx, (void *)NtGetCurrentProcessorNumberEx, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtReadVirtualMemoryEx
    KiRegisterService(MIME_SVC_NtReadVirtualMemoryEx, (void *)NtReadVirtualMemoryEx, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCreateIRTimer
    KiRegisterService(MIME_SVC_NtCreateIRTimer, (void *)NtCreateIRTimer, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetIRTimer
    KiRegisterService(MIME_SVC_NtSetIRTimer, (void *)NtSetIRTimer, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtFlushWriteBuffer
    KiRegisterService(MIME_SVC_NtFlushWriteBuffer, (void *)NtFlushWriteBuffer, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtCreatePort
    KiRegisterService(MIME_SVC_NtCreatePort, (void *)NtCreatePort, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateWaitablePort
    KiRegisterService(MIME_SVC_NtCreateWaitablePort, (void *)NtCreateWaitablePort, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSecureConnectPort
    KiRegisterService(MIME_SVC_NtSecureConnectPort, (void *)NtSecureConnectPort, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtListenPort
    KiRegisterService(MIME_SVC_NtListenPort, (void *)NtListenPort, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAcceptConnectPort
    KiRegisterService(MIME_SVC_NtAcceptConnectPort, (void *)NtAcceptConnectPort, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCompleteConnectPort
    KiRegisterService(MIME_SVC_NtCompleteConnectPort, (void *)NtCompleteConnectPort, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtRequestPort
    KiRegisterService(MIME_SVC_NtRequestPort, (void *)NtRequestPort, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRequestWaitReplyPort
    KiRegisterService(MIME_SVC_NtRequestWaitReplyPort, (void *)NtRequestWaitReplyPort, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtReplyPort
    KiRegisterService(MIME_SVC_NtReplyPort, (void *)NtReplyPort, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtReplyWaitReplyPort
    KiRegisterService(MIME_SVC_NtReplyWaitReplyPort, (void *)NtReplyWaitReplyPort, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtReplyWaitReceivePort
    KiRegisterService(MIME_SVC_NtReplyWaitReceivePort, (void *)NtReplyWaitReceivePort, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtReplyWaitReceivePortEx
    KiRegisterService(MIME_SVC_NtReplyWaitReceivePortEx, (void *)NtReplyWaitReceivePortEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtReadRequestData
    KiRegisterService(MIME_SVC_NtReadRequestData, (void *)NtReadRequestData, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtWriteRequestData
    KiRegisterService(MIME_SVC_NtWriteRequestData, (void *)NtWriteRequestData, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtImpersonateClientOfPort
    KiRegisterService(MIME_SVC_NtImpersonateClientOfPort, (void *)NtImpersonateClientOfPort, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryInformationPort
    KiRegisterService(MIME_SVC_NtQueryInformationPort, (void *)NtQueryInformationPort, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtQueryPortInformationProcess
    KiRegisterService(MIME_SVC_NtQueryPortInformationProcess, (void *)NtQueryPortInformationProcess, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtRegisterThreadTerminatePort
    KiRegisterService(MIME_SVC_NtRegisterThreadTerminatePort, (void *)NtRegisterThreadTerminatePort, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSetDefaultHardErrorPort
    KiRegisterService(MIME_SVC_NtSetDefaultHardErrorPort, (void *)NtSetDefaultHardErrorPort, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtCreateIoRing
    KiRegisterService(MIME_SVC_NtCreateIoRing, (void *)NtCreateIoRing, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSubmitIoRing
    KiRegisterService(MIME_SVC_NtSubmitIoRing, (void *)NtSubmitIoRing, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtQueryIoRingCapabilities
    KiRegisterService(MIME_SVC_NtQueryIoRingCapabilities, (void *)NtQueryIoRingCapabilities, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetInformationIoRing
    KiRegisterService(MIME_SVC_NtSetInformationIoRing, (void *)NtSetInformationIoRing, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateDirectoryObjectEx
    KiRegisterService(MIME_SVC_NtCreateDirectoryObjectEx, (void *)NtCreateDirectoryObjectEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtMakePermanentObject
    KiRegisterService(MIME_SVC_NtMakePermanentObject, (void *)NtMakePermanentObject, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSetInformationSymbolicLink
    KiRegisterService(MIME_SVC_NtSetInformationSymbolicLink, (void *)NtSetInformationSymbolicLink, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtSetDefaultLocale
    KiRegisterService(MIME_SVC_NtSetDefaultLocale, (void *)NtSetDefaultLocale, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetDefaultUILanguage
    KiRegisterService(MIME_SVC_NtSetDefaultUILanguage, (void *)NtSetDefaultUILanguage, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtFlushInstallUILanguage
    KiRegisterService(MIME_SVC_NtFlushInstallUILanguage, (void *)NtFlushInstallUILanguage, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetCachedSigningLevel2
    KiRegisterService(MIME_SVC_NtSetCachedSigningLevel2, (void *)NtSetCachedSigningLevel2, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCompareSigningLevels
    KiRegisterService(MIME_SVC_NtCompareSigningLevels, (void *)NtCompareSigningLevels, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateEventPair
    KiRegisterService(MIME_SVC_NtCreateEventPair, (void *)NtCreateEventPair, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenEventPair
    KiRegisterService(MIME_SVC_NtOpenEventPair, (void *)NtOpenEventPair, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetHighEventPair
    KiRegisterService(MIME_SVC_NtSetHighEventPair, (void *)NtSetHighEventPair, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSetLowEventPair
    KiRegisterService(MIME_SVC_NtSetLowEventPair, (void *)NtSetLowEventPair, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtWaitHighEventPair
    KiRegisterService(MIME_SVC_NtWaitHighEventPair, (void *)NtWaitHighEventPair, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtWaitLowEventPair
    KiRegisterService(MIME_SVC_NtWaitLowEventPair, (void *)NtWaitLowEventPair, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSetHighWaitLowEventPair
    KiRegisterService(MIME_SVC_NtSetHighWaitLowEventPair, (void *)NtSetHighWaitLowEventPair, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtSetLowWaitHighEventPair
    KiRegisterService(MIME_SVC_NtSetLowWaitHighEventPair, (void *)NtSetLowWaitHighEventPair, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtGetDevicePowerState
    KiRegisterService(MIME_SVC_NtGetDevicePowerState, (void *)NtGetDevicePowerState, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtIsSystemResumeAutomatic
    KiRegisterService(MIME_SVC_NtIsSystemResumeAutomatic, (void *)NtIsSystemResumeAutomatic, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtSetSystemPowerState
    KiRegisterService(MIME_SVC_NtSetSystemPowerState, (void *)NtSetSystemPowerState, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSaveKey
    KiRegisterService(MIME_SVC_NtSaveKey, (void *)NtSaveKey, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSaveKeyEx
    KiRegisterService(MIME_SVC_NtSaveKeyEx, (void *)NtSaveKeyEx, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSaveMergedKeys
    KiRegisterService(MIME_SVC_NtSaveMergedKeys, (void *)NtSaveMergedKeys, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtRestoreKey
    KiRegisterService(MIME_SVC_NtRestoreKey, (void *)NtRestoreKey, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtReplaceKey
    KiRegisterService(MIME_SVC_NtReplaceKey, (void *)NtReplaceKey, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtRenameKey
    KiRegisterService(MIME_SVC_NtRenameKey, (void *)NtRenameKey, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtLoadKey3
    KiRegisterService(MIME_SVC_NtLoadKey3, (void *)NtLoadKey3, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtCompactKeys
    KiRegisterService(MIME_SVC_NtCompactKeys, (void *)NtCompactKeys, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCompressKey
    KiRegisterService(MIME_SVC_NtCompressKey, (void *)NtCompressKey, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtLockRegistryKey
    KiRegisterService(MIME_SVC_NtLockRegistryKey, (void *)NtLockRegistryKey, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtFreezeRegistry
    KiRegisterService(MIME_SVC_NtFreezeRegistry, (void *)NtFreezeRegistry, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtThawRegistry
    KiRegisterService(MIME_SVC_NtThawRegistry, (void *)NtThawRegistry, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtQueryOpenSubKeys
    KiRegisterService(MIME_SVC_NtQueryOpenSubKeys, (void *)NtQueryOpenSubKeys, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryOpenSubKeysEx
    KiRegisterService(MIME_SVC_NtQueryOpenSubKeysEx, (void *)NtQueryOpenSubKeysEx, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateRegistryTransaction
    KiRegisterService(MIME_SVC_NtCreateRegistryTransaction, (void *)NtCreateRegistryTransaction, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenRegistryTransaction
    KiRegisterService(MIME_SVC_NtOpenRegistryTransaction, (void *)NtOpenRegistryTransaction, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCommitRegistryTransaction
    KiRegisterService(MIME_SVC_NtCommitRegistryTransaction, (void *)NtCommitRegistryTransaction, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtRollbackRegistryTransaction
    KiRegisterService(MIME_SVC_NtRollbackRegistryTransaction, (void *)NtRollbackRegistryTransaction, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateKeyTransacted
    KiRegisterService(MIME_SVC_NtCreateKeyTransacted, (void *)NtCreateKeyTransacted, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtOpenKeyTransacted
    KiRegisterService(MIME_SVC_NtOpenKeyTransacted, (void *)NtOpenKeyTransacted, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtOpenKeyTransactedEx
    KiRegisterService(MIME_SVC_NtOpenKeyTransactedEx, (void *)NtOpenKeyTransactedEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateJobSet
    KiRegisterService(MIME_SVC_NtCreateJobSet, (void *)NtCreateJobSet, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAlertResumeThread
    KiRegisterService(MIME_SVC_NtAlertResumeThread, (void *)NtAlertResumeThread, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAlertMultipleThreadByThreadId
    KiRegisterService(MIME_SVC_NtAlertMultipleThreadByThreadId, (void *)NtAlertMultipleThreadByThreadId, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtCreateThreadStateChange
    KiRegisterService(MIME_SVC_NtCreateThreadStateChange, (void *)NtCreateThreadStateChange, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtChangeThreadState
    KiRegisterService(MIME_SVC_NtChangeThreadState, (void *)NtChangeThreadState, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCreateProcessStateChange
    KiRegisterService(MIME_SVC_NtCreateProcessStateChange, (void *)NtCreateProcessStateChange, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtChangeProcessState
    KiRegisterService(MIME_SVC_NtChangeProcessState, (void *)NtChangeProcessState, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAcquireProcessActivityReference
    KiRegisterService(MIME_SVC_NtAcquireProcessActivityReference, (void *)NtAcquireProcessActivityReference, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCreateCrossVmEvent
    KiRegisterService(MIME_SVC_NtCreateCrossVmEvent, (void *)NtCreateCrossVmEvent, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCreateCrossVmMutant
    KiRegisterService(MIME_SVC_NtCreateCrossVmMutant, (void *)NtCreateCrossVmMutant, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtAcquireCrossVmMutant
    KiRegisterService(MIME_SVC_NtAcquireCrossVmMutant, (void *)NtAcquireCrossVmMutant, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtOpenSession
    KiRegisterService(MIME_SVC_NtOpenSession, (void *)NtOpenSession, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtNotifyChangeSession
    KiRegisterService(MIME_SVC_NtNotifyChangeSession, (void *)NtNotifyChangeSession, STACK_ARGS(8));
#endif
#ifdef MIME_SVC_NtDisableLastKnownGood
    KiRegisterService(MIME_SVC_NtDisableLastKnownGood, (void *)NtDisableLastKnownGood, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtEnableLastKnownGood
    KiRegisterService(MIME_SVC_NtEnableLastKnownGood, (void *)NtEnableLastKnownGood, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtSerializeBoot
    KiRegisterService(MIME_SVC_NtSerializeBoot, (void *)NtSerializeBoot, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtLockProductActivationKeys
    KiRegisterService(MIME_SVC_NtLockProductActivationKeys, (void *)NtLockProductActivationKeys, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDrawText
    KiRegisterService(MIME_SVC_NtDrawText, (void *)NtDrawText, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtDirectGraphicsCall
    KiRegisterService(MIME_SVC_NtDirectGraphicsCall, (void *)NtDirectGraphicsCall, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtAccessCheckAndAuditAlarm
    KiRegisterService(MIME_SVC_NtAccessCheckAndAuditAlarm, (void *)NtAccessCheckAndAuditAlarm, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtAccessCheckByTypeAndAuditAlarm
    KiRegisterService(MIME_SVC_NtAccessCheckByTypeAndAuditAlarm, (void *)NtAccessCheckByTypeAndAuditAlarm, STACK_ARGS(16));
#endif
#ifdef MIME_SVC_NtAccessCheckByTypeResultList
    KiRegisterService(MIME_SVC_NtAccessCheckByTypeResultList, (void *)NtAccessCheckByTypeResultList, STACK_ARGS(11));
#endif
#ifdef MIME_SVC_NtAccessCheckByTypeResultListAndAuditAlarm
    KiRegisterService(MIME_SVC_NtAccessCheckByTypeResultListAndAuditAlarm, (void *)NtAccessCheckByTypeResultListAndAuditAlarm, STACK_ARGS(16));
#endif
#ifdef MIME_SVC_NtAccessCheckByTypeResultListAndAuditAlarmByHandle
    KiRegisterService(MIME_SVC_NtAccessCheckByTypeResultListAndAuditAlarmByHandle, (void *)NtAccessCheckByTypeResultListAndAuditAlarmByHandle, STACK_ARGS(17));
#endif
#ifdef MIME_SVC_NtCloseObjectAuditAlarm
    KiRegisterService(MIME_SVC_NtCloseObjectAuditAlarm, (void *)NtCloseObjectAuditAlarm, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtDeleteObjectAuditAlarm
    KiRegisterService(MIME_SVC_NtDeleteObjectAuditAlarm, (void *)NtDeleteObjectAuditAlarm, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtOpenObjectAuditAlarm
    KiRegisterService(MIME_SVC_NtOpenObjectAuditAlarm, (void *)NtOpenObjectAuditAlarm, STACK_ARGS(12));
#endif
#ifdef MIME_SVC_NtPrivilegeObjectAuditAlarm
    KiRegisterService(MIME_SVC_NtPrivilegeObjectAuditAlarm, (void *)NtPrivilegeObjectAuditAlarm, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtPrivilegedServiceAuditAlarm
    KiRegisterService(MIME_SVC_NtPrivilegedServiceAuditAlarm, (void *)NtPrivilegedServiceAuditAlarm, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCreateTokenEx
    KiRegisterService(MIME_SVC_NtCreateTokenEx, (void *)NtCreateTokenEx, STACK_ARGS(17));
#endif
#ifdef MIME_SVC_NtFilterTokenEx
    KiRegisterService(MIME_SVC_NtFilterTokenEx, (void *)NtFilterTokenEx, STACK_ARGS(14));
#endif
#ifdef MIME_SVC_NtAdjustTokenClaimsAndDeviceGroups
    KiRegisterService(MIME_SVC_NtAdjustTokenClaimsAndDeviceGroups, (void *)NtAdjustTokenClaimsAndDeviceGroups, STACK_ARGS(16));
#endif
#ifdef MIME_SVC_NtRevertContainerImpersonation
    KiRegisterService(MIME_SVC_NtRevertContainerImpersonation, (void *)NtRevertContainerImpersonation, STACK_ARGS(0));
#endif
#ifdef MIME_SVC_NtAddBootEntry
    KiRegisterService(MIME_SVC_NtAddBootEntry, (void *)NtAddBootEntry, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDeleteBootEntry
    KiRegisterService(MIME_SVC_NtDeleteBootEntry, (void *)NtDeleteBootEntry, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtModifyBootEntry
    KiRegisterService(MIME_SVC_NtModifyBootEntry, (void *)NtModifyBootEntry, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtEnumerateBootEntries
    KiRegisterService(MIME_SVC_NtEnumerateBootEntries, (void *)NtEnumerateBootEntries, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryBootEntryOrder
    KiRegisterService(MIME_SVC_NtQueryBootEntryOrder, (void *)NtQueryBootEntryOrder, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetBootEntryOrder
    KiRegisterService(MIME_SVC_NtSetBootEntryOrder, (void *)NtSetBootEntryOrder, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryBootOptions
    KiRegisterService(MIME_SVC_NtQueryBootOptions, (void *)NtQueryBootOptions, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetBootOptions
    KiRegisterService(MIME_SVC_NtSetBootOptions, (void *)NtSetBootOptions, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtAddDriverEntry
    KiRegisterService(MIME_SVC_NtAddDriverEntry, (void *)NtAddDriverEntry, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtDeleteDriverEntry
    KiRegisterService(MIME_SVC_NtDeleteDriverEntry, (void *)NtDeleteDriverEntry, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtModifyDriverEntry
    KiRegisterService(MIME_SVC_NtModifyDriverEntry, (void *)NtModifyDriverEntry, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtEnumerateDriverEntries
    KiRegisterService(MIME_SVC_NtEnumerateDriverEntries, (void *)NtEnumerateDriverEntries, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtQueryDriverEntryOrder
    KiRegisterService(MIME_SVC_NtQueryDriverEntryOrder, (void *)NtQueryDriverEntryOrder, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetDriverEntryOrder
    KiRegisterService(MIME_SVC_NtSetDriverEntryOrder, (void *)NtSetDriverEntryOrder, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtTranslateFilePath
    KiRegisterService(MIME_SVC_NtTranslateFilePath, (void *)NtTranslateFilePath, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtFilterBootOption
    KiRegisterService(MIME_SVC_NtFilterBootOption, (void *)NtFilterBootOption, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtAllocateUserPhysicalPages
    KiRegisterService(MIME_SVC_NtAllocateUserPhysicalPages, (void *)NtAllocateUserPhysicalPages, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtAllocateUserPhysicalPagesEx
    KiRegisterService(MIME_SVC_NtAllocateUserPhysicalPagesEx, (void *)NtAllocateUserPhysicalPagesEx, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtFreeUserPhysicalPages
    KiRegisterService(MIME_SVC_NtFreeUserPhysicalPages, (void *)NtFreeUserPhysicalPages, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtMapUserPhysicalPages
    KiRegisterService(MIME_SVC_NtMapUserPhysicalPages, (void *)NtMapUserPhysicalPages, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtMapUserPhysicalPagesScatter
    KiRegisterService(MIME_SVC_NtMapUserPhysicalPagesScatter, (void *)NtMapUserPhysicalPagesScatter, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtCreatePagingFile
    KiRegisterService(MIME_SVC_NtCreatePagingFile, (void *)NtCreatePagingFile, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtPssCaptureVaSpaceBulk
    KiRegisterService(MIME_SVC_NtPssCaptureVaSpaceBulk, (void *)NtPssCaptureVaSpaceBulk, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtMapCMFModule
    KiRegisterService(MIME_SVC_NtMapCMFModule, (void *)NtMapCMFModule, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtCreateEnclave
    KiRegisterService(MIME_SVC_NtCreateEnclave, (void *)NtCreateEnclave, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtLoadEnclaveData
    KiRegisterService(MIME_SVC_NtLoadEnclaveData, (void *)NtLoadEnclaveData, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtInitializeEnclave
    KiRegisterService(MIME_SVC_NtInitializeEnclave, (void *)NtInitializeEnclave, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtCallEnclave
    KiRegisterService(MIME_SVC_NtCallEnclave, (void *)NtCallEnclave, STACK_ARGS(4));
#endif
#ifdef MIME_SVC_NtTerminateEnclave
    KiRegisterService(MIME_SVC_NtTerminateEnclave, (void *)NtTerminateEnclave, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateProfile
    KiRegisterService(MIME_SVC_NtCreateProfile, (void *)NtCreateProfile, STACK_ARGS(9));
#endif
#ifdef MIME_SVC_NtCreateProfileEx
    KiRegisterService(MIME_SVC_NtCreateProfileEx, (void *)NtCreateProfileEx, STACK_ARGS(10));
#endif
#ifdef MIME_SVC_NtStartProfile
    KiRegisterService(MIME_SVC_NtStartProfile, (void *)NtStartProfile, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtStopProfile
    KiRegisterService(MIME_SVC_NtStopProfile, (void *)NtStopProfile, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtQueryIntervalProfile
    KiRegisterService(MIME_SVC_NtQueryIntervalProfile, (void *)NtQueryIntervalProfile, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtSetIntervalProfile
    KiRegisterService(MIME_SVC_NtSetIntervalProfile, (void *)NtSetIntervalProfile, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtCreateCpuPartition
    KiRegisterService(MIME_SVC_NtCreateCpuPartition, (void *)NtCreateCpuPartition, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtOpenCpuPartition
    KiRegisterService(MIME_SVC_NtOpenCpuPartition, (void *)NtOpenCpuPartition, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtQueryInformationCpuPartition
    KiRegisterService(MIME_SVC_NtQueryInformationCpuPartition, (void *)NtQueryInformationCpuPartition, STACK_ARGS(5));
#endif
#ifdef MIME_SVC_NtSetInformationCpuPartition
    KiRegisterService(MIME_SVC_NtSetInformationCpuPartition, (void *)NtSetInformationCpuPartition, STACK_ARGS(7));
#endif
#ifdef MIME_SVC_NtReplacePartitionUnit
    KiRegisterService(MIME_SVC_NtReplacePartitionUnit, (void *)NtReplacePartitionUnit, STACK_ARGS(3));
#endif
#ifdef MIME_SVC_NtSetLdtEntries
    KiRegisterService(MIME_SVC_NtSetLdtEntries, (void *)NtSetLdtEntries, STACK_ARGS(6));
#endif
#ifdef MIME_SVC_NtVdmControl
    KiRegisterService(MIME_SVC_NtVdmControl, (void *)NtVdmControl, STACK_ARGS(2));
#endif
#ifdef MIME_SVC_NtUmsThreadYield
    KiRegisterService(MIME_SVC_NtUmsThreadYield, (void *)NtUmsThreadYield, STACK_ARGS(1));
#endif
#ifdef MIME_SVC_NtCreateMailslotFile
    KiRegisterService(MIME_SVC_NtCreateMailslotFile, (void *)NtCreateMailslotFile, STACK_ARGS(8));
#endif
}
