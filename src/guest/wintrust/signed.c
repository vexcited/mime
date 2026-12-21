#include "trust_private.h"
#include <crypto/crypto.h>

static constexpr BYTE oid_signed[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,7,2};
static constexpr BYTE oid_indirect[] = {0x2b,6,1,4,1,0x82,0x37,2,1,4};
static constexpr BYTE oid_pe[] = {0x2b,6,1,4,1,0x82,0x37,2,1,15};
static constexpr BYTE oid_cab[] = {0x2b,6,1,4,1,0x82,0x37,2,1,25};
static constexpr BYTE oid_cab_enhanced[] = {0x2b,6,1,4,1,0x82,0x37,2,1,28};
static constexpr BYTE oid_sip_info[] = {0x2b,6,1,4,1,0x82,0x37,2,1,30};
/* the content type of a catalog's signed data, and the class of its member data. */
static constexpr BYTE oid_cat_indirect[] = {0x2b,6,1,4,1,0x82,0x37,0x0a,1};
static constexpr BYTE oid_catalog[] = {0x2b,6,1,4,1,0x82,0x37,0x0c,1,1};
static constexpr BYTE oid_counter[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,9,6};
static constexpr BYTE oid_token[] = {0x2b,6,1,4,1,0x82,0x37,3,3,1};
static constexpr BYTE oid_token_info[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,9,0x10,1,4};
static constexpr BYTE oid_time[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,9,5};
static constexpr BYTE oid_rsa_sha1[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,1,5};
static constexpr BYTE oid_rsa_sha256[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,1,11};
static constexpr BYTE oid_rsa_sha384[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,1,12};
static constexpr BYTE oid_rsa_sha512[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,1,13};
static constexpr BYTE oid_sha256[] = {0x60,0x86,0x48,1,0x65,3,4,2,1};
static constexpr BYTE oid_sha384[] = {0x60,0x86,0x48,1,0x65,3,4,2,2};
static constexpr BYTE oid_sha512[] = {0x60,0x86,0x48,1,0x65,3,4,2,3};
static constexpr BYTE oid_sha1[] = {0x2b,0x0e,3,2,0x1a};
static constexpr BYTE oid_rsa[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,1,1};
static constexpr BYTE oid_type[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,9,3};
static constexpr BYTE oid_digest[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,1,9,4};
static constexpr BYTE oid_nested[] = {
  0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 4, 1
};
static constexpr BYTE oid_ec_pubkey[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 2, 1};
static constexpr BYTE oid_ecdsa_sha1[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 1};
static constexpr BYTE oid_ecdsa_sha256[] = {
  0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3, 2
};
static constexpr BYTE oid_ecdsa_sha384[] = {
  0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3, 3
};
static constexpr BYTE oid_ecdsa_sha512[] = {
  0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3, 4
};

#define WSS_VERIFY_SPECIFIC 0x00000001u
#define WSS_GET_SECONDARY_SIG_COUNT 0x00000002u

typedef struct WT_SIGNATURE_SETTINGS {
  DWORD cbStruct;
  DWORD dwIndex;
  DWORD dwFlags;
  DWORD cSecondarySigs;
  DWORD dwVerifiedSigIndex;
  PVOID pCryptoPolicy;
} WT_SIGNATURE_SETTINGS;

typedef struct WT_VERIFY_META {
  BOOL HasSignedData;
  DWORD SecondarySigs;
  DWORD VerifiedSigIndex;
  BOOL HasTimestamp;
  FILETIME VerifyTime;
  PCMSG_SIGNER_INFO SignerInfo;
  BOOL HasCounterSigner;
  FILETIME CounterTime;
  PCCERT_CHAIN_CONTEXT CounterChain;
  PCMSG_SIGNER_INFO CounterSignerInfo;
} WT_VERIFY_META;

static SRWLOCK g_meta_lock = SRWLOCK_INIT;
static struct {
  DWORD Tid;
  WT_VERIFY_META *Meta;
} g_meta_slots[64];

void WtPushVerifyMeta(WT_VERIFY_META *meta)
{
  memset(meta, 0, sizeof(*meta));
  DWORD tid = GetCurrentThreadId();
  AcquireSRWLockExclusive(&g_meta_lock);
  for (DWORD i = 0; i < RTL_NUMBER_OF(g_meta_slots); i++) {
    if (!g_meta_slots[i].Tid) {
      g_meta_slots[i].Tid = tid;
      g_meta_slots[i].Meta = meta;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_meta_lock);
}

void WtPopVerifyMeta(WT_VERIFY_META *meta)
{
  DWORD tid = GetCurrentThreadId();
  AcquireSRWLockExclusive(&g_meta_lock);
  for (DWORD i = RTL_NUMBER_OF(g_meta_slots); i > 0; i--) {
    if (g_meta_slots[i - 1].Tid == tid && g_meta_slots[i - 1].Meta == meta) {
      g_meta_slots[i - 1].Tid = 0;
      g_meta_slots[i - 1].Meta = nullptr;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_meta_lock);
}

void WtFreeVerifyMeta(WT_VERIFY_META *meta)
{
  if (!meta) {
    return;
  }
  if (meta->SignerInfo) {
    LocalFree(meta->SignerInfo);
    meta->SignerInfo = nullptr;
  }
  if (meta->CounterSignerInfo) {
    LocalFree(meta->CounterSignerInfo);
    meta->CounterSignerInfo = nullptr;
  }
  if (meta->CounterChain) {
    CertFreeCertificateChain(meta->CounterChain);
    meta->CounterChain = nullptr;
  }
}

static WT_VERIFY_META *current_meta(void)
{
  DWORD tid = GetCurrentThreadId();
  WT_VERIFY_META *found = nullptr;
  AcquireSRWLockShared(&g_meta_lock);
  for (DWORD i = RTL_NUMBER_OF(g_meta_slots); i > 0; i--) {
    if (g_meta_slots[i - 1].Tid == tid) {
      found = g_meta_slots[i - 1].Meta;
      break;
    }
  }
  ReleaseSRWLockShared(&g_meta_lock);
  return found;
}

BOOL WtTake(WT_BYTES *input, BYTE tag, WT_DER *item)
{
    if (input->size < 2 || input->data[0] != tag)
        return FALSE;
    DWORD header = 2, size = input->data[1];
    if (size & 0x80) {
        DWORD n = size & 0x7f;
        if (!n || n > 4 || n > input->size - 2 || !input->data[2])
            return FALSE;
        size = 0;
        for (DWORD i = 0; i < n; i++)
            size = (size << 8) | input->data[2 + i];
        if (size < 128)
            return FALSE;
        header += n;
    }
    if (size > input->size - header)
        return FALSE;
    *item = (WT_DER){{input->data, header + size}, {input->data + header, size}, tag};
    input->data += header + size;
    input->size -= header + size;
    return TRUE;
}

BOOL WtOid(WT_DER item, const BYTE *value, DWORD size)
{
    return item.tag == 6 && item.value.size == size && !memcmp(item.value.data, value, size);
}

static BOOL take_oid(WT_BYTES *input, const BYTE *value, DWORD size)
{
    WT_DER oid;
    return WtTake(input, 6, &oid) && WtOid(oid, value, size);
}

/* takes an object identifier that is one of two, which one were the first that matches. the input only moves for a match. */
static BOOL take_oid_pair(WT_BYTES *input, const BYTE *first, DWORD first_size, const BYTE *second, DWORD second_size)
{
    WT_BYTES probe = *input;
    WT_DER oid;
    if (WtTake(&probe, 6, &oid) && WtOid(oid, first, first_size)) {
        *input = probe;
        return TRUE;
    }
    return take_oid(input, second, second_size);
}

static ALG_ID algorithm(WT_DER sequence)
{
    WT_BYTES input = sequence.value;
    WT_DER oid, null;
    if (!WtTake(&input, 6, &oid) || (input.size && (!WtTake(&input, 5, &null) || null.value.size)) || input.size)
        return 0;
    if (WtOid(oid, oid_sha256, sizeof(oid_sha256)))
        return CALG_SHA_256;
    if (WtOid(oid, oid_sha384, sizeof(oid_sha384)))
        return CALG_SHA_384;
    if (WtOid(oid, oid_sha512, sizeof(oid_sha512)))
        return CALG_SHA_512;
    if (WtOid(oid, oid_sha1, sizeof(oid_sha1)))
        return CALG_SHA1;
    return 0;
}

static BOOL hash_matches(ALG_ID alg, WT_BYTES data, WT_BYTES expected)
{
    BYTE hash[64];
    DWORD length = sizeof(hash);
    return CryptHashCertificate(0, alg, 0, data.data, data.size, hash, &length) &&
           length == expected.size && !memcmp(hash, expected.data, length);
}

/* the digest of the image is taken over views of the file, so that a file larger than the address space is no problem. */
#define VIEW_SIZE 0x1000000

static const MimeHashAlg *crypto_hash(ALG_ID alg)
{
    switch (alg) {
    case CALG_MD5:
        return &mime_md5;
    case CALG_SHA1:
        return &mime_sha1;
    case CALG_SHA_256:
        return &mime_sha256;
    case CALG_SHA_384:
        return &mime_sha384;
    case CALG_SHA_512:
        return &mime_sha512;
    }
    return nullptr;
}

static BOOL hash_range(const MimeHashAlg *alg, MimeHashCtx *ctx, HANDLE mapping, DWORD start, DWORD end)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    while (start < end) {
        DWORD base = start & ~(info.dwAllocationGranularity - 1);
        DWORD stop = end - base > VIEW_SIZE ? base + VIEW_SIZE : end;
        const BYTE *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, base, stop - base);
        if (!view)
            return FALSE;
        alg->update(ctx, view + (start - base), stop - start);
        UnmapViewOfFile(view);
        start = stop;
    }
    return TRUE;
}

/*
 * the file without the checksum, the certificate directory entry and the certificates. a file with no certificates
 * that does not end on eight bytes is hashed with the zeros that would bring it there, as the signature it gets later
 * starts on such a boundary.
 */
DWORD WtImageDigest(ALG_ID id, const WT_SUBJECT *subject, BYTE hash[64])
{
    static const BYTE zeros[8];
    const MimeHashAlg *alg = crypto_hash(id);
    if (!alg)
        return 0;
    MimeHashCtx ctx;
    alg->init(&ctx);
    if (!hash_range(alg, &ctx, subject->mapping, 0, subject->checksum) ||
        !hash_range(alg, &ctx, subject->mapping, subject->checksum + 4, subject->directory) ||
        !hash_range(alg, &ctx, subject->mapping, subject->directory + 8, subject->certificate))
        return 0;
    if (subject->certificate == subject->size && (subject->size & 7))
        alg->update(&ctx, zeros, 8 - (subject->size & 7));
    alg->final(&ctx, hash);
    return (DWORD)alg->digest_size;
}

static BOOL image_digest_matches(ALG_ID id, const WT_SUBJECT *subject, WT_BYTES expected)
{
    BYTE hash[64];
    DWORD size = WtImageDigest(id, subject, hash);
    return size && size == expected.size && !memcmp(hash, expected.data, size);
}

static LONG file_digest(WT_DER content, const WT_SUBJECT *subject)
{
    WT_BYTES input = content.value;
    WT_DER data, digest, alg, hash;
    if (subject->catalog) {
        /*
         * a catalog's content is not the two elements of a file signed by its publisher: the member class and the tag
         * of the member come first, then the time and the id of the list, then the hashes of the members. the list is
         * what the signature covers, and the signer checks that digest.
         */
        WT_DER type, tag;
        if (!WtTake(&input, 0x30, &data) || !WtTake(&data.value, 6, &type) ||
            !WtOid(type, oid_catalog, sizeof(oid_catalog)) || !WtTake(&input, 4, &tag))
            return TRUST_E_SUBJECT_FORM_UNKNOWN;
        return 0;
    }
    if (!WtTake(&input, 0x30, &data) || !WtTake(&input, 0x30, &digest) || input.size)
        return TRUST_E_SUBJECT_FORM_UNKNOWN;
    BOOL cabinet = subject->digest_input != nullptr;
    if (subject->p7x) {
        /* what is signed is the digest header of the package, which starts with its marker. */
        WT_BYTES header = data.value;
        WT_DER type;
        if (!WtTake(&header, 6, &type) || !WtOid(type, oid_sip_info, sizeof(oid_sip_info)))
            return TRUST_E_SUBJECT_FORM_UNKNOWN;
        if (!WtTake(&digest.value, 0x30, &alg) || !WtTake(&digest.value, 4, &hash) || digest.value.size)
            return TRUST_E_SUBJECT_FORM_UNKNOWN;
        if (hash.value.size < 4 || memcmp(hash.value.data, "APPX", 4))
            return TRUST_E_SUBJECT_FORM_UNKNOWN;
        return algorithm(alg) ? 0 : NTE_BAD_ALGID;
    }
    /* the second cabinet content format includes additional digests in its link; these are not checked. */
    WT_BYTES probe = data.value;
    if (subject->installer ? !take_oid(&probe, oid_sip_info, sizeof(oid_sip_info))
        : cabinet ? !take_oid(&probe, oid_cab, sizeof(oid_cab)) &&
                      !(probe = data.value, take_oid(&probe, oid_cab_enhanced, sizeof(oid_cab_enhanced)))
                : !take_oid(&data.value, oid_pe, sizeof(oid_pe)))
        return TRUST_E_SUBJECT_FORM_UNKNOWN;
    if (!WtTake(&digest.value, 0x30, &alg) || !WtTake(&digest.value, 4, &hash) || digest.value.size)
        return TRUST_E_SUBJECT_FORM_UNKNOWN;
    ALG_ID id = algorithm(alg);
    if (!id)
        return NTE_BAD_ALGID;
    if (cabinet)
        return hash_matches(id, (WT_BYTES){subject->digest_input, subject->digest_size}, hash.value) ? 0 :
               TRUST_E_BAD_DIGEST;
    return image_digest_matches(id, subject, hash.value) ? 0 : TRUST_E_BAD_DIGEST;
}

static DWORD header(BYTE *out, BYTE tag, DWORD length)
{
    out[0] = tag;
    if (length < 128) {
        out[1] = (BYTE)length;
        return 2;
    }
    DWORD n = 1;
    while (n < 4 && (length >> (n * 8)))
        n++;
    out[1] = (BYTE)(0x80 | n);
    for (DWORD i = 0; i < n; i++)
        out[2 + i] = (BYTE)(length >> (8 * (n - 1 - i)));
    return 2 + n;
}

static LONG verify_ecdsa_signature(
  WT_DER attributes, WT_DER encrypted, ALG_ID alg, PCCERT_CONTEXT cert)
{
  typedef LONG (WINAPI *PFN_BCRYPT_GET_PROPERTY)(
    PVOID, LPCWSTR, PUCHAR, ULONG, ULONG *, ULONG);
  typedef LONG (WINAPI *PFN_BCRYPT_VERIFY_SIGNATURE)(
    PVOID, PVOID, PUCHAR, ULONG, PUCHAR, ULONG, ULONG);
  typedef LONG (WINAPI *PFN_BCRYPT_DESTROY_KEY)(PVOID);

  const MimeHashAlg *hash_alg = crypto_hash(alg);
  if (!hash_alg || !attributes.encoded.size ||
      attributes.encoded.size > 65536 ||
      !encrypted.value.size || encrypted.value.size > 1024) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }

  HMODULE bcrypt = LoadLibraryW(L"bcrypt.dll");
  if (!bcrypt) {
    return TRUST_E_CERT_SIGNATURE;
  }
  PFN_BCRYPT_GET_PROPERTY get_prop =
    (PFN_BCRYPT_GET_PROPERTY)(void *)GetProcAddress(
      bcrypt, "BCryptGetProperty");
  PFN_BCRYPT_VERIFY_SIGNATURE verify_sig =
    (PFN_BCRYPT_VERIFY_SIGNATURE)(void *)GetProcAddress(
      bcrypt, "BCryptVerifySignature");
  PFN_BCRYPT_DESTROY_KEY destroy_key =
    (PFN_BCRYPT_DESTROY_KEY)(void *)GetProcAddress(
      bcrypt, "BCryptDestroyKey");
  if (!get_prop || !verify_sig || !destroy_key) {
    return TRUST_E_CERT_SIGNATURE;
  }

  BYTE *attrs_buf = LocalAlloc(LMEM_FIXED, attributes.encoded.size);
  if (!attrs_buf) {
    return E_OUTOFMEMORY;
  }
  memcpy(attrs_buf, attributes.encoded.data, attributes.encoded.size);
  attrs_buf[0] = 0x31;

  BYTE digest[64];
  MimeHashCtx ctx;
  hash_alg->init(&ctx);
  hash_alg->update(&ctx, attrs_buf, attributes.encoded.size);
  hash_alg->final(&ctx, digest);
  LocalFree(attrs_buf);

  PVOID key = nullptr;
  if (!CryptImportPublicKeyInfoEx2(
        X509_ASN_ENCODING, &cert->pCertInfo->SubjectPublicKeyInfo,
        0, nullptr, &key) || !key) {
    return TRUST_E_CERT_SIGNATURE;
  }

  ULONG bits = 0, cb = 0;
  LONG result = TRUST_E_CERT_SIGNATURE;
  if (get_prop(key, L"KeyLength", (PUCHAR)&bits, sizeof(bits), &cb, 0) == 0 &&
      bits >= 128 && bits <= 1024) {
    DWORD coord = (bits + 7u) / 8u;
    WT_BYTES sig_in = encrypted.value;
    WT_DER seq, r, s;
    if (WtTake(&sig_in, 0x30, &seq) && !sig_in.size &&
        WtTake(&seq.value, 2, &r) && WtTake(&seq.value, 2, &s) &&
        !seq.value.size) {
      while (r.value.size > 1 && !r.value.data[0]) {
        r.value.data++;
        r.value.size--;
      }
      while (s.value.size > 1 && !s.value.data[0]) {
        s.value.data++;
        s.value.size--;
      }
      if (r.value.size <= coord && s.value.size <= coord && coord <= 128) {
        BYTE raw[256] = {};
        memcpy(raw + (coord - r.value.size), r.value.data, r.value.size);
        memcpy(raw + coord + (coord - s.value.size),
               s.value.data, s.value.size);
        if (verify_sig(
              key, nullptr, digest, (ULONG)hash_alg->digest_size,
              raw, coord * 2u, 0) == 0) {
          result = 0;
        }
      }
    }
  }

  destroy_key(key);
  return result;
}

static LONG signature(
  WT_DER attributes, WT_DER encrypted, ALG_ID alg, BOOL is_ecdsa,
  PCCERT_CONTEXT cert)
{
  if (is_ecdsa) {
    return verify_ecdsa_signature(attributes, encrypted, alg, cert);
  }
  BYTE identifier[] = {
    0x30, 0x0d, 6, 9, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 11, 5, 0
  };
  if (alg == CALG_SHA1) {
    identifier[12] = 5;
  }
  else if (alg == CALG_SHA_384) {
    identifier[12] = 12;
  }
  else if (alg == CALG_SHA_512) {
    identifier[12] = 13;
  }
  if (encrypted.value.size > 8192 || attributes.encoded.size > 65536) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }
  BYTE *blob = LocalAlloc(
    LMEM_FIXED, attributes.encoded.size + encrypted.value.size + 64);
  if (!blob) {
    return E_OUTOFMEMORY;
  }
  BYTE temporary[6];
  DWORD bit_header = header(temporary, 3, encrypted.value.size + 1);
  DWORD content_size = attributes.encoded.size + sizeof(identifier) +
    bit_header + 1 + encrypted.value.size;
  DWORD at = header(blob, 0x30, content_size);
  memcpy(blob + at, attributes.encoded.data, attributes.encoded.size);
  blob[at] = 0x31;
  at += attributes.encoded.size;
  memcpy(blob + at, identifier, sizeof(identifier));
  at += sizeof(identifier);
  memcpy(blob + at, temporary, bit_header);
  at += bit_header;
  blob[at++] = 0;
  memcpy(blob + at, encrypted.value.data, encrypted.value.size);
  at += encrypted.value.size;
  BOOL ok = CryptVerifyCertificateSignature(
    0, X509_ASN_ENCODING, blob, at, &cert->pCertInfo->SubjectPublicKeyInfo);
  LONG error = ok ? 0 : TRUST_E_CERT_SIGNATURE;
  LocalFree(blob);
  return error;
}

static PCCERT_CONTEXT find_cert_ski(HCERTSTORE store, WT_BYTES ski)
{
  PCCERT_CONTEXT cert = nullptr;
  while ((cert = CertEnumCertificatesInStore(store, cert))) {
    PCERT_EXTENSION ext = CertFindExtension(
      szOID_SUBJECT_KEY_IDENTIFIER, cert->pCertInfo->cExtension,
      cert->pCertInfo->rgExtension);
    if (!ext) {
      continue;
    }
    WT_BYTES ext_in = {ext->Value.pbData, ext->Value.cbData};
    WT_DER oct;
    if (WtTake(&ext_in, 4, &oct) && oct.value.size == ski.size &&
        !memcmp(oct.value.data, ski.data, ski.size)) {
      return cert;
    }
  }
  return nullptr;
}

/* finds the certificate by issuer and serial number, encoded big-endian without leading zeros. */
static PCCERT_CONTEXT find_cert(HCERTSTORE store, WT_DER issuer, WT_DER serial)
{
    CERT_NAME_BLOB name = {issuer.encoded.size, (BYTE *)issuer.encoded.data};
    while (serial.value.size > 1 && !serial.value.data[0]) {
        serial.value.data++;
        serial.value.size--;
    }
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(store, cert))) {
        CRYPT_INTEGER_BLOB number = cert->pCertInfo->SerialNumber;
        while (number.cbData > 1 && !number.pbData[number.cbData - 1])
            number.cbData--;
        if (number.cbData != serial.value.size ||
            !CertCompareCertificateName(X509_ASN_ENCODING, &name, &cert->pCertInfo->Issuer))
            continue;
        DWORD i;
        for (i = 0; i < number.cbData; i++)
            if (number.pbData[i] != serial.value.data[number.cbData - 1 - i])
                break;
        if (i == number.cbData)
            return cert;
    }
    return nullptr;
}

static BOOL rsa_algorithm(WT_DER sequence, ALG_ID alg)
{
  WT_BYTES input = sequence.value;
  WT_DER oid, null;
  if (!WtTake(&input, 6, &oid) ||
      (input.size && (!WtTake(&input, 5, &null) || null.value.size)) ||
      input.size) {
    return FALSE;
  }
  return WtOid(oid, oid_rsa, sizeof(oid_rsa)) ||
         (alg == CALG_SHA1 && WtOid(oid, oid_rsa_sha1, sizeof(oid_rsa_sha1))) ||
         (alg == CALG_SHA_256 &&
          WtOid(oid, oid_rsa_sha256, sizeof(oid_rsa_sha256))) ||
         (alg == CALG_SHA_384 &&
          WtOid(oid, oid_rsa_sha384, sizeof(oid_rsa_sha384))) ||
         (alg == CALG_SHA_512 &&
          WtOid(oid, oid_rsa_sha512, sizeof(oid_rsa_sha512)));
}

static BOOL ecdsa_algorithm(WT_DER sequence, ALG_ID alg)
{
  WT_BYTES input = sequence.value;
  WT_DER oid, null;
  if (!WtTake(&input, 6, &oid) ||
      (input.size && (!WtTake(&input, 5, &null) || null.value.size)) ||
      input.size) {
    return FALSE;
  }
  return WtOid(oid, oid_ec_pubkey, sizeof(oid_ec_pubkey)) ||
         (alg == CALG_SHA1 &&
          WtOid(oid, oid_ecdsa_sha1, sizeof(oid_ecdsa_sha1))) ||
         (alg == CALG_SHA_256 &&
          WtOid(oid, oid_ecdsa_sha256, sizeof(oid_ecdsa_sha256))) ||
         (alg == CALG_SHA_384 &&
          WtOid(oid, oid_ecdsa_sha384, sizeof(oid_ecdsa_sha384))) ||
         (alg == CALG_SHA_512 &&
          WtOid(oid, oid_ecdsa_sha512, sizeof(oid_ecdsa_sha512)));
}

static BOOL take_signer_id(
  WT_BYTES *input, BYTE ver, BOOL *is_ski, WT_DER *issuer, WT_DER *serial,
  WT_DER *ski)
{
  *is_ski = FALSE;
  if (ver == 3 && WtTake(input, 0x80, ski)) {
    if (!ski->value.size) {
      return FALSE;
    }
    *is_ski = TRUE;
    return TRUE;
  }
  WT_DER sid;
  if (!WtTake(input, 0x30, &sid) || !WtTake(&sid.value, 0x30, issuer) ||
      !WtTake(&sid.value, 2, serial) || sid.value.size || !serial->value.size) {
    return FALSE;
  }
  return TRUE;
}

static DWORD format_oid(WT_BYTES oid, char *out, DWORD cap)
{
  if (!oid.size || cap < 4) {
    if (cap) {
      out[0] = 0;
    }
    return 0;
  }
  DWORD first = oid.data[0] / 40u;
  if (first > 2u) {
    first = 2u;
  }
  DWORD second = oid.data[0] - first * 40u;
  int n = _snprintf(out, cap, "%lu.%lu", first, second);
  if (n < 0 || (DWORD)n >= cap) {
    out[cap - 1] = 0;
    return cap - 1;
  }
  DWORD pos = (DWORD)n;
  DWORD i = 1;
  while (i < oid.size && pos + 2 < cap) {
    ULONG val = 0;
    for (;;) {
      BYTE b = oid.data[i++];
      val = (val << 7) | (b & 0x7fu);
      if (!(b & 0x80u) || i >= oid.size) {
        break;
      }
    }
    n = _snprintf(out + pos, cap - pos, ".%lu", val);
    if (n < 0 || pos + (DWORD)n >= cap) {
      out[cap - 1] = 0;
      return cap - 1;
    }
    pos += (DWORD)n;
  }
  return pos;
}

static DWORD oid_from_alg_seq(WT_DER seq, char *out, DWORD cap)
{
  WT_BYTES in = seq.value;
  WT_DER oid;
  if (!WtTake(&in, 6, &oid)) {
    if (cap) {
      out[0] = 0;
    }
    return 0;
  }
  return format_oid(oid.value, out, cap);
}

static SIZE_T align_ptr_size(SIZE_T n)
{
  return (n + sizeof(void *) - 1u) & ~(sizeof(void *) - 1u);
}

static void measure_attrs(
  WT_DER attrs, DWORD *count_out, DWORD *vals_out, SIZE_T *bytes_out)
{
  DWORD count = 0, vals = 0;
  SIZE_T bytes = 0;
  WT_BYTES list = attrs.value;
  while (list.size) {
    WT_DER item, oid, set;
    if (!WtTake(&list, 0x30, &item) || !WtTake(&item.value, 6, &oid) ||
        !WtTake(&item.value, 0x31, &set) || item.value.size) {
      break;
    }
    char oid_str[96];
    DWORD olen = format_oid(oid.value, oid_str, sizeof(oid_str));
    count++;
    bytes += align_ptr_size(olen + 1u);
    WT_BYTES vlist = set.value;
    while (vlist.size) {
      WT_DER v;
      if (!WtTake(&vlist, vlist.data[0], &v)) {
        break;
      }
      vals++;
      bytes += align_ptr_size(v.encoded.size);
    }
  }
  *count_out = count;
  *vals_out = vals;
  *bytes_out = bytes;
}

static void write_attrs(
  WT_DER attrs, PCRYPT_ATTRIBUTES dst, BYTE **cursor,
  DWORD max_attr, DWORD max_vals)
{
  if (!max_attr) {
    dst->cAttr = 0;
    dst->rgAttr = nullptr;
    return;
  }
  PCRYPT_ATTRIBUTE rg = (PCRYPT_ATTRIBUTE)*cursor;
  *cursor += align_ptr_size(max_attr * sizeof(CRYPT_ATTRIBUTE));
  PCRYPT_ATTR_BLOB vpool = max_vals ? (PCRYPT_ATTR_BLOB)*cursor : nullptr;
  *cursor += align_ptr_size(max_vals * sizeof(CRYPT_ATTR_BLOB));

  DWORD ci = 0, vi = 0;
  WT_BYTES list = attrs.value;
  while (list.size && ci < max_attr) {
    WT_DER item, oid, set;
    if (!WtTake(&list, 0x30, &item) || !WtTake(&item.value, 6, &oid) ||
        !WtTake(&item.value, 0x31, &set) || item.value.size) {
      break;
    }
    char oid_str[96];
    DWORD olen = format_oid(oid.value, oid_str, sizeof(oid_str));
    char *oid_dst = (char *)*cursor;
    memcpy(oid_dst, oid_str, olen + 1u);
    *cursor += align_ptr_size(olen + 1u);

    rg[ci].pszObjId = oid_dst;
    rg[ci].rgValue = vpool ? &vpool[vi] : nullptr;
    rg[ci].cValue = 0;
    WT_BYTES vlist = set.value;
    while (vlist.size && vi < max_vals) {
      WT_DER v;
      if (!WtTake(&vlist, vlist.data[0], &v)) {
        break;
      }
      BYTE *vdst = *cursor;
      memcpy(vdst, v.encoded.data, v.encoded.size);
      *cursor += align_ptr_size(v.encoded.size);
      vpool[vi].cbData = v.encoded.size;
      vpool[vi].pbData = vdst;
      vi++;
      rg[ci].cValue++;
    }
    ci++;
  }
  dst->cAttr = ci;
  dst->rgAttr = rg;
}

static PCMSG_SIGNER_INFO build_signer_info(
  DWORD version, BOOL is_ski, WT_DER issuer, WT_DER serial,
  PCCERT_CONTEXT cert, WT_DER digest_alg, WT_DER sign_alg,
  WT_DER encrypted, WT_DER auth_attrs, WT_DER unauth_attrs)
{
  const BYTE *issuer_data = nullptr;
  DWORD issuer_size = 0;
  if (!is_ski && issuer.encoded.size) {
    issuer_data = issuer.encoded.data;
    issuer_size = issuer.encoded.size;
  }
  else if (cert && cert->pCertInfo) {
    issuer_data = cert->pCertInfo->Issuer.pbData;
    issuer_size = cert->pCertInfo->Issuer.cbData;
  }

  BOOL serial_le = FALSE;
  const BYTE *serial_data = nullptr;
  DWORD serial_size = 0;
  if (!is_ski && serial.value.size) {
    serial_data = serial.value.data;
    serial_size = serial.value.size;
    while (serial_size > 1 && !serial_data[0]) {
      serial_data++;
      serial_size--;
    }
  }
  else if (cert && cert->pCertInfo) {
    serial_data = cert->pCertInfo->SerialNumber.pbData;
    serial_size = cert->pCertInfo->SerialNumber.cbData;
    serial_le = TRUE;
  }

  char hash_oid[96], enc_oid[96];
  DWORD hash_oid_len = oid_from_alg_seq(digest_alg, hash_oid, sizeof(hash_oid));
  DWORD enc_oid_len = oid_from_alg_seq(sign_alg, enc_oid, sizeof(enc_oid));

  DWORD auth_c = 0, auth_v = 0, unauth_c = 0, unauth_v = 0;
  SIZE_T auth_bytes = 0, unauth_bytes = 0;
  measure_attrs(auth_attrs, &auth_c, &auth_v, &auth_bytes);
  measure_attrs(unauth_attrs, &unauth_c, &unauth_v, &unauth_bytes);

  SIZE_T total = align_ptr_size(sizeof(CMSG_SIGNER_INFO));
  total += align_ptr_size(issuer_size);
  total += align_ptr_size(serial_size);
  total += align_ptr_size(hash_oid_len + 1u);
  total += align_ptr_size(enc_oid_len + 1u);
  total += align_ptr_size(encrypted.value.size);
  total += align_ptr_size(auth_c * sizeof(CRYPT_ATTRIBUTE));
  total += align_ptr_size(auth_v * sizeof(CRYPT_ATTR_BLOB));
  total += auth_bytes;
  total += align_ptr_size(unauth_c * sizeof(CRYPT_ATTRIBUTE));
  total += align_ptr_size(unauth_v * sizeof(CRYPT_ATTR_BLOB));
  total += unauth_bytes;

  BYTE *buf = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, total);
  if (!buf) {
    return nullptr;
  }
  PCMSG_SIGNER_INFO info = (PCMSG_SIGNER_INFO)buf;
  BYTE *cur = buf + align_ptr_size(sizeof(CMSG_SIGNER_INFO));

  info->dwVersion = version;
  if (issuer_size && issuer_data) {
    memcpy(cur, issuer_data, issuer_size);
    info->Issuer.cbData = issuer_size;
    info->Issuer.pbData = cur;
    cur += align_ptr_size(issuer_size);
  }
  if (serial_size && serial_data) {
    if (serial_le) {
      memcpy(cur, serial_data, serial_size);
    }
    else {
      for (DWORD i = 0; i < serial_size; i++) {
        cur[i] = serial_data[serial_size - 1u - i];
      }
    }
    info->SerialNumber.cbData = serial_size;
    info->SerialNumber.pbData = cur;
    cur += align_ptr_size(serial_size);
  }
  memcpy(cur, hash_oid, hash_oid_len + 1u);
  info->HashAlgorithm.pszObjId = (LPSTR)cur;
  cur += align_ptr_size(hash_oid_len + 1u);

  memcpy(cur, enc_oid, enc_oid_len + 1u);
  info->HashEncryptionAlgorithm.pszObjId = (LPSTR)cur;
  cur += align_ptr_size(enc_oid_len + 1u);

  if (encrypted.value.size) {
    memcpy(cur, encrypted.value.data, encrypted.value.size);
    info->EncryptedHash.cbData = encrypted.value.size;
    info->EncryptedHash.pbData = cur;
    cur += align_ptr_size(encrypted.value.size);
  }

  write_attrs(auth_attrs, &info->AuthAttrs, &cur, auth_c, auth_v);
  write_attrs(unauth_attrs, &info->UnauthAttrs, &cur, unauth_c, unauth_v);
  return info;
}

static BOOL two_digits(const BYTE *text, DWORD *value)
{
    if (text[0] < '0' || text[0] > '9' || text[1] < '0' || text[1] > '9')
        return FALSE;
    *value = (text[0] - '0') * 10 + (text[1] - '0');
    return TRUE;
}

/* converts UTCTime or GeneralizedTime ending in Z to file time. */
static BOOL asn_time(WT_DER time, FILETIME *out)
{
    const BYTE *t = time.value.data;
    DWORD v[5], size = time.value.size;
    SYSTEMTIME st = {};
    /* time stamp services give GeneralizedTime with a fraction of a second, which is dropped. */
    if (time.tag == 0x18 && size > 16 && t[14] == '.' && t[size - 1] == 'Z') {
        for (DWORD i = 15; i < size - 1; i++)
            if (t[i] < '0' || t[i] > '9')
                return FALSE;
        BYTE whole[15];
        memcpy(whole, t, 14);
        whole[14] = 'Z';
        time.value = (WT_BYTES){whole, 15};
        return asn_time(time, out);
    }
    if (time.tag == 0x17 && (size == 13 || size == 11)) {
        DWORD year;
        if (!two_digits(t, &year))
            return FALSE;
        st.wYear = (WORD)(year >= 50 ? 1900 + year : 2000 + year);
        t += 2;
        size -= 2;
    } else if (time.tag == 0x18 && (size == 15 || size == 13)) {
        DWORD high, low;
        if (!two_digits(t, &high) || !two_digits(t + 2, &low))
            return FALSE;
        st.wYear = (WORD)(high * 100 + low);
        t += 4;
        size -= 4;
    } else
        return FALSE;
    /* month, day, hour and minute, then the seconds when there are some, then the Z. */
    DWORD count = size == 11 ? 5 : 4;
    if (size != (count == 5 ? 11 : 9) || t[size - 1] != 'Z')
        return FALSE;
    for (DWORD i = 0; i < count; i++)
        if (!two_digits(t + i * 2, &v[i]))
            return FALSE;
    st.wMonth = (WORD)v[0];
    st.wDay = (WORD)v[1];
    st.wHour = (WORD)v[2];
    st.wMinute = (WORD)v[3];
    st.wSecond = count == 5 ? (WORD)v[4] : 0;
    return SystemTimeToFileTime(&st, out);
}

static BOOL stamp_signer(
  WT_DER info, WT_BYTES digested, HCERTSTORE store, FILETIME *when,
  BOOL signed_time, PCCERT_CHAIN_CONTEXT *counter_chain,
  PCMSG_SIGNER_INFO *counter_info)
{
  WT_BYTES input = info.value;
  WT_DER version, issuer = {}, serial = {}, ski = {};
  WT_DER digest_alg, signed_attrs, sign_alg, encrypted, unsigned_attrs = {};
  BOOL is_ski = FALSE;
  if (!WtTake(&input, 2, &version) || version.value.size != 1 ||
      (version.value.data[0] != 1 && version.value.data[0] != 3) ||
      !take_signer_id(
        &input, version.value.data[0], &is_ski, &issuer, &serial, &ski) ||
      !WtTake(&input, 0x30, &digest_alg) ||
      !WtTake(&input, 0xa0, &signed_attrs) ||
      !WtTake(&input, 0x30, &sign_alg) || !WtTake(&input, 4, &encrypted) ||
      (input.size && !WtTake(&input, 0xa1, &unsigned_attrs)) || input.size) {
    return FALSE;
  }
  ALG_ID alg = algorithm(digest_alg);
  BOOL is_ecdsa = alg ? ecdsa_algorithm(sign_alg, alg) : FALSE;
  if (!alg || (!is_ecdsa && !rsa_algorithm(sign_alg, alg))) {
    return FALSE;
  }
  BOOL have_time = !signed_time, have_digest = FALSE;
  WT_BYTES list = signed_attrs.value;
  while (list.size) {
    WT_DER item, item_oid, item_values, value;
    if (!WtTake(&list, 0x30, &item) || !WtTake(&item.value, 6, &item_oid) ||
        !WtTake(&item.value, 0x31, &item_values) || item.value.size) {
      return FALSE;
    }
    if (signed_time && WtOid(item_oid, oid_time, sizeof(oid_time))) {
      if (have_time ||
          (!WtTake(&item_values.value, 0x17, &value) &&
           !WtTake(&item_values.value, 0x18, &value)) ||
          item_values.value.size || !asn_time(value, when)) {
        return FALSE;
      }
      have_time = TRUE;
    }
    else if (WtOid(item_oid, oid_digest, sizeof(oid_digest))) {
      if (have_digest || !WtTake(&item_values.value, 4, &value) ||
          item_values.value.size || !hash_matches(alg, digested, value.value)) {
        return FALSE;
      }
      have_digest = TRUE;
    }
  }
  if (!have_time || !have_digest) {
    return FALSE;
  }
  PCCERT_CONTEXT cert = is_ski
    ? find_cert_ski(store, ski.value)
    : find_cert(store, issuer, serial);
  if (!cert) {
    return FALSE;
  }
  BOOL ok = signature(signed_attrs, encrypted, alg, is_ecdsa, cert) == 0;
  if (ok) {
    CERT_CHAIN_PARA para = {};
    para.cbSize = sizeof(para);
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    ok = CertGetCertificateChain(
      nullptr, cert, when, store, &para, 0, nullptr, &chain);
    if (ok) {
      CERT_CHAIN_POLICY_PARA policy = {sizeof(policy)};
      CERT_CHAIN_POLICY_STATUS status = {sizeof(status)};
      ok = CertVerifyCertificateChainPolicy(
             CERT_CHAIN_POLICY_BASE, chain, &policy, &status) &&
           !status.dwError;
      if (ok && counter_chain) {
        *counter_chain = chain;
      }
      else {
        CertFreeCertificateChain(chain);
      }
    }
  }
  if (ok && counter_info) {
    *counter_info = build_signer_info(
      version.value.data[0], is_ski, issuer, serial, cert, digest_alg,
      sign_alg, encrypted, signed_attrs, unsigned_attrs);
  }
  CertFreeCertificateContext(cert);
  return ok;
}

static BOOL token_time(
  WT_DER value, WT_DER stamped, HCERTSTORE store, FILETIME *when,
  PCCERT_CHAIN_CONTEXT *counter_chain, PCMSG_SIGNER_INFO *counter_info)
{
  WT_DER envelope, wrapper, data, version, algorithms, content_info;
  WT_DER content_wrapper, content, certs, signers, one;
  WT_BYTES input = value.value;
  if (!WtTake(&input, 0x30, &envelope) || input.size ||
      !take_oid(&envelope.value, oid_signed, sizeof(oid_signed)) ||
      !WtTake(&envelope.value, 0xa0, &wrapper) || envelope.value.size ||
      !WtTake(&wrapper.value, 0x30, &data) || wrapper.value.size ||
      !WtTake(&data.value, 2, &version) ||
      !WtTake(&data.value, 0x31, &algorithms) ||
      !WtTake(&data.value, 0x30, &content_info) ||
      !take_oid(&content_info.value, oid_token_info, sizeof(oid_token_info)) ||
      !WtTake(&content_info.value, 0xa0, &content_wrapper) ||
      content_info.value.size ||
      !WtTake(&content_wrapper.value, 4, &content) ||
      content_wrapper.value.size) {
    return FALSE;
  }
  if (WtTake(&data.value, 0xa0, &certs)) {
    for (DWORD count = 0; certs.value.size; count++) {
      WT_DER cert;
      if (count == 64 || !WtTake(&certs.value, certs.value.data[0], &cert) ||
          (cert.tag == 0x30 &&
           !CertAddEncodedCertificateToStore(
             store, X509_ASN_ENCODING, cert.encoded.data, cert.encoded.size,
             CERT_STORE_ADD_USE_EXISTING, nullptr))) {
        return FALSE;
      }
    }
  }
  WT_DER crls;
  WtTake(&data.value, 0xa1, &crls);
  if (!WtTake(&data.value, 0x31, &signers) || data.value.size ||
      !WtTake(&signers.value, 0x30, &one) || signers.value.size) {
    return FALSE;
  }
  WT_DER info, info_version, policy, imprint, imprint_alg, hashed, serial, time;
  WT_BYTES token = content.value;
  if (!WtTake(&token, 0x30, &info) || token.size ||
      !WtTake(&info.value, 2, &info_version) ||
      !WtTake(&info.value, 6, &policy) ||
      !WtTake(&info.value, 0x30, &imprint) ||
      !WtTake(&imprint.value, 0x30, &imprint_alg) ||
      !WtTake(&imprint.value, 4, &hashed) || imprint.value.size ||
      !WtTake(&info.value, 2, &serial) || !WtTake(&info.value, 0x18, &time)) {
    return FALSE;
  }
  ALG_ID alg = algorithm(imprint_alg);
  return alg && hash_matches(alg, stamped.value, hashed.value) &&
         asn_time(time, when) &&
         stamp_signer(
           one, content.value, store, when, FALSE, counter_chain, counter_info);
}

static BOOL stamp_time(
  WT_DER attributes, WT_DER stamped, HCERTSTORE store, FILETIME *when,
  PCCERT_CHAIN_CONTEXT *counter_chain, PCMSG_SIGNER_INFO *counter_info)
{
  WT_BYTES attrs = attributes.value;
  while (attrs.size) {
    WT_DER attribute, oid, values, info;
    if (!WtTake(&attrs, 0x30, &attribute) ||
        !WtTake(&attribute.value, 6, &oid) ||
        !WtTake(&attribute.value, 0x31, &values) || attribute.value.size) {
      return FALSE;
    }
    if (WtOid(oid, oid_counter, sizeof(oid_counter))) {
      if (WtTake(&values.value, 0x30, &info) && !values.value.size &&
          stamp_signer(
            info, stamped.value, store, when, TRUE,
            counter_chain, counter_info)) {
        return TRUE;
      }
    }
    else if (WtOid(oid, oid_token, sizeof(oid_token))) {
      if (token_time(
            values, stamped, store, when, counter_chain, counter_info)) {
        return TRUE;
      }
    }
  }
  return FALSE;
}

#define CRYPT_E_NO_REVOCATION_CHECK_ ((LONG)0x80092012)
#define CRYPT_E_REVOCATION_OFFLINE_ ((LONG)0x80092013)
#define WTPF_OFFLINEOK_IND 0x00000400
#define WTPF_OFFLINEOK_COM 0x00000800
#define WTPF_DEFAULT_STATE 0x00023c00

/*
 * software publishing policy decides whether an unreachable revocation server fails verification. the fresh-install
 * default allows this for both publisher kinds.
 */
static BOOL offline_revocation_allowed(void)
{
    DWORD state = WTPF_DEFAULT_STATE, size = sizeof(state);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\WinTrust\\Trust Providers\\Software Publishing",
                 L"State", RRF_RT_REG_DWORD, nullptr, &state, &size);
    return (state & (WTPF_OFFLINEOK_IND | WTPF_OFFLINEOK_COM)) != 0;
}

static BOOL alg_declared(const ALG_ID *list, DWORD count, ALG_ID alg)
{
  for (DWORD i = 0; i < count; i++) {
    if (list[i] == alg) {
      return TRUE;
    }
  }
  return FALSE;
}

static LONG signer(
  WT_DER encoded, WT_DER content, const ALG_ID *declared, DWORD declared_count,
  HCERTSTORE store, const WINTRUST_DATA *options,
  PCCERT_CHAIN_CONTEXT *kept, WT_VERIFY_META *out_meta)
{
  WT_BYTES input = encoded.value;
  WT_DER version, issuer = {}, serial = {}, ski = {};
  WT_DER digest_alg, attributes, sign_alg, encrypted, unsigned_attributes = {};
  BOOL is_ski = FALSE;
  if (!WtTake(&input, 2, &version) || version.value.size != 1 ||
      (version.value.data[0] != 1 && version.value.data[0] != 3) ||
      !take_signer_id(
        &input, version.value.data[0], &is_ski, &issuer, &serial, &ski) ||
      !WtTake(&input, 0x30, &digest_alg) ||
      !WtTake(&input, 0xa0, &attributes) ||
      !WtTake(&input, 0x30, &sign_alg) || !WtTake(&input, 4, &encrypted) ||
      (input.size && !WtTake(&input, 0xa1, &unsigned_attributes)) ||
      input.size) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }
  ALG_ID alg = algorithm(digest_alg);
  BOOL is_ecdsa = alg ? ecdsa_algorithm(sign_alg, alg) : FALSE;
  if (!alg || !alg_declared(declared, declared_count, alg) ||
      (!is_ecdsa && !rsa_algorithm(sign_alg, alg))) {
    return NTE_BAD_ALGID;
  }
  BOOL have_type = FALSE, have_digest = FALSE;
  WT_BYTES attrs = attributes.value;
  while (attrs.size) {
    WT_DER attribute, oid, values, value;
    if (!WtTake(&attrs, 0x30, &attribute) ||
        !WtTake(&attribute.value, 6, &oid) ||
        !WtTake(&attribute.value, 0x31, &values) || attribute.value.size) {
      return TRUST_E_SUBJECT_FORM_UNKNOWN;
    }
    if (WtOid(oid, oid_type, sizeof(oid_type))) {
      if (have_type ||
          !take_oid_pair(
            &values.value, oid_indirect, sizeof(oid_indirect),
            oid_cat_indirect, sizeof(oid_cat_indirect)) ||
          values.value.size) {
        return TRUST_E_SUBJECT_FORM_UNKNOWN;
      }
      have_type = TRUE;
    }
    else if (WtOid(oid, oid_digest, sizeof(oid_digest))) {
      if (have_digest || !WtTake(&values.value, 4, &value) ||
          values.value.size) {
        return TRUST_E_SUBJECT_FORM_UNKNOWN;
      }
      if (!hash_matches(alg, content.value, value.value)) {
        return TRUST_E_BAD_DIGEST;
      }
      have_digest = TRUE;
    }
  }
  if (!have_type || !have_digest) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }
  PCCERT_CONTEXT cert = is_ski
    ? find_cert_ski(store, ski.value)
    : find_cert(store, issuer, serial);
  if (!cert) {
    return TRUST_E_SUBJECT_NOT_TRUSTED;
  }
  if (out_meta) {
    out_meta->SignerInfo = build_signer_info(
      version.value.data[0], is_ski, issuer, serial, cert, digest_alg,
      sign_alg, encrypted, attributes, unsigned_attributes);
  }
  LONG result = signature(attributes, encrypted, alg, is_ecdsa, cert);
  if (!result) {
    LPSTR usages[] = {szOID_PKIX_KP_CODE_SIGNING};
    CERT_CHAIN_PARA para = {};
    para.cbSize = sizeof(para);
    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    para.RequestedUsage.Usage.rgpszUsageIdentifier = usages;
    DWORD flags = 0;
    if (options->fdwRevocationChecks == WTD_REVOKE_WHOLECHAIN) {
      if (options->dwProvFlags & WTD_REVOCATION_CHECK_NONE) {
        flags = 0;
      }
      else if (options->dwProvFlags & WTD_REVOCATION_CHECK_END_CERT) {
        flags = CERT_CHAIN_REVOCATION_CHECK_END_CERT;
      }
      else if (options->dwProvFlags & WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT) {
        flags = CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
      }
      else {
        flags = CERT_CHAIN_REVOCATION_CHECK_CHAIN;
      }
    }
    FILETIME stamp = {};
    PCCERT_CHAIN_CONTEXT counter_chain = nullptr;
    PCMSG_SIGNER_INFO counter_info = nullptr;
    BOOL stamped = unsigned_attributes.value.size && stamp_time(
      unsigned_attributes, encrypted, store, &stamp,
      out_meta ? &counter_chain : nullptr,
      out_meta ? &counter_info : nullptr);
    if (stamped && out_meta) {
      out_meta->HasTimestamp = TRUE;
      out_meta->VerifyTime = stamp;
      out_meta->HasCounterSigner = TRUE;
      out_meta->CounterTime = stamp;
      out_meta->CounterChain = counter_chain;
      out_meta->CounterSignerInfo = counter_info;
    }
    else {
      if (counter_chain) {
        CertFreeCertificateChain(counter_chain);
      }
      if (counter_info) {
        LocalFree(counter_info);
      }
    }
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    if (!CertGetCertificateChain(
          nullptr, cert, stamped ? &stamp : nullptr, store, &para, flags,
          nullptr, &chain)) {
      result = TRUST_E_SUBJECT_NOT_TRUSTED;
    }
    else {
      CERT_CHAIN_POLICY_PARA policy = {sizeof(policy)};
      CERT_CHAIN_POLICY_STATUS status = {sizeof(status)};
      if (!CertVerifyCertificateChainPolicy(
            CERT_CHAIN_POLICY_AUTHENTICODE, chain, &policy, &status)) {
        result = TRUST_E_SUBJECT_NOT_TRUSTED;
      }
      else {
        result = status.dwError;
      }
      if ((result == CRYPT_E_REVOCATION_OFFLINE_ ||
           result == CRYPT_E_NO_REVOCATION_CHECK_) &&
          offline_revocation_allowed()) {
        result = 0;
      }
      if (kept) {
        *kept = chain;
      }
      else {
        CertFreeCertificateChain(chain);
      }
    }
  }
  CertFreeCertificateContext(cert);
  return result;
}

static BOOL parse_signed_envelope(
  WT_BYTES encoded, WT_DER *algorithms, WT_DER *content, WT_DER *certs,
  WT_DER *one)
{
  WT_DER envelope, wrapper, data, version, content_info, content_wrapper;
  WT_DER crls = {}, signers;
  memset(certs, 0, sizeof(*certs));
  if (!WtTake(&encoded, 0x30, &envelope)) {
    return FALSE;
  }
  for (DWORD i = 0; i < encoded.size; i++) {
    if (encoded.data[i]) {
      return FALSE;
    }
  }
  if (!take_oid(&envelope.value, oid_signed, sizeof(oid_signed)) ||
      !WtTake(&envelope.value, 0xa0, &wrapper) || envelope.value.size ||
      !WtTake(&wrapper.value, 0x30, &data) || wrapper.value.size ||
      !WtTake(&data.value, 2, &version) || version.value.size != 1 ||
      (version.value.data[0] != 1 && version.value.data[0] != 3) ||
      !WtTake(&data.value, 0x31, algorithms) ||
      !WtTake(&data.value, 0x30, &content_info) ||
      !take_oid_pair(
        &content_info.value, oid_indirect, sizeof(oid_indirect),
        oid_cat_indirect, sizeof(oid_cat_indirect)) ||
      !WtTake(&content_info.value, 0xa0, &content_wrapper) ||
      content_info.value.size ||
      !WtTake(&content_wrapper.value, 0x30, content) ||
      content_wrapper.value.size) {
    return FALSE;
  }
  WtTake(&data.value, 0xa0, certs);
  WtTake(&data.value, 0xa1, &crls);
  if (!WtTake(&data.value, 0x31, &signers) || data.value.size ||
      !WtTake(&signers.value, 0x30, one) || signers.value.size) {
    return FALSE;
  }
  return TRUE;
}

static DWORD collect_nested_sigs(
  WT_DER signer_info, WT_BYTES *out, DWORD cap)
{
  WT_BYTES input = signer_info.value;
  WT_DER version, issuer = {}, serial = {}, ski = {};
  WT_DER digest_alg, attributes, sign_alg, encrypted, unauth = {};
  BOOL is_ski = FALSE;
  if (!WtTake(&input, 2, &version) || version.value.size != 1 ||
      (version.value.data[0] != 1 && version.value.data[0] != 3) ||
      !take_signer_id(
        &input, version.value.data[0], &is_ski, &issuer, &serial, &ski) ||
      !WtTake(&input, 0x30, &digest_alg) ||
      !WtTake(&input, 0xa0, &attributes) ||
      !WtTake(&input, 0x30, &sign_alg) || !WtTake(&input, 4, &encrypted) ||
      !WtTake(&input, 0xa1, &unauth) || input.size) {
    return 0;
  }
  DWORD found = 0;
  WT_BYTES attrs = unauth.value;
  while (attrs.size) {
    WT_DER attr, oid, values;
    if (!WtTake(&attrs, 0x30, &attr) || !WtTake(&attr.value, 6, &oid) ||
        !WtTake(&attr.value, 0x31, &values) || attr.value.size) {
      break;
    }
    if (!WtOid(oid, oid_nested, sizeof(oid_nested))) {
      continue;
    }
    while (values.value.size) {
      WT_DER sig;
      if (!WtTake(&values.value, 0x30, &sig)) {
        break;
      }
      if (found < cap) {
        out[found] = sig.encoded;
      }
      found++;
    }
  }
  return found;
}

static LONG verify_single_signed_data(
  WT_BYTES encoded, const WT_SUBJECT *subject, const WINTRUST_DATA *options,
  PCCERT_CHAIN_CONTEXT *chain, WT_VERIFY_META *out_meta)
{
  WT_DER algorithms, content, certs, one;
  WT_BYTES check = encoded;
  WT_DER env_check;
  if (!WtTake(&check, 0x30, &env_check)) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }
  for (DWORD i = 0; i < check.size; i++) {
    if (check.data[i]) {
      return TRUST_E_SUBJECT_NOT_TRUSTED;
    }
  }
  if (!parse_signed_envelope(encoded, &algorithms, &content, &certs, &one)) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }

  ALG_ID declared[16];
  DWORD declared_count = 0;
  DWORD alg_entries = 0;
  while (algorithms.value.size) {
    WT_DER digest_algorithm;
    if (!WtTake(&algorithms.value, 0x30, &digest_algorithm)) {
      return TRUST_E_SUBJECT_FORM_UNKNOWN;
    }
    alg_entries++;
    ALG_ID id = algorithm(digest_algorithm);
    if (id && declared_count < RTL_NUMBER_OF(declared)) {
      declared[declared_count++] = id;
    }
  }
  if (!alg_entries) {
    return TRUST_E_SUBJECT_FORM_UNKNOWN;
  }
  if (!declared_count) {
    return NTE_BAD_ALGID;
  }

  LONG result = file_digest(content, subject);
  if (result) {
    return result;
  }
  HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  if (!store) {
    return E_OUTOFMEMORY;
  }
  DWORD count = 0;
  while (certs.value.size) {
    WT_DER cert;
    if (++count > 64 || !WtTake(&certs.value, certs.value.data[0], &cert) ||
        (cert.tag == 0x30 &&
         !CertAddEncodedCertificateToStore(
           store, X509_ASN_ENCODING, cert.encoded.data, cert.encoded.size,
           CERT_STORE_ADD_ALWAYS, nullptr))) {
      result = TRUST_E_SUBJECT_FORM_UNKNOWN;
      break;
    }
  }
  if (!result) {
    result = signer(
      one, content, declared, declared_count, store, options, chain, out_meta);
  }
  CertCloseStore(store, 0);
  return result;
}

static void commit_meta(WT_VERIFY_META *dst, WT_VERIFY_META *src, DWORD idx)
{
  if (!dst) {
    WtFreeVerifyMeta(src);
    return;
  }
  WtFreeVerifyMeta(dst);
  dst->HasTimestamp = src->HasTimestamp;
  dst->VerifyTime = src->VerifyTime;
  dst->SignerInfo = src->SignerInfo;
  dst->HasCounterSigner = src->HasCounterSigner;
  dst->CounterTime = src->CounterTime;
  dst->CounterChain = src->CounterChain;
  dst->CounterSignerInfo = src->CounterSignerInfo;
  dst->VerifiedSigIndex = idx;
  memset(src, 0, sizeof(*src));
}

LONG WtVerifySignedData(
  WT_BYTES encoded, const WT_SUBJECT *subject, const WINTRUST_DATA *options,
  PCCERT_CHAIN_CONTEXT *chain)
{
  WT_VERIFY_META *meta = current_meta();
  WT_SIGNATURE_SETTINGS *sig = nullptr;
  if (options && options->cbStruct == sizeof(*options) &&
      options->pSignatureSettings) {
    WT_SIGNATURE_SETTINGS *cand = options->pSignatureSettings;
    if (cand->cbStruct >= sizeof(*cand)) {
      sig = cand;
    }
  }

  WT_BYTES nested[16] = {};
  DWORD nested_count = 0;
  WT_DER algorithms, content, certs, one;
  if (parse_signed_envelope(encoded, &algorithms, &content, &certs, &one)) {
    nested_count = collect_nested_sigs(one, nested, RTL_NUMBER_OF(nested));
  }

  if (meta) {
    meta->HasSignedData = TRUE;
    meta->SecondarySigs = nested_count;
  }
  if (sig && (sig->dwFlags & WSS_GET_SECONDARY_SIG_COUNT)) {
    sig->cSecondarySigs = nested_count;
  }

  if (sig && (sig->dwFlags & WSS_VERIFY_SPECIFIC)) {
    if (sig->dwIndex == 0) {
      WT_VERIFY_META local = {};
      LONG res = verify_single_signed_data(
        encoded, subject, options, chain, meta ? &local : nullptr);
      commit_meta(meta, &local, 0);
      if (!res) {
        sig->dwVerifiedSigIndex = 0;
      }
      return res;
    }
    if (sig->dwIndex > nested_count || sig->dwIndex > RTL_NUMBER_OF(nested)) {
      return TRUST_E_NOSIGNATURE;
    }
    WT_VERIFY_META local = {};
    LONG res = verify_single_signed_data(
      nested[sig->dwIndex - 1u], subject, options, chain,
      meta ? &local : nullptr);
    commit_meta(meta, &local, sig->dwIndex);
    if (!res) {
      sig->dwVerifiedSigIndex = sig->dwIndex;
    }
    return res;
  }

  PCCERT_CHAIN_CONTEXT primary_chain = nullptr;
  WT_VERIFY_META primary_meta = {};
  LONG primary_res = verify_single_signed_data(
    encoded, subject, options, chain ? &primary_chain : nullptr,
    meta ? &primary_meta : nullptr);
  if (!primary_res) {
    if (chain) {
      *chain = primary_chain;
    }
    commit_meta(meta, &primary_meta, 0);
    if (sig) {
      sig->dwVerifiedSigIndex = 0;
    }
    return 0;
  }

  DWORD try_count = nested_count < RTL_NUMBER_OF(nested)
    ? nested_count
    : RTL_NUMBER_OF(nested);
  for (DWORD i = 0; i < try_count; i++) {
    PCCERT_CHAIN_CONTEXT sec_chain = nullptr;
    WT_VERIFY_META sec_meta = {};
    LONG sec_res = verify_single_signed_data(
      nested[i], subject, options, chain ? &sec_chain : nullptr,
      meta ? &sec_meta : nullptr);
    if (!sec_res) {
      if (primary_chain) {
        CertFreeCertificateChain(primary_chain);
      }
      WtFreeVerifyMeta(&primary_meta);
      if (chain) {
        *chain = sec_chain;
      }
      commit_meta(meta, &sec_meta, i + 1u);
      if (sig) {
        sig->dwVerifiedSigIndex = i + 1u;
      }
      return 0;
    }
    if (sec_chain) {
      CertFreeCertificateChain(sec_chain);
    }
    WtFreeVerifyMeta(&sec_meta);
  }

  if (chain) {
    *chain = primary_chain;
  }
  commit_meta(meta, &primary_meta, 0);
  return primary_res;
}
