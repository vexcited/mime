/* the transaction manager routines windows exports from its kernel, each a jump through its import of tm.sys. */
    .text
    .p2align 4, 0xCC
    .globl  TmCancelPropagationRequest
TmCancelPropagationRequest:
    jmpq    *__imp_TmCancelPropagationRequest(%rip)
    .p2align 4, 0xCC
    .globl  TmCommitComplete
TmCommitComplete:
    jmpq    *__imp_TmCommitComplete(%rip)
    .p2align 4, 0xCC
    .globl  TmCommitEnlistment
TmCommitEnlistment:
    jmpq    *__imp_TmCommitEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmCommitTransaction
TmCommitTransaction:
    jmpq    *__imp_TmCommitTransaction(%rip)
    .p2align 4, 0xCC
    .globl  TmCreateEnlistment
TmCreateEnlistment:
    jmpq    *__imp_TmCreateEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmCurrentTransaction
TmCurrentTransaction:
    jmpq    *__imp_TmCurrentTransaction(%rip)
    .p2align 4, 0xCC
    .globl  TmDereferenceEnlistmentKey
TmDereferenceEnlistmentKey:
    jmpq    *__imp_TmDereferenceEnlistmentKey(%rip)
    .p2align 4, 0xCC
    .globl  TmEnableCallbacks
TmEnableCallbacks:
    jmpq    *__imp_TmEnableCallbacks(%rip)
    .p2align 4, 0xCC
    .globl  TmEndPropagationRequest
TmEndPropagationRequest:
    jmpq    *__imp_TmEndPropagationRequest(%rip)
    .p2align 4, 0xCC
    .globl  TmFreezeTransactions
TmFreezeTransactions:
    jmpq    *__imp_TmFreezeTransactions(%rip)
    .p2align 4, 0xCC
    .globl  TmGetTransactionId
TmGetTransactionId:
    jmpq    *__imp_TmGetTransactionId(%rip)
    .p2align 4, 0xCC
    .globl  TmInitSystem
TmInitSystem:
    jmpq    *__imp_TmInitSystem(%rip)
    .p2align 4, 0xCC
    .globl  TmInitSystemPhase2
TmInitSystemPhase2:
    jmpq    *__imp_TmInitSystemPhase2(%rip)
    .p2align 4, 0xCC
    .globl  TmInitializeTransactionManager
TmInitializeTransactionManager:
    jmpq    *__imp_TmInitializeTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  TmIsKTMCommitCoordinator
TmIsKTMCommitCoordinator:
    jmpq    *__imp_TmIsKTMCommitCoordinator(%rip)
    .p2align 4, 0xCC
    .globl  TmIsTransactionActive
TmIsTransactionActive:
    jmpq    *__imp_TmIsTransactionActive(%rip)
    .p2align 4, 0xCC
    .globl  TmPrePrepareComplete
TmPrePrepareComplete:
    jmpq    *__imp_TmPrePrepareComplete(%rip)
    .p2align 4, 0xCC
    .globl  TmPrePrepareEnlistment
TmPrePrepareEnlistment:
    jmpq    *__imp_TmPrePrepareEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmPrepareComplete
TmPrepareComplete:
    jmpq    *__imp_TmPrepareComplete(%rip)
    .p2align 4, 0xCC
    .globl  TmPrepareEnlistment
TmPrepareEnlistment:
    jmpq    *__imp_TmPrepareEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmPropagationComplete
TmPropagationComplete:
    jmpq    *__imp_TmPropagationComplete(%rip)
    .p2align 4, 0xCC
    .globl  TmPropagationFailed
TmPropagationFailed:
    jmpq    *__imp_TmPropagationFailed(%rip)
    .p2align 4, 0xCC
    .globl  TmReadOnlyEnlistment
TmReadOnlyEnlistment:
    jmpq    *__imp_TmReadOnlyEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmRecoverEnlistment
TmRecoverEnlistment:
    jmpq    *__imp_TmRecoverEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmRecoverResourceManager
TmRecoverResourceManager:
    jmpq    *__imp_TmRecoverResourceManager(%rip)
    .p2align 4, 0xCC
    .globl  TmRecoverTransactionManager
TmRecoverTransactionManager:
    jmpq    *__imp_TmRecoverTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  TmReferenceEnlistmentKey
TmReferenceEnlistmentKey:
    jmpq    *__imp_TmReferenceEnlistmentKey(%rip)
    .p2align 4, 0xCC
    .globl  TmRenameTransactionManager
TmRenameTransactionManager:
    jmpq    *__imp_TmRenameTransactionManager(%rip)
    .p2align 4, 0xCC
    .globl  TmRequestOutcomeEnlistment
TmRequestOutcomeEnlistment:
    jmpq    *__imp_TmRequestOutcomeEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmRollbackComplete
TmRollbackComplete:
    jmpq    *__imp_TmRollbackComplete(%rip)
    .p2align 4, 0xCC
    .globl  TmRollbackEnlistment
TmRollbackEnlistment:
    jmpq    *__imp_TmRollbackEnlistment(%rip)
    .p2align 4, 0xCC
    .globl  TmRollbackTransaction
TmRollbackTransaction:
    jmpq    *__imp_TmRollbackTransaction(%rip)
    .p2align 4, 0xCC
    .globl  TmSetCurrentTransaction
TmSetCurrentTransaction:
    jmpq    *__imp_TmSetCurrentTransaction(%rip)
    .p2align 4, 0xCC
    .globl  TmShutdownSystem
TmShutdownSystem:
    jmpq    *__imp_TmShutdownSystem(%rip)
    .p2align 4, 0xCC
    .globl  TmSinglePhaseReject
TmSinglePhaseReject:
    jmpq    *__imp_TmSinglePhaseReject(%rip)
    .p2align 4, 0xCC
    .globl  TmThawTransactions
TmThawTransactions:
    jmpq    *__imp_TmThawTransactions(%rip)
