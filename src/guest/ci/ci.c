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
#define STATUS_NO_MEMORY_ ((NTSTATUS)0xC0000017L)
#define STATUS_ACCESS_DENIED_ ((NTSTATUS)0xC0000022L)
#define STATUS_REVISION_MISMATCH_ ((NTSTATUS)0xC0000059L)
#define STATUS_INVALID_PARAMETER_1_ ((NTSTATUS)0xC00000EFL)
#define STATUS_INVALID_PARAMETER_3_ ((NTSTATUS)0xC00000F1L)
#define STATUS_INVALID_PARAMETER_4_ ((NTSTATUS)0xC00000F2L)
#define STATUS_INVALID_PARAMETER_5_ ((NTSTATUS)0xC00000F3L)
#define STATUS_INVALID_BUFFER_SIZE_ ((NTSTATUS)0xC0000206L)
#define STATUS_INVALID_IMAGE_FORMAT_ ((NTSTATUS)0xC000007BL)
#define STATUS_SECTION_PROTECTION_ ((NTSTATUS)0xC000004EL)
#define STATUS_NOT_SUPPORTED_ ((NTSTATUS)0xC00000BBL)
#define STATUS_MAPPED_ALIGNMENT_ ((NTSTATUS)0xC0000220L)
#define STATUS_CI_POLICY_NOT_FOUND_ ((NTSTATUS)0xC0E90002L)

/*
 * the callback block of windows 11: SeCiCallbacks of the kernel, 0x110 bytes, the first field its size and the
 * field at 0x108 a version stamp, which CipInitialize checks before it fills the rest.
 */
#define CI_CALLBACK_SIZE 0x110
#define CI_CALLBACK_VERSION 0x0A000010
#define CI_CHAIN_TAG 0x72634943u /* 'CIcr' */
#define CI_SIGNER_TAG 0x63734943u /* 'CIsc' */

typedef struct CI_RUNTIME_SIGNER {
  struct CI_RUNTIME_SIGNER *Next;
  ULONG RefCount;
  UCHAR SigningLevel;
  ULONG HashAlg;
  ULONG HashLen;
  UCHAR Hash[64];
} CI_RUNTIME_SIGNER;

static KSPIN_LOCK g_signer_lock;
static CI_RUNTIME_SIGNER *g_runtime_signers;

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
static ULONG g_trusted_origin_claim_id;
static volatile ULONG g_CiOptions;

/* ------------------------------------------------------------------ the callbacks */

/*
 * the image checks. mime decides an image's signing level in the kernel before it is mapped, so a caller that reaches
 * these without that decision has nothing cached to stand on: as the genuine ones do for an image with no catalog and
 * no embedded signature, they report the hash as not trusted.
 */
static USHORT ci_rd16(const UCHAR *p)
{
  return (USHORT)((USHORT)p[0] | ((USHORT)p[1] << 8));
}

static ULONG ci_rd32(const UCHAR *p)
{
  return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) |
         ((ULONG)p[3] << 24);
}

static NTSTATUS ci_check_hvci_compliance(const UCHAR *image, ULONG size)
{
  if (!image || size < 0x40u || ci_rd16(image) != 0x5A4Du)
    return STATUS_INVALID_IMAGE_FORMAT_;
  ULONG lfanew = ci_rd32(image + 0x3Cu);
  if (lfanew < 0x40u || lfanew > size || size - lfanew < 0x1Au)
    return STATUS_INVALID_IMAGE_FORMAT_;
  const UCHAR *nt = image + lfanew;
  ULONG nt_avail = size - lfanew;
  if (ci_rd32(nt) != 0x00004550u)
    return STATUS_INVALID_IMAGE_FORMAT_;

  USHORT num_sections = ci_rd16(nt + 6u);
  USHORT opt_size = ci_rd16(nt + 20u);
  USHORT magic = ci_rd16(nt + 24u);
  ULONG flags = 0;
  ULONG iat_off = 0;
  ULONG rva_count_off = 0;
  ULONG min_opt = 0;
  if (magic == 0x20Bu) {
    iat_off = 232u;
    rva_count_off = 132u;
    min_opt = 112u;
  }
  else if (magic == 0x10Bu) {
    flags = 0x001u;
    iat_off = 216u;
    rva_count_off = 116u;
    min_opt = 96u;
  }
  else {
    return STATUS_INVALID_IMAGE_FORMAT_;
  }
  if (opt_size < min_opt || (ULONG64)24u + opt_size > nt_avail)
    return STATUS_INVALID_IMAGE_FORMAT_;
  ULONG sec_off = 24u + opt_size;
  if ((ULONG64)sec_off + (ULONG64)num_sections * 40u > nt_avail)
    return STATUS_INVALID_IMAGE_FORMAT_;

  ULONG sec_align = ci_rd32(nt + 56u);
  ULONG size_of_headers = ci_rd32(nt + 84u);
  if (sec_align == 0 || (sec_align & 0xFFFu) != 0)
    flags |= 0x002u;

  ULONG iat_va = 0;
  ULONG iat_end = 0;
  ULONG rva_count = ci_rd32(nt + rva_count_off);
  if (rva_count > 12u && (ULONG64)iat_off + 8u <= (ULONG64)24u + opt_size) {
    iat_va = ci_rd32(nt + iat_off);
    if (iat_va != 0) {
      ULONG iat_sz = ci_rd32(nt + iat_off + 4u);
      if (iat_sz != 0) {
        iat_end = iat_va + iat_sz - 1u;
        if (iat_end < iat_va) {
          flags |= 0x040u;
          iat_end = 0;
        }
      }
    }
  }

  ULONG prev_end_page =
    (size_of_headers >> 12) + ((size_of_headers & 0xFFFu) != 0);
  ULONG raw_cursor = size_of_headers;
  ULONG align_mask = sec_align - 1u;
  for (USHORT i = 0; i < num_sections; i++) {
    const UCHAR *sec = nt + sec_off + (ULONG)i * 40u;
    ULONG vsize = ci_rd32(sec + 8u);
    ULONG va = ci_rd32(sec + 12u);
    ULONG raw_sz = ci_rd32(sec + 16u);
    ULONG raw_ptr = ci_rd32(sec + 20u);
    ULONG ch = ci_rd32(sec + 36u);

    if ((va & align_mask) != 0)
      flags |= 0x004u;
    ULONG sec_page = va >> 12;
    if (sec_page < prev_end_page)
      flags |= 0x200u;
    prev_end_page = sec_page + (vsize >> 12) + ((vsize & 0xFFFu) != 0);

    if ((ch & 0xA0000000u) == 0xA0000000u) {
      if (!(ch & 0x02000000u))
        flags |= 0x008u;
      if (ch & 0x10000000u)
        flags |= 0x010u;
    }

    if (raw_sz != 0) {
      if (raw_ptr != raw_cursor)
        flags |= 0x100u;
      ULONG raw_end = raw_ptr + raw_sz;
      raw_cursor = raw_end;
      if (raw_end < raw_ptr)
        flags |= 0x400u;
    }

    if (iat_end != 0 && (ch & 0x20000000u) != 0) {
      if ((iat_va >= va && iat_va < va + vsize) ||
          (iat_end >= va && iat_va < va))
        flags |= 0x020u;
    }
  }

  if (!flags)
    return STATUS_SUCCESS;
  if (flags & 0x006u)
    return STATUS_MAPPED_ALIGNMENT_;
  if (flags & 0x018u)
    return STATUS_SECTION_PROTECTION_;
  return STATUS_NOT_SUPPORTED_;
}

static NTSTATUS NTAPI ci_validate_image_header(PFILE_OBJECT file, PVOID data,
                                               ULONG size, PVOID a4,
                                               ULONG flags, PULONG level,
                                               PUCHAR thumbprint, PVOID a8,
                                               PVOID a9, SIZE_T a10, PVOID a11,
                                               UCHAR a12, UCHAR a13)
{
  (void)a4;
  (void)a8;
  (void)a9;
  (void)a10;
  (void)a11;
  (void)a12;
  (void)a13;
  if (level)
    *level = 0;
  if (data && size) {
    NTSTATUS hvci_status = ci_check_hvci_compliance((const UCHAR *)data, size);
    if (!NT_SUCCESS(hvci_status))
      return hvci_status;
  }
  if (file && g_validate_file_object)
    return g_validate_file_object(file, flags | 1u, 0, nullptr, nullptr,
                                  nullptr, thumbprint, nullptr, nullptr);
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
 * CiInitialize of ci.dll: the kernel passes its callback block and a table of the ntos routines the library
 * may call. the block's size and version are checked, the private routines are kept, and the block is filled with
 * this library's checks. the hypervisor code integrity path windows takes when a1 names it has no hardware here, so
 * the hvci only slots stay as this build leaves them, which windows also does when hvci is off.
 */
__attribute__((noinline)) NTSTATUS NTAPI CipInitialize(
  ULONG options, PVOID a2, ULONG a3, PVOID callbacks, PVOID private_apis)
{
  g_CiOptions = options;
  (void)a2;
  (void)a3;
  PUCHAR c = callbacks;
  if (!c || *(PULONG)c != CI_CALLBACK_SIZE) {
    return STATUS_INVALID_PARAMETER_;
  }
  if (*(PULONG)(c + 0x108) != CI_CALLBACK_VERSION) {
    return STATUS_REVISION_MISMATCH_;
  }
  if (private_apis) {
    g_validate_file_object =
      (CI_VALIDATE_FILE_OBJECT_FN)((PVOID *)private_apis)[0];
    g_check_signed_file =
      (CI_CHECK_SIGNED_FILE_FN)((PVOID *)private_apis)[1];
    g_verify_hash_in_catalog =
      (CI_VERIFY_HASH_IN_CATALOG_FN)((PVOID *)private_apis)[2];
  }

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

NTSTATUS NTAPI CiInitialize(ULONG options, PVOID a2, ULONG a3, PVOID callbacks,
                            PVOID private_apis)
{
  NTSTATUS status = CipInitialize(options, a2, a3, callbacks, private_apis);
  __asm__ volatile("" : "+r"(status));
  return status;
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

NTSTATUS NTAPI CiFindPageHashesInCatalog(
  PVOID first_page_hash,
  ULONG page_hash_len,
  ULONG hash_alg,
  ULONG flags,
  PVOID *hashes_out,
  PULONG hashes_len_out,
  PVOID policy_info
)
{
  if (!first_page_hash || !page_hash_len) {
    return STATUS_INVALID_PARAMETER_;
  }
  if (hashes_out) {
    *hashes_out = nullptr;
  }
  if (hashes_len_out) {
    *hashes_len_out = 0;
  }
  if (g_verify_hash_in_catalog) {
    NTSTATUS st = g_verify_hash_in_catalog(
      first_page_hash,
      page_hash_len,
      hash_alg,
      FALSE,
      flags,
      0,
      policy_info,
      nullptr,
      nullptr,
      nullptr
    );
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }
  return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI CiFindPageHashesInSignedFile(
  PVOID first_page_hash,
  ULONG page_hash_len,
  ULONG hash_alg,
  PVOID cert_buf,
  ULONG cert_len,
  PVOID *hashes_out,
  PULONG hashes_len_out
)
{
  if (!first_page_hash || !page_hash_len || !cert_buf || !cert_len) {
    return STATUS_INVALID_PARAMETER_;
  }
  if (hashes_out) {
    *hashes_out = nullptr;
  }
  if (hashes_len_out) {
    *hashes_len_out = 0;
  }
  if (g_check_signed_file) {
    NTSTATUS st = g_check_signed_file(
      first_page_hash,
      page_hash_len,
      hash_alg,
      cert_buf,
      cert_len,
      nullptr,
      nullptr,
      nullptr
    );
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }
  return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI CiGetPKCS7DigestIdx(
  const UCHAR *pkcs7,
  ULONG pkcs7_len,
  PULONG digest_offset,
  PULONG digest_len
)
{
  if (!pkcs7 || pkcs7_len < 16 || !digest_offset || !digest_len) {
    return STATUS_INVALID_PARAMETER_;
  }
  if (pkcs7[0] != 0x30) {
    return STATUS_INVALID_PARAMETER_;
  }
  static const UCHAR oid_sha256[9] = {
    0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01
  };
  for (ULONG i = 0; i + sizeof(oid_sha256) + 2 < pkcs7_len; i++) {
    if (pkcs7[i] != 0x06 || pkcs7[i + 1] != sizeof(oid_sha256)) {
      continue;
    }
    BOOLEAN eq = TRUE;
    for (ULONG k = 0; k < sizeof(oid_sha256); k++) {
      if (pkcs7[i + 2 + k] != oid_sha256[k]) {
        eq = FALSE;
        break;
      }
    }
    if (!eq) {
      continue;
    }
    for (ULONG j = i + 2 + sizeof(oid_sha256); j + 34 <= pkcs7_len; j++) {
      if (pkcs7[j] == 0x04 && pkcs7[j + 1] == 32) {
        *digest_offset = j + 2;
        *digest_len = 32;
        return STATUS_SUCCESS;
      }
    }
  }
  return STATUS_NOT_FOUND_;
}

/* frees a PolicyInfo block allocated by CiValidateFileObject, matching MincryptFreePolicyInfo in ci.dll. */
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

typedef struct CI_CERT_BLOB {
  ULONG Length;
  const UCHAR *Data;
} CI_CERT_BLOB;

typedef PVOID (NTAPI *CI_ALLOC_FN)(SIZE_T size);

typedef struct CI_DER {
  const UCHAR *Data;
  SIZE_T Size;
} CI_DER;

typedef struct CI_TLV {
  UCHAR Tag;
  const UCHAR *Content;
  SIZE_T Length;
} CI_TLV;

typedef struct CI_RDN_VALUE {
  const UCHAR *Data;
  USHORT Length;
  UCHAR Tag;
} CI_RDN_VALUE;

static BOOLEAN ci_der_next(CI_DER *d, CI_TLV *t)
{
  if (d->Size < 2) {
    return FALSE;
  }
  const UCHAR *p = d->Data;
  SIZE_T head = 2;
  SIZE_T len = p[1];
  if (len & 0x80u) {
    ULONG n = (ULONG)(len & 0x7Fu);
    if (!n || n > 4 || d->Size < 2 + n) {
      return FALSE;
    }
    len = 0;
    for (ULONG i = 0; i < n; i++) {
      len = (len << 8) | p[2 + i];
    }
    head += n;
  }
  if (len > d->Size - head) {
    return FALSE;
  }
  t->Tag = p[0];
  t->Content = p + head;
  t->Length = len;
  d->Data += head + len;
  d->Size -= head + len;
  return TRUE;
}

static BOOLEAN ci_der_take(CI_DER *d, UCHAR tag, CI_TLV *t)
{
  return ci_der_next(d, t) && t->Tag == tag;
}

static BOOLEAN ci_parse_cert_subject(
  const UCHAR *data, SIZE_T size, CI_TLV *subject)
{
  CI_DER d = {data, size};
  CI_TLV outer, tbs, alg, sig, t, skip;
  if (!ci_der_take(&d, 0x30, &outer)) {
    return FALSE;
  }
  CI_DER od = {outer.Content, outer.Length};
  if (!ci_der_take(&od, 0x30, &tbs) ||
      !ci_der_take(&od, 0x30, &alg) ||
      !ci_der_take(&od, 0x03, &sig)) {
    return FALSE;
  }
  CI_DER td = {tbs.Content, tbs.Length};
  if (!ci_der_next(&td, &t)) {
    return FALSE;
  }
  if (t.Tag == 0xA0 && !ci_der_next(&td, &t)) {
    return FALSE;
  }
  if (t.Tag != 0x02 ||
      !ci_der_take(&td, 0x30, &skip) ||
      !ci_der_take(&td, 0x30, &skip) ||
      !ci_der_take(&td, 0x30, &skip) ||
      !ci_der_take(&td, 0x30, subject)) {
    return FALSE;
  }
  return TRUE;
}

static BOOLEAN ci_rdn_to_wchars(
  const CI_RDN_VALUE *v, WCHAR *out, ULONG *wchars_out)
{
  ULONG count = 0;
  if (v->Tag == 0x0C) {
    ULONG i = 0;
    while (i < v->Length) {
      UCHAR c = v->Data[i];
      ULONG cp = 0;
      if (c < 0x80u) {
        cp = c;
        i += 1;
      }
      else if ((c & 0xE0u) == 0xC0u) {
        if (i + 1 >= v->Length || (v->Data[i + 1] & 0xC0u) != 0x80u) {
          return FALSE;
        }
        cp = ((ULONG)(c & 0x1Fu) << 6) | (v->Data[i + 1] & 0x3Fu);
        if (cp < 0x80u) {
          return FALSE;
        }
        i += 2;
      }
      else if ((c & 0xF0u) == 0xE0u) {
        if (i + 2 >= v->Length ||
            (v->Data[i + 1] & 0xC0u) != 0x80u ||
            (v->Data[i + 2] & 0xC0u) != 0x80u) {
          return FALSE;
        }
        cp = ((ULONG)(c & 0x0Fu) << 12) |
             ((ULONG)(v->Data[i + 1] & 0x3Fu) << 6) |
             (v->Data[i + 2] & 0x3Fu);
        if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
          return FALSE;
        }
        i += 3;
      }
      else if ((c & 0xF8u) == 0xF0u) {
        if (i + 3 >= v->Length ||
            (v->Data[i + 1] & 0xC0u) != 0x80u ||
            (v->Data[i + 2] & 0xC0u) != 0x80u ||
            (v->Data[i + 3] & 0xC0u) != 0x80u) {
          return FALSE;
        }
        cp = ((ULONG)(c & 0x07u) << 18) |
             ((ULONG)(v->Data[i + 1] & 0x3Fu) << 12) |
             ((ULONG)(v->Data[i + 2] & 0x3Fu) << 6) |
             (v->Data[i + 3] & 0x3Fu);
        if (cp < 0x10000u || cp > 0x10FFFFu) {
          return FALSE;
        }
        i += 4;
      }
      else {
        return FALSE;
      }
      if (cp <= 0xFFFFu) {
        if (out) {
          out[count] = (WCHAR)cp;
        }
        count++;
      }
      else {
        cp -= 0x10000u;
        if (out) {
          out[count] = (WCHAR)(0xD800u + (cp >> 10));
          out[count + 1] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
        }
        count += 2;
      }
    }
  }
  else if (v->Tag == 0x1E) {
    ULONG pairs = v->Length / 2;
    for (ULONG i = 0; i < pairs; i++) {
      WCHAR ch = (WCHAR)(((USHORT)v->Data[i * 2] << 8) | v->Data[i * 2 + 1]);
      if (out) {
        out[count] = ch;
      }
      count++;
    }
  }
  else {
    for (ULONG i = 0; i < v->Length; i++) {
      if (out) {
        out[count] = (WCHAR)v->Data[i];
      }
      count++;
    }
  }
  *wchars_out = count;
  return TRUE;
}

NTSTATUS NTAPI CiGetCertPublisherName(
  const CI_CERT_BLOB *cert, CI_ALLOC_FN alloc, PUNICODE_STRING name)
{
  static const UCHAR OID_TAIL[4] = {0x0A, 0x07, 0x08, 0x06};
  static const WCHAR PREFIX[4] = {L'O', L'L', L'S', L'C'};

  if (!name) {
    return STATUS_INVALID_PARAMETER_;
  }
  name->Length = 0;
  name->MaximumLength = 0;
  name->Buffer = nullptr;
  if (!cert || !cert->Data || !cert->Length || !alloc) {
    return STATUS_UNSUCCESSFUL;
  }

  CI_TLV subject;
  if (!ci_parse_cert_subject(cert->Data, cert->Length, &subject)) {
    return STATUS_UNSUCCESSFUL;
  }

  CI_RDN_VALUE rdns[4];
  for (ULONG i = 0; i < 4; i++) {
    rdns[i].Data = nullptr;
    rdns[i].Length = 0;
    rdns[i].Tag = 0;
  }

  CI_DER sd = {subject.Content, subject.Length};
  CI_TLV set_tlv;
  while (ci_der_take(&sd, 0x31, &set_tlv)) {
    CI_DER rdn_d = {set_tlv.Content, set_tlv.Length};
    CI_TLV seq_tlv;
    while (ci_der_take(&rdn_d, 0x30, &seq_tlv)) {
      CI_DER atv = {seq_tlv.Content, seq_tlv.Length};
      CI_TLV oid, val;
      if (!ci_der_take(&atv, 0x06, &oid) || !ci_der_next(&atv, &val)) {
        continue;
      }
      if (oid.Length != 3 || oid.Content[0] != 0x55 || oid.Content[1] != 0x04) {
        continue;
      }
      if (!val.Length || val.Length > 0xFFFFu) {
        continue;
      }
      for (ULONG slot = 0; slot < 4; slot++) {
        if (oid.Content[2] == OID_TAIL[slot] && !rdns[slot].Length) {
          rdns[slot].Data = val.Content;
          rdns[slot].Length = (USHORT)val.Length;
          rdns[slot].Tag = val.Tag;
          break;
        }
      }
    }
  }

  ULONG found = 0;
  for (ULONG i = 0; i < 4; i++) {
    if (rdns[i].Length) {
      found++;
    }
  }
  if (found < 4 && (found < 2 || !rdns[0].Length)) {
    return STATUS_UNSUCCESSFUL;
  }

  ULONG total_wchars = 0;
  ULONG part_wchars[4] = {0, 0, 0, 0};
  for (ULONG i = 0; i < 4; i++) {
    if (!rdns[i].Length) {
      continue;
    }
    if (!ci_rdn_to_wchars(&rdns[i], nullptr, &part_wchars[i])) {
      return STATUS_UNSUCCESSFUL;
    }
    if (total_wchars) {
      total_wchars += 2;
    }
    total_wchars += 2 + part_wchars[i];
    if (total_wchars > 0x7FFEu) {
      return STATUS_INTEGER_OVERFLOW;
    }
  }

  ULONG byte_len = total_wchars * sizeof(WCHAR);
  ULONG alloc_bytes = byte_len + sizeof(WCHAR);
  WCHAR *buf = (WCHAR *)alloc(alloc_bytes);
  if (!buf) {
    return STATUS_NO_MEMORY_;
  }

  ULONG pos = 0;
  for (ULONG i = 0; i < 4; i++) {
    if (!rdns[i].Length) {
      continue;
    }
    if (pos) {
      buf[pos++] = L',';
      buf[pos++] = L' ';
    }
    buf[pos++] = PREFIX[i];
    buf[pos++] = L'=';
    ULONG written = 0;
    ci_rdn_to_wchars(&rdns[i], buf + pos, &written);
    pos += written;
  }
  buf[pos] = 0;
  name->Buffer = buf;
  name->Length = (USHORT)byte_len;
  name->MaximumLength = (USHORT)alloc_bytes;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CiGetPEInformation(PULONG buf, ULONG in_size, ULONG out_size)
{
  if (!buf) {
    return STATUS_INVALID_PARAMETER_;
  }
  if (in_size < 0xCu) {
    return STATUS_INVALID_BUFFER_SIZE_;
  }
  ULONG op = buf[2];
  if (op == 2u) {
    if (in_size < 0x34u) {
      return STATUS_INVALID_BUFFER_SIZE_;
    }
    if (out_size < 0x48u || buf[1] < 0x48u) {
      return STATUS_ACCESS_DENIED_;
    }
    return STATUS_INVALID_PARAMETER_;
  }
  if (op == 3u) {
    if (out_size < 0x30u) {
      return STATUS_INVALID_BUFFER_SIZE_;
    }
    buf[1] = (ULONG)STATUS_NOT_FOUND_;
    return STATUS_SUCCESS;
  }
  if (op == 4u) {
    if (out_size < 0x30u || in_size < 0x24u) {
      return STATUS_INVALID_BUFFER_SIZE_;
    }
    buf[1] = 0;
    buf[2] = 0;
    buf[4] = 0;
    return STATUS_SUCCESS;
  }
  if (op == 5u) {
    if (in_size < 0x48u) {
      return STATUS_INVALID_BUFFER_SIZE_;
    }
    ULONG c1 = buf[6];
    if (c1 >= 0xFFFFFFB8u) {
      return STATUS_INVALID_BUFFER_SIZE_;
    }
    ULONG off2 = c1 + 72u;
    ULONG total = off2 + buf[10];
    ULONG_PTR base = (ULONG_PTR)buf;
    ULONG64 p1 = (ULONG64)buf[4] | ((ULONG64)buf[5] << 32);
    ULONG64 p2 = (ULONG64)buf[8] | ((ULONG64)buf[9] << 32);
    if (total < off2 || total > in_size || total != buf[1] ||
        p1 != (ULONG64)(base + 72u) || p2 != (ULONG64)(base + off2)) {
      return STATUS_INVALID_BUFFER_SIZE_;
    }
    return STATUS_INVALID_PARAMETER_;
  }
  return STATUS_UNSUCCESSFUL;
}

void NTAPI CiSetTrustedOriginClaimId(ULONG claim_id)
{
  g_trusted_origin_claim_id = claim_id;
  (void)g_trusted_origin_claim_id;
}

static BOOLEAN ci_valid_oid_string(const UNICODE_STRING *s)
{
  if (!s || !s->Buffer || !s->Length || s->Length > 0x80u || (s->Length & 1u)) {
    return FALSE;
  }
  ULONG chars = s->Length / sizeof(WCHAR);
  BOOLEAN saw_dot = FALSE;
  BOOLEAN prev_dot = TRUE;
  for (ULONG i = 0; i < chars; i++) {
    WCHAR ch = s->Buffer[i];
    if (ch == L'.') {
      if (prev_dot) {
        return FALSE;
      }
      saw_dot = TRUE;
      prev_dot = TRUE;
    }
    else if (ch >= L'0' && ch <= L'9') {
      prev_dot = FALSE;
    }
    else {
      return FALSE;
    }
  }
  return saw_dot && !prev_dot;
}

static ULONG ci_hash_alg_length(ULONG alg)
{
  switch (alg) {
    case 0x8004u:
      return 20u;
    case 0x800Cu:
      return 32u;
    case 0x800Du:
      return 48u;
    case 0x800Eu:
      return 64u;
    default:
      return 0u;
  }
}

static BOOLEAN ci_bytes_equal(const UCHAR *a, const UCHAR *b, ULONG len)
{
  for (ULONG i = 0; i < len; i++) {
    if (a[i] != b[i]) {
      return FALSE;
    }
  }
  return TRUE;
}

NTSTATUS NTAPI CiValidateFileAsImageType(
  ULONG image_type, PFILE_OBJECT file, ULONG flags)
{
  if (image_type >= 4u) {
    return STATUS_INVALID_PARAMETER_1_;
  }
  if (image_type == 2u) {
    return STATUS_CI_POLICY_NOT_FOUND_;
  }
  if (!file || !g_validate_file_object) {
    return STATUS_INVALID_IMAGE_HASH_;
  }
  ULONG policy_flags = flags | (image_type <= 1u ? 1u : 0u);
  NTSTATUS status = g_validate_file_object(
    file, policy_flags, 0, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr);
  if (NT_SUCCESS(status) && image_type == 0u) {
    return STATUS_INVALID_IMAGE_HASH_;
  }
  return status;
}

NTSTATUS NTAPI CiRegisterSigningInformation(
  UCHAR signing_level, const UCHAR *hash, ULONG hash_len, ULONG hash_alg,
  const UNICODE_STRING *ekus, ULONG eku_count, PVOID *handle_out)
{
  if (signing_level != 7u) {
    return STATUS_INVALID_PARAMETER_1_;
  }
  if (hash_alg <= 0x8003u) {
    return STATUS_INVALID_IMAGE_HASH_;
  }
  if (hash) {
    ULONG expected = ci_hash_alg_length(hash_alg);
    if (!expected) {
      return STATUS_INVALID_PARAMETER_4_;
    }
    if (hash_len != expected) {
      return STATUS_INVALID_PARAMETER_3_;
    }
  }
  else {
    hash_len = 0;
  }
  if (eku_count) {
    if (!ekus) {
      return STATUS_INVALID_PARAMETER_5_;
    }
    for (ULONG i = 0; i < eku_count; i++) {
      if (!ci_valid_oid_string(&ekus[i])) {
        return STATUS_INVALID_PARAMETER_5_;
      }
    }
  }

  CI_RUNTIME_SIGNER *node = (CI_RUNTIME_SIGNER *)ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(CI_RUNTIME_SIGNER), CI_SIGNER_TAG);
  if (!node) {
    return STATUS_NO_MEMORY_;
  }
  node->Next = nullptr;
  node->RefCount = 1u;
  node->SigningLevel = signing_level;
  node->HashAlg = hash_len ? hash_alg : 0u;
  node->HashLen = hash_len;
  for (ULONG i = 0; i < hash_len; i++) {
    node->Hash[i] = hash[i];
  }

  CI_RUNTIME_SIGNER *existing = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_signer_lock, &irql);
  for (CI_RUNTIME_SIGNER *cur = g_runtime_signers; cur; cur = cur->Next) {
    if (cur->SigningLevel == node->SigningLevel &&
        cur->HashAlg == node->HashAlg &&
        cur->HashLen == node->HashLen &&
        ci_bytes_equal(cur->Hash, node->Hash, node->HashLen)) {
      cur->RefCount++;
      existing = cur;
      break;
    }
  }
  if (!existing) {
    node->Next = g_runtime_signers;
    g_runtime_signers = node;
    existing = node;
    node = nullptr;
  }
  KeReleaseSpinLock(&g_signer_lock, irql);

  if (node) {
    ExFreePoolWithTag(node, CI_SIGNER_TAG);
  }
  if (handle_out) {
    *handle_out = existing;
  }
  return STATUS_SUCCESS;
}

void NTAPI CiUnregisterSigningInformation(PVOID handle)
{
  if (!handle) {
    return;
  }
  CI_RUNTIME_SIGNER *to_free = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_signer_lock, &irql);
  for (CI_RUNTIME_SIGNER **pp = &g_runtime_signers; *pp; pp = &(*pp)->Next) {
    if (*pp == handle) {
      if (--(*pp)->RefCount == 0u) {
        to_free = *pp;
        *pp = to_free->Next;
      }
      break;
    }
  }
  KeReleaseSpinLock(&g_signer_lock, irql);
  if (to_free) {
    ExFreePoolWithTag(to_free, CI_SIGNER_TAG);
  }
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
