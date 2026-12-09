#include <mime/ddk.h>

/*
 * the code integrity library. on windows the kernel's SepInitializeCodeIntegrity hands CiInitialize a block of
 * callbacks to fill, and from then on SeValidateImageHeader and its kin reach the checks here through that block.
 * mime enforces code integrity in the kernel itself, in se/siglevel.c, so nothing here is reached on this machine:
 * the kernel has no such callback block and no driver imports this library. the module stands in the loaded module
 * list, as windows keeps it, so a driver that reads the list finds mime's image and not microsoft's file. its
 * routines keep the real contract and answer as the genuine ones do for an image this configuration cannot vouch
 * for.
 */

NTKERNELAPI ULONG DbgPrint(const char *format, ...);

#define STATUS_INVALID_IMAGE_HASH_ ((NTSTATUS)0xC0000428L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)
#define STATUS_REVISION_MISMATCH_ ((NTSTATUS)0xC0000059L)

/*
 * the callback block of windows 11 26300: SeCiCallbacks of the kernel, 0x110 bytes, the first field its size and the
 * field at 0x108 a version stamp, which CipInitialize checks before it fills the rest.
 */
#define CI_CALLBACK_SIZE 0x110
#define CI_CALLBACK_VERSION 0x0A000010
#define CI_CHAIN_TAG 0x72634943u /* 'CIcr' */

typedef NTSTATUS(NTAPI *CI_VALIDATE_FILE_OBJECT_FN)(PFILE_OBJECT file, ULONG policy_flags, UCHAR requested_level,
                                                    PVOID signer_policy, PVOID tsa_policy, PLARGE_INTEGER signing_time,
                                                    PUCHAR thumbprint, PULONG thumbprint_size,
                                                    PULONG thumbprint_algorithm);
typedef NTSTATUS(NTAPI *CI_CHECK_SIGNED_FILE_FN)(PVOID hash, SIZE_T hash_size, ULONG algorithm, PVOID certificate,
                                                 ULONG cert_size, PVOID signer_policy, PLARGE_INTEGER signing_time,
                                                 PVOID tsa_policy);
typedef NTSTATUS(NTAPI *CI_VERIFY_HASH_IN_CATALOG_FN)(PVOID hash, SIZE_T hash_size, ULONG algorithm, BOOLEAN reload,
                                                      ULONG flags, ULONG policy_flags, PVOID signer_policy,
                                                      PUNICODE_STRING catalog_name, PLARGE_INTEGER signing_time,
                                                      PVOID tsa_policy);
static CI_VALIDATE_FILE_OBJECT_FN g_validate_file_object;
static CI_CHECK_SIGNED_FILE_FN g_check_signed_file;
static CI_VERIFY_HASH_IN_CATALOG_FN g_verify_hash_in_catalog;

/* ------------------------------------------------------------------ the callbacks */

/*
 * the image checks. mime decides an image's signing level in the kernel before it is mapped, so a caller that reaches
 * these without that decision has nothing cached to stand on: as the genuine ones do for an image with no catalog and
 * no embedded signature, they report the hash as not trusted.
 */
static NTSTATUS NTAPI ci_validate_image_header(PFILE_OBJECT file, PVOID data, ULONG size, PVOID a4, ULONG flags,
                                               PULONG level, PUCHAR thumbprint, PVOID a8, PVOID a9, SIZE_T a10,
                                               PVOID a11, UCHAR a12, UCHAR a13)
{
    if (level)
        *level = 0;
    return STATUS_INVALID_IMAGE_HASH_;
}

static NTSTATUS NTAPI ci_validate_image_data(PVOID a1, PVOID a2, ULONG a3, PVOID a4, PVOID a5)
{
    return STATUS_INVALID_IMAGE_HASH_;
}

static NTSTATUS NTAPI ci_revalidate_image(PVOID a1, ULONG a2, PVOID a3, PVOID a4, PVOID a5)
{
    return STATUS_INVALID_IMAGE_HASH_;
}

/* the per file cache of a signing level. mime keeps none here, the kernel keeps its own, so nothing is stored. */
static NTSTATUS NTAPI ci_set_file_cache(PFILE_OBJECT file, PVOID info, ULONG size, PVOID a4)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_get_file_cache(PFILE_OBJECT file, PVOID info, PULONG size, PVOID a4)
{
    return STATUS_NOT_FOUND_;
}

static NTSTATUS NTAPI ci_query_information(PVOID a1, PVOID a2, ULONG a3, PULONG returned)
{
    if (returned)
        *returned = 0;
    return STATUS_NOT_FOUND_;
}

/* hashes a run of memory with the algorithm a caller names. the kernel hashes images itself, so none reaches this. */
static NTSTATUS NTAPI ci_hash_memory(PVOID data, SIZE_T size, ULONG algorithm, PUCHAR digest, PULONG digest_size)
{
    return STATUS_INVALID_PARAMETER_;
}

static NTSTATUS NTAPI ci_is_package_file(PFILE_OBJECT file, PVOID a2)
{
    return STATUS_NOT_FOUND_;
}

/* the order of two signing levels, as windows ranks them: the level codes already rank, so one less the other. */
static LONG NTAPI ci_compare_signing_levels(UCHAR a, UCHAR b)
{
    return (LONG)a - (LONG)b;
}

static NTSTATUS NTAPI ci_validate_file_as_image_type(PVOID a1, PVOID a2, ULONG a3, PVOID a4, PVOID a5, PVOID a6)
{
    return STATUS_INVALID_IMAGE_HASH_;
}

static NTSTATUS NTAPI ci_register_signing_information(PVOID a1, PVOID a2, PVOID a3)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_unregister_signing_information(PVOID a1, PVOID a2)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_initialize_policy(PVOID a1, PVOID a2)
{
    return STATUS_SUCCESS;
}

static void NTAPI ci_release_context(PVOID context)
{
}

static NTSTATUS NTAPI ci_get_strong_image_reference(PVOID a1, PVOID a2, PVOID a3)
{
    return STATUS_NOT_FOUND_;
}

static NTSTATUS NTAPI ci_hvci_set_image_base(PVOID a1, PVOID a2)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_query_policy_information(PVOID a1, PULONG size)
{
    if (size)
        *size = 0;
    return STATUS_NOT_FOUND_;
}

static NTSTATUS NTAPI ci_query_security_policy(PVOID a1, PULONG size)
{
    if (size)
        *size = 0;
    return STATUS_NOT_FOUND_;
}

static NTSTATUS NTAPI ci_set_information(PVOID a1, ULONG a2, PVOID a3, ULONG a4)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_set_information_process(PEPROCESS process, ULONG klass, PVOID info, ULONG size)
{
    return STATUS_SUCCESS;
}

/* the system is not evaluation licensed, so the build does not expire: the time windows hands back is zero. */
static NTSTATUS NTAPI ci_get_build_expiry_time(PLARGE_INTEGER time)
{
    if (time)
        time->QuadPart = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_check_process_debug_access_policy(PEPROCESS process, PVOID a2, PVOID a3)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_get_origin_claim_for_file(PFILE_OBJECT file, PVOID a2, PVOID a3)
{
    return STATUS_NOT_FOUND_;
}

static void NTAPI ci_delete_origin_claim_members(PVOID claim)
{
}

static void NTAPI ci_delete_origin_claim_for_file(PFILE_OBJECT file)
{
}

static NTSTATUS NTAPI ci_hvci_report_mm_incompatibility(PVOID a1, PVOID a2)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI ci_compare_existing_se_pool(PVOID a1, PVOID a2, PVOID a3)
{
    return STATUS_NOT_FOUND_;
}

static NTSTATUS NTAPI ci_set_cached_origin_claim(PVOID a1, PVOID a2, PVOID a3)
{
    return STATUS_SUCCESS;
}

/* developer mode is off on this machine. */
static BOOLEAN NTAPI ci_is_developer_mode_enabled(void)
{
    return FALSE;
}

static BOOLEAN NTAPI ci_is_trusted_launch_policy_enabled(void)
{
    return FALSE;
}

/* ------------------------------------------------------------------ init */

/*
 * CiInitialize of ci.dll 26300: the kernel passes its callback block and a table of the ntos routines the library
 * may call. the block's size and version are checked, the private routines are kept, and the block is filled with
 * this library's checks. the hypervisor code integrity path windows takes when a1 names it has no hardware here, so
 * the hvci only slots stay as this build leaves them, which windows also does when hvci is off.
 */
NTSTATUS NTAPI CiInitialize(ULONG options, PVOID a2, ULONG a3, PVOID callbacks, PVOID private_apis)
{
    PUCHAR c = callbacks;
    if (!c || *(PULONG)c != CI_CALLBACK_SIZE)
        return STATUS_INVALID_PARAMETER_;
    if (*(PULONG)(c + 0x108) != CI_CALLBACK_VERSION)
        return STATUS_REVISION_MISMATCH_;
    (void)options;
    (void)a2;
    (void)a3;
    if (private_apis) {
        g_validate_file_object = (CI_VALIDATE_FILE_OBJECT_FN)((PVOID *)private_apis)[0];
        g_check_signed_file = (CI_CHECK_SIGNED_FILE_FN)((PVOID *)private_apis)[1];
        g_verify_hash_in_catalog = (CI_VERIFY_HASH_IN_CATALOG_FN)((PVOID *)private_apis)[2];
    }

    /* the slots at the offsets CipInitialize of ci.dll 26300 writes, 0x70 and the hvci only slots left as they came. */
    *(PVOID *)(c + 0x08) = ci_set_file_cache;
    *(PVOID *)(c + 0x10) = ci_get_file_cache;
    *(PVOID *)(c + 0x18) = ci_query_information;
    *(PVOID *)(c + 0x20) = ci_validate_image_header;
    *(PVOID *)(c + 0x28) = ci_validate_image_data;
    *(PVOID *)(c + 0x30) = ci_hash_memory;
    *(PVOID *)(c + 0x38) = ci_is_package_file;
    *(PVOID *)(c + 0x40) = ci_compare_signing_levels;
    *(PVOID *)(c + 0x48) = ci_validate_file_as_image_type;
    *(PVOID *)(c + 0x50) = ci_register_signing_information;
    *(PVOID *)(c + 0x58) = ci_unregister_signing_information;
    *(PVOID *)(c + 0x60) = ci_initialize_policy;
    *(PVOID *)(c + 0x68) = ci_release_context;
    *(PVOID *)(c + 0x78) = ci_get_strong_image_reference;
    *(PVOID *)(c + 0x80) = ci_hvci_set_image_base;
    *(PVOID *)(c + 0x88) = ci_query_policy_information;
    *(PVOID *)(c + 0x90) = ci_query_security_policy;
    *(PVOID *)(c + 0x98) = ci_revalidate_image;
    *(PVOID *)(c + 0xA0) = ci_set_information;
    *(PVOID *)(c + 0xA8) = ci_set_information_process;
    *(PVOID *)(c + 0xB0) = ci_get_build_expiry_time;
    *(PVOID *)(c + 0xB8) = ci_check_process_debug_access_policy;
    *(PVOID *)(c + 0xC0) = ci_get_origin_claim_for_file;
    *(PVOID *)(c + 0xC8) = ci_delete_origin_claim_members;
    *(PVOID *)(c + 0xD0) = ci_delete_origin_claim_for_file;
    *(PVOID *)(c + 0xD8) = ci_hvci_report_mm_incompatibility;
    *(PVOID *)(c + 0xE0) = ci_compare_existing_se_pool;
    *(PVOID *)(c + 0xE8) = ci_set_cached_origin_claim;
    *(PVOID *)(c + 0xF0) = ci_is_developer_mode_enabled;
    *(PVOID *)(c + 0x100) = ci_is_trusted_launch_policy_enabled;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ the driver facing checks */

/*
 * the checks a driver calls on its own: a signed file, a hash sought in a catalog, a file object validated. mime
 * vouches for an image in the kernel when it is mapped, never from this standalone path, which has no catalog store
 * and no cached level to read. each answers as the genuine one does when it can find nothing to trust the input by.
 */
NTSTATUS NTAPI CiCheckSignedFile(PVOID hash, SIZE_T hash_size, ULONG algorithm, PVOID certificate, ULONG cert_size,
                                 PVOID policy, PLARGE_INTEGER signing_time, PVOID tsa_policy)
{
    if (!g_check_signed_file)
        return STATUS_INVALID_IMAGE_HASH_;
    return g_check_signed_file(hash, hash_size, algorithm, certificate, cert_size, policy, signing_time, tsa_policy);
}

NTSTATUS NTAPI CiVerifyHashInCatalog(PVOID hash, SIZE_T hash_size, ULONG algorithm, BOOLEAN reload, ULONG flags,
                                     ULONG policy_flags, PVOID signer_policy, PUNICODE_STRING catalog_name,
                                     PLARGE_INTEGER signing_time, PVOID tsa_policy)
{
    if (!g_verify_hash_in_catalog)
        return STATUS_NOT_FOUND_;
    return g_verify_hash_in_catalog(hash, hash_size, algorithm, reload, flags, policy_flags, signer_policy,
                                    catalog_name, signing_time, tsa_policy);
}

NTSTATUS NTAPI CiValidateFileObject(PFILE_OBJECT file, ULONG policy_flags, UCHAR requested_level, PVOID signer_policy,
                                    PVOID tsa_policy, PLARGE_INTEGER signing_time, PUCHAR thumbprint,
                                    PULONG thumbprint_size, PULONG thumbprint_algorithm)
{
    if (!g_validate_file_object)
        return STATUS_INVALID_IMAGE_HASH_;
    return g_validate_file_object(file, policy_flags, requested_level, signer_policy, tsa_policy, signing_time,
                                  thumbprint, thumbprint_size, thumbprint_algorithm);
}

NTSTATUS NTAPI CiFindPageHashesInCatalog(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7)
{
    return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI CiFindPageHashesInSignedFile(PVOID a1, PVOID a2, PVOID a3, PVOID a4, PVOID a5, PVOID a6, PVOID a7)
{
    return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI CiGetPKCS7DigestIdx(PVOID a1, PVOID a2, PVOID a3, PVOID a4)
{
    return STATUS_INVALID_PARAMETER_;
}

/* frees a PolicyInfo block allocated by CiValidateFileObject, matching MincryptFreePolicyInfo in ci.dll 26300. */
void NTAPI CiFreePolicyInfo(PVOID policy)
{
    if (!policy || *(PULONG)policy == 0)
        return;
    PVOID chain = *(PVOID *)((PUCHAR)policy + 0x10);
    if (chain)
        ExFreePoolWithTag(chain, CI_CHAIN_TAG);
    ULONG64 *q = policy;
    for (ULONG i = 0; i < 6; i++)
        q[i] = 0;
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

/* loaded as a library of the kernel, never started as a driver: its entry fails as the genuine image's does. */
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_UNSUCCESSFUL;
}
