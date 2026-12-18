#include "../ntos.h"

#ifdef MIME_KERNEL_LAYOUT

/*
 * the calls the kernel of windows makes while it starts into the images it imports from, each through the import
 * table as there. the loader of windows binds the table before the kernel runs. here MiBindKernelImports does it in
 * phase 1, once files can be read, so the calls windows makes earlier are made then. an import of a contract whose
 * image is missing is a routine of the kernel that answers for it. an import of a named image that is missing is
 * still a name, and is not called.
 */
#define IMPORT(name) extern PVOID __imp_##name
IMPORT(SymCryptModuleInit);
IMPORT(KdInitialize);
IMPORT(VidInitialize);
IMPORT(ExpMicrocodeInitialization);
IMPORT(CmSetInitMachineConfig);
IMPORT(CmCompleteInitMachineConfig);
IMPORT(TmInitSystem);
IMPORT(TmInitSystemPhase2);
IMPORT(CiInitialize);
IMPORT(PshedInitialize);
IMPORT(WerLiveKernelInitSystem);
IMPORT(ClipSpInitialize);

static BOOLEAN bound(PVOID import)
{
    return (ULONG_PTR)import >= MIME_KVA_PHYSMAP;
}

/* the object types of transactions, which tm.sys makes and the kernel exports. */
KI_ALMOSTRO POBJECT_TYPE TmResourceManagerObjectType, TmEnlistmentObjectType, TmTransactionManagerObjectType,
    TmTransactionObjectType;

/* what the debugger transport is handed: the retries of a packet, no break seen, no device. */
static struct {
    ULONG Retries;
    BOOLEAN ControlCPending;
    PVOID Device;
} KdpContext = {20, FALSE, nullptr};

/*
 * the block code integrity fills with its checks, SeCiCallbacks of ntoskrnl: 0x110 bytes, its size first and a
 * version stamp last, as SepInitializeCodeIntegrity sets them. the kernel decides signing levels itself, in
 * se/siglevel.c, and calls none of the checks.
 */
static ULONG64 SeCiCallbacks[0x110 / sizeof(ULONG64)];
static PVOID SeCiPrivateApis[16];

/* the table client licensing takes, 51 entries: four the kernel fills, the rest by its engine. the kernel
 * routines are none here, so it is empty and sized as clipsp writes it. */
static PVOID ExpClipCallbacks[0x1A0 / sizeof(PVOID)];

static ULONG IopAutoReboot = 1;

const ULONG64 *SeGetCiCallbacks(PULONG size_out)
{
  if (size_out)
    *size_out = sizeof(SeCiCallbacks);
  return SeCiCallbacks;
}

void ExpInitializeLibraries(void)
{
    /* InitBootProcessor: any other version pair is a bugcheck in the library. */
    if (bound(__imp_SymCryptModuleInit))
        ((void (*)(ULONG, ULONG))__imp_SymCryptModuleInit)(103, 12);

    /* Phase1InitializationDiscard: the transport's answer is ignored, without a debugger it declines. */
    if (bound(__imp_KdInitialize))
        ((NTSTATUS(NTAPI *)(ULONG, PVOID, PVOID))__imp_KdInitialize)(0, nullptr, &KdpContext);
    if (bound(__imp_KdInitialize))
        ((NTSTATUS(NTAPI *)(ULONG, PVOID, PVOID))__imp_KdInitialize)(1, nullptr, &KdpContext);

    /* InbvDriverInitialize: with no display adapter the library says so, and none of its drawing is called. */
    if (bound(__imp_VidInitialize))
        ((BOOLEAN(NTAPI *)(LONG, BOOLEAN, PVOID))__imp_VidInitialize)(0, TRUE, nullptr);

    /* ExpInitSystemPhase1: only a library that is not there may fail. */
    NTSTATUS status = STATUS_NOT_IMPLEMENTED;
    if (bound(__imp_ExpMicrocodeInitialization)) {
        status = ((NTSTATUS(NTAPI *)(ULONG))__imp_ExpMicrocodeInitialization)(1);
        if (!NT_SUCCESS(status) && status != STATUS_NOT_SUPPORTED && status != STATUS_NOT_IMPLEMENTED)
            KeBugCheckEx(0x00000032, status, 1, 0, 0); /* PHASE1_INITIALIZATION_FAILED. */
    }

    /* CmInitSystem1: there is no loader block to name a hive of initial machine configuration. */
    if (bound(__imp_CmSetInitMachineConfig))
        ((NTSTATUS(NTAPI *)(PVOID))__imp_CmSetInitMachineConfig)(nullptr);

    if (bound(__imp_TmInitSystem) &&
        NT_SUCCESS(((NTSTATUS(NTAPI *)(POBJECT_TYPE *, POBJECT_TYPE *, POBJECT_TYPE *, POBJECT_TYPE *))__imp_TmInitSystem)(
            &TmResourceManagerObjectType, &TmEnlistmentObjectType, &TmTransactionManagerObjectType,
            &TmTransactionObjectType)))
        ((NTSTATUS(NTAPI *)(void))__imp_TmInitSystemPhase2)();

    if (bound(__imp_ExpMicrocodeInitialization))
        ((NTSTATUS(NTAPI *)(ULONG))__imp_ExpMicrocodeInitialization)(2);

    /* SepInitializeCodeIntegrity: the default options, and the five lists of the loader block, which are none. */
    if (bound(__imp_CiInitialize)) {
        extern NTSTATUS NTAPI SeCiValidateFileObject(PFILE_OBJECT file, ULONG policy_flags, UCHAR requested_level,
                                                     PVOID signer_policy_out, PVOID tsa_policy_out,
                                                     PLARGE_INTEGER signing_time, PUCHAR thumbprint,
                                                     PULONG thumbprint_size, PULONG thumbprint_algorithm);
        extern NTSTATUS NTAPI SeCiCheckSignedFile(PVOID hash, SIZE_T hash_size, ULONG algorithm, PVOID certificate,
                                                  ULONG cert_size, PVOID signer_policy_out, PLARGE_INTEGER signing_time,
                                                  PVOID tsa_policy_out);
        extern NTSTATUS NTAPI SeCiVerifyHashInCatalog(PVOID hash, SIZE_T hash_size, ULONG algorithm, BOOLEAN reload,
                                                      ULONG flags, ULONG policy_flags, PVOID signer_policy_out,
                                                      PUNICODE_STRING catalog_name_out, PLARGE_INTEGER signing_time,
                                                      PVOID tsa_policy_out);
        PVOID lists[5] = {};
        SeCiCallbacks[0] = sizeof(SeCiCallbacks);
        SeCiCallbacks[RTL_NUMBER_OF(SeCiCallbacks) - 1] = 0x0A000010;
        SeCiPrivateApis[0] = (PVOID)SeCiValidateFileObject;
        SeCiPrivateApis[1] = (PVOID)SeCiCheckSignedFile;
        SeCiPrivateApis[2] = (PVOID)SeCiVerifyHashInCatalog;
        ULONG ci_opts = 0x00000006u;
        ULONG npp = VslGetNestedPageProtectionFlags();
        if (npp & 0x00000002u)
          ci_opts |= 0x00004000u;
        if (npp & 0x00000020u)
          ci_opts |= 0x00008000u;
        if (npp & 0x00000004u)
          ci_opts |= 0x00010000u;
        ((NTSTATUS(NTAPI *)(ULONG, PVOID, ULONG, PVOID, PVOID))
           __imp_CiInitialize)(ci_opts, lists, 5, SeCiCallbacks,
                               SeCiPrivateApis);
    }

    /* IoInitSystemPreDrivers: the transport once more, then the first phase of hardware errors. */
    if (bound(__imp_KdInitialize))
        ((NTSTATUS(NTAPI *)(ULONG, PVOID, PVOID))__imp_KdInitialize)(2, nullptr, &KdpContext);
    for (ULONG phase = 0; phase < 2 && bound(__imp_PshedInitialize); phase++) {
        status = ((NTSTATUS(NTAPI *)(PVOID))__imp_PshedInitialize)(nullptr);
        if (!NT_SUCCESS(status))
            KeBugCheckEx(0x00000122, 3, status, 0, 0); /* WHEA_INTERNAL_ERROR, as WheaInitialize raises it. */
        /* the log file system is a boot driver, started between the two phases. */
        PKLDR_DATA_TABLE_ENTRY clfs = phase ? nullptr : MiFindLoadedImage("CLFS.SYS");
        if (clfs && clfs->EntryPoint) {
            PDRIVER_OBJECT driver;
            IoCreateDriver(L"\\Driver\\CLFS", (PDRIVER_INITIALIZE)clfs->EntryPoint, &driver);
        }
    }

    /* IoInitSystem and Phase1InitializationIoReady: both answers are ignored. */
    if (bound(__imp_WerLiveKernelInitSystem))
        ((NTSTATUS(NTAPI *)(void))__imp_WerLiveKernelInitSystem)();
    if (bound(__imp_ClipSpInitialize))
        ((NTSTATUS(NTAPI *)(ULONG, PVOID))__imp_ClipSpInitialize)(0, ExpClipCallbacks);
}

/* CmCompleteRegistryInitialization, at the first NtInitializeRegistry. */
void ExpCompleteLibraries(void)
{
    if (bound(__imp_CmCompleteInitMachineConfig))
        ((void(NTAPI *)(PULONG))__imp_CmCompleteInitMachineConfig)(&IopAutoReboot);
}

#else

const ULONG64 *SeGetCiCallbacks(PULONG size_out)
{
  if (size_out)
    *size_out = 0;
  return nullptr;
}

void ExpInitializeLibraries(void)
{
}

void ExpCompleteLibraries(void)
{
}

#endif
