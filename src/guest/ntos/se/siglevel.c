#include "ntos.h"
#include <crypto/crypto.h>
/* the kernel links the other parts of the library as objects, but not this. */
#include <crypto/ec.c>

#define SIGNING_FLAG_CACHE 0x4
#define CACHE_FLAGS 0x8002
#define LEVEL_UNSIGNED_CACHED 2
#define LEVEL_AUTHENTICODE 4
#define LEVEL_MICROSOFT 8
#define LEVEL_WINDOWS 12
#define LEVEL_WINDOWS_TCB 14
#define CALG_MD5_ 0x8003
#define CALG_SHA1_ 0x8004
#define CALG_SHA_256_ 0x800c
#define CALG_SHA_384_ 0x800d
#define CALG_SHA_512_ 0x800e
#define ROOT_FLAGS_OTHER 0x10u /* a root that is not of microsoft. */
#define ANY_ROOT 0xFFFFFFFFu
#define MAX_SIGNATURE (8u << 20)
#define CHUNK (256u << 10)
#define FILE_READ_DATA_ 0x1
#define FILE_WRITE_DATA_ 0x2
#define FILE_APPEND_DATA_ 0x4
#define FILE_WRITE_ATTRIBUTES_ 0x100
#define GENERIC_READ_ 0x80000000
#define GENERIC_WRITE_ 0x40000000
#define GENERIC_ALL_ 0x10000000
#define STATUS_WRITABLE_ STATUS_SHARING_VIOLATION /* what a handle that may write the file gets. */

/*
 * windows keeps the level code integrity found for a file in an extended attribute of ntfs, until the file changes.
 * here the machine keeps it, by the identity of the file and the time it was last written.
 */
typedef struct SIGNING_ENTRY {
    struct SIGNING_ENTRY *Next;
    LARGE_INTEGER FileId, Created, Changed, LastWrite, Size;
    UCHAR Level;
    UCHAR SignatureType;
    BOOLEAN AttributesWritable; /* measured: an unsigned file cached through such a handle is told with flag 0x4000. */
    UCHAR Thumbprint[32];
    BOOLEAN HasThumbprint;
} SIGNING_ENTRY;

static SIGNING_ENTRY *g_entries;
static KSPIN_LOCK g_lock;

/*
 * hashing a file and indexing the catalogs are long computations on memory
 * nobody else sees, so the kernel lock is let go meanwhile, as KiCopyUnlocked
 * does. interrupts are off then, which bounds what one turn may do.
 */
#define TURN_BYTES (16u << 10)
#define TURN_ENTRIES 64u

typedef struct TURN {
  ULONG64 Interrupts;
  BOOLEAN Held;
} TURN;

static TURN begin_turn(void)
{
  TURN turn = {.Interrupts = KiDisableInterrupts()};

  turn.Held = KeGetPcr()->Irql < DISPATCH_LEVEL &&
              KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number &&
              !KiDispatcherLockHeld();
  if (turn.Held)
    KiReleaseKernelLock();

  return turn;
}

static void end_turn(TURN turn)
{
  if (turn.Held)
    KiAcquireKernelLock();
  KiRestoreInterrupts(turn.Interrupts);
}

void *mime_crypto_alloc(size_t size)
{
    void *p = ExAllocatePool2(POOL_FLAG_PAGED, size ? size : 1, 'cSiC');
    if (p)
        memset(p, 0, size ? size : 1);
    return p;
}

void mime_crypto_free(void *p)
{
    if (p)
        ExFreePool(p);
}

bool mime_crypto_random(void *out, size_t size)
{
    return false;
}

/* ------------------------------------------------------------------ der */

typedef struct DER {
    const UCHAR *Data;
    SIZE_T Size;
} DER;

typedef struct TLV {
    UCHAR Tag;
    const UCHAR *Start, *Content; /* the whole element and its contents. */
    SIZE_T Length, Total;
} TLV;

static BOOLEAN der_next(DER *d, TLV *t)
{
    if (d->Size < 2)
        return FALSE;
    const UCHAR *p = d->Data;
    SIZE_T head = 2, length = p[1];
    if (length & 0x80) {
        ULONG n = length & 0x7f;
        if (!n || n > 4 || d->Size < 2 + n)
            return FALSE;
        length = 0;
        for (ULONG i = 0; i < n; i++)
            length = length << 8 | p[2 + i];
        head += n;
    }
    if (length > d->Size - head)
        return FALSE;
    t->Tag = p[0];
    t->Start = p;
    t->Content = p + head;
    t->Length = length;
    t->Total = head + length;
    d->Data += t->Total;
    d->Size -= t->Total;
    return TRUE;
}

static DER der_of(const TLV *t)
{
    return (DER){t->Content, t->Length};
}

/* the next element, which must carry this tag. */
static BOOLEAN der_take(DER *d, UCHAR tag, TLV *t)
{
    return der_next(d, t) && t->Tag == tag;
}

static BOOLEAN oid_is(const TLV *t, const UCHAR *oid, SIZE_T size)
{
    return t->Tag == 0x06 && t->Length == size && !memcmp(t->Content, oid, size);
}

static const UCHAR OID_MD5[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x05};
static const UCHAR OID_SHA1[] = {0x2b, 0x0e, 0x03, 0x02, 0x1a};
static const UCHAR OID_SHA256[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
static const UCHAR OID_SHA384[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02};
static const UCHAR OID_SHA512[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03};
static const UCHAR OID_RSA[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
static const UCHAR OID_RSA_MD5[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x04};
static const UCHAR OID_RSA_SHA1[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x05};
static const UCHAR OID_OIW_RSA_SHA1[] = {0x2b, 0x0e, 0x03, 0x02, 0x1d}; /* sha1WithRSA (Microsoft Code Signing PCA) */
static const UCHAR OID_RSA_SHA256[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b};
static const UCHAR OID_RSA_SHA384[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0c};
static const UCHAR OID_RSA_SHA512[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d};
static const UCHAR OID_EC_KEY[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01};
static const UCHAR OID_P256[] = {0x2a, 0x86, 0x48, 0xce,
                                 0x3d, 0x03, 0x01, 0x07};
static const UCHAR OID_P384[] = {0x2b, 0x81, 0x04, 0x00, 0x22};
static const UCHAR OID_P521[] = {0x2b, 0x81, 0x04, 0x00, 0x23};
static const UCHAR OID_ECDSA_SHA256[] = {0x2a, 0x86, 0x48, 0xce,
                                         0x3d, 0x04, 0x03, 0x02};
static const UCHAR OID_ECDSA_SHA384[] = {0x2a, 0x86, 0x48, 0xce,
                                         0x3d, 0x04, 0x03, 0x03};
static const UCHAR OID_ECDSA_SHA512[] = {0x2a, 0x86, 0x48, 0xce,
                                         0x3d, 0x04, 0x03, 0x04};
static const UCHAR OID_MESSAGE_DIGEST[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x04};
static const UCHAR OID_SIGNING_TIME[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x05};
static const UCHAR OID_PKCS9_COUNTERSIGN[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x06};
static const UCHAR OID_NESTED_SIGNATURE[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x04, 0x01};
static const UCHAR OID_RFC3161_COUNTERSIGN[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x03, 0x03, 0x01};
static const UCHAR OID_COMMON_NAME[] = {0x55, 0x04, 0x03};
static const UCHAR OID_EKU[] = {0x55, 0x1d, 0x25};
static const UCHAR OID_WINDOWS_COMPONENT[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x03, 0x06};
static const UCHAR OID_WINDOWS_TCB[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x03, 0x17};

static ULONG calg_of(const MimeHashAlg *alg)
{
    if (alg == &mime_md5)
        return CALG_MD5_;
    if (alg == &mime_sha1)
        return CALG_SHA1_;
    if (alg == &mime_sha256)
        return CALG_SHA_256_;
    if (alg == &mime_sha384)
        return CALG_SHA_384_;
    if (alg == &mime_sha512)
        return CALG_SHA_512_;
    return 0;
}

/* the hash of an algorithm identifier, digest or signature. */
static const MimeHashAlg *hash_of(const TLV *algorithm)
{
    DER d = der_of(algorithm);
    TLV oid;
    if (!der_take(&d, 0x06, &oid))
        return nullptr;
    if (oid_is(&oid, OID_MD5, sizeof(OID_MD5)) || oid_is(&oid, OID_RSA_MD5, sizeof(OID_RSA_MD5)))
        return &mime_md5;
    if (oid_is(&oid, OID_SHA1, sizeof(OID_SHA1)) || oid_is(&oid, OID_RSA_SHA1, sizeof(OID_RSA_SHA1)) ||
        oid_is(&oid, OID_OIW_RSA_SHA1, sizeof(OID_OIW_RSA_SHA1)))
        return &mime_sha1;
    if (oid_is(&oid, OID_SHA256, sizeof(OID_SHA256)) || oid_is(&oid, OID_RSA_SHA256, sizeof(OID_RSA_SHA256)) ||
        oid_is(&oid, OID_ECDSA_SHA256, sizeof(OID_ECDSA_SHA256)))
        return &mime_sha256;
    if (oid_is(&oid, OID_SHA384, sizeof(OID_SHA384)) || oid_is(&oid, OID_RSA_SHA384, sizeof(OID_RSA_SHA384)) ||
        oid_is(&oid, OID_ECDSA_SHA384, sizeof(OID_ECDSA_SHA384)))
        return &mime_sha384;
    if (oid_is(&oid, OID_SHA512, sizeof(OID_SHA512)) || oid_is(&oid, OID_RSA_SHA512, sizeof(OID_RSA_SHA512)) ||
        oid_is(&oid, OID_ECDSA_SHA512, sizeof(OID_ECDSA_SHA512)))
        return &mime_sha512;
    return nullptr;
}

/* ------------------------------------------------------------------ certificates */

typedef struct CERT {
    TLV Whole, Tbs, Algorithm, Signature;
    TLV Serial, Issuer, Validity, Subject, KeyInfo, Extensions;
} CERT;

static BOOLEAN cert_parse(const UCHAR *data, SIZE_T size, CERT *c)
{
    memset(c, 0, sizeof(*c));
    DER d = {data, size}, outer, tbs;
    if (!der_take(&d, 0x30, &c->Whole))
        return FALSE;
    outer = der_of(&c->Whole);
    if (!der_take(&outer, 0x30, &c->Tbs) || !der_take(&outer, 0x30, &c->Algorithm) ||
        !der_take(&outer, 0x03, &c->Signature))
        return FALSE;
    tbs = der_of(&c->Tbs);
    TLV t, skip;
    if (!der_next(&tbs, &t))
        return FALSE;
    if (t.Tag == 0xa0 && !der_next(&tbs, &t))
        return FALSE;
    c->Serial = t;
    if (c->Serial.Tag != 0x02 || !der_take(&tbs, 0x30, &skip) || !der_take(&tbs, 0x30, &c->Issuer) ||
        !der_take(&tbs, 0x30, &c->Validity) || !der_take(&tbs, 0x30, &c->Subject) || !der_take(&tbs, 0x30, &c->KeyInfo))
        return FALSE;
    while (der_next(&tbs, &t))
        if (t.Tag == 0xa3)
            c->Extensions = t;
    return TRUE;
}

static BOOLEAN same(const TLV *a, const TLV *b)
{
    return a->Total == b->Total && !memcmp(a->Start, b->Start, a->Total);
}

/* the rsa key of a subject public key info. */
static MimeRsa *key_of(const TLV *info)
{
    DER d = der_of(info), alg;
    TLV algorithm, oid, bits, seq, n, e;
    if (!der_take(&d, 0x30, &algorithm) || !der_take(&d, 0x03, &bits) || bits.Length < 2 || bits.Content[0])
        return nullptr;
    alg = der_of(&algorithm);
    if (!der_take(&alg, 0x06, &oid) || !oid_is(&oid, OID_RSA, sizeof(OID_RSA)))
        return nullptr;
    DER key = {bits.Content + 1, bits.Length - 1};
    if (!der_take(&key, 0x30, &seq))
        return nullptr;
    DER parts = der_of(&seq);
    if (!der_take(&parts, 0x02, &n) || !der_take(&parts, 0x02, &e))
        return nullptr;
    MimeRsa *rsa = mime_rsa_new();
    if (!rsa)
        return nullptr;
    if (!mime_bn_from_bytes(&rsa->n, n.Content, n.Length) || !mime_bn_from_bytes(&rsa->e, e.Content, e.Length) ||
        mime_rsa_check(rsa) != MIME_CRYPTO_OK) {
        mime_rsa_free(rsa);
        return nullptr;
    }
    return rsa;
}

/* the elliptic curve key of a subject public key info. */
static BOOLEAN ec_key_of(const TLV *info, MimeEcKey *key)
{
  static const struct {
    const UCHAR *Oid;
    SIZE_T Size;
    const MimeEcCurve *Curve;
  } curves[] = {
    {OID_P256, sizeof(OID_P256), &mime_p256},
    {OID_P384, sizeof(OID_P384), &mime_p384},
    {OID_P521, sizeof(OID_P521), &mime_p521},
  };
  DER d = der_of(info), alg;
  TLV algorithm, oid, curve, bits;
  if (!der_take(&d, 0x30, &algorithm) || !der_take(&d, 0x03, &bits) ||
      bits.Length < 2 || bits.Content[0])
    return FALSE;
  alg = der_of(&algorithm);
  if (!der_take(&alg, 0x06, &oid) ||
      !oid_is(&oid, OID_EC_KEY, sizeof(OID_EC_KEY)) ||
      !der_take(&alg, 0x06, &curve))
    return FALSE;

  memset(key, 0, sizeof(*key));
  for (ULONG i = 0; i < RTL_NUMBER_OF(curves); i++)
    if (oid_is(&curve, curves[i].Oid, curves[i].Size))
      key->curve = curves[i].Curve;
  if (!key->curve)
    return FALSE;

  /* only the uncompressed form of a point is used in certificates. */
  SIZE_T size = mime_ec_size(key->curve);
  if (bits.Length != 2 + 2 * size || bits.Content[1] != 0x04)
    return FALSE;
  memcpy(key->x, bits.Content + 2, size);
  memcpy(key->y, bits.Content + 2 + size, size);
  return TRUE;
}

/* a positive der integer, big endian and filled with zeros to a width. */
static BOOLEAN der_fixed(DER *d, UCHAR *out, SIZE_T size)
{
  TLV t;
  if (!der_take(d, 0x02, &t) || !t.Length || (t.Content[0] & 0x80))
    return FALSE;
  const UCHAR *p = t.Content;
  SIZE_T n = t.Length;
  while (n && !*p) {
    p++;
    n--;
  }
  if (n > size)
    return FALSE;
  memset(out, 0, size - n);
  memcpy(out + size - n, p, n);
  return TRUE;
}

static BOOLEAN verify_ecdsa(const MimeEcKey *key, const MimeHashAlg *alg,
                            const UCHAR *data, SIZE_T size,
                            const UCHAR *signature, SIZE_T signature_size)
{
  UCHAR hash[MIME_HASH_MAX_DIGEST], raw[2 * sizeof(key->x)];
  SIZE_T width = mime_ec_size(key->curve);
  DER d = {signature, signature_size}, parts;
  TLV seq;
  if (!der_take(&d, 0x30, &seq) || d.Size)
    return FALSE;
  parts = der_of(&seq);
  if (!der_fixed(&parts, raw, width) ||
      !der_fixed(&parts, raw + width, width) || parts.Size)
    return FALSE;
  mime_hash(alg, data, size, hash);
  return mime_ecdsa_verify(key, hash, alg->digest_size, raw, 2 * width) ==
         MIME_CRYPTO_OK;
}

/* a signature by a key over data, pkcs #1 v1.5 or ecdsa. */
static BOOLEAN verify(const TLV *key_info, const TLV *algorithm, const UCHAR *data, SIZE_T size, const UCHAR *signature,
                      SIZE_T signature_size, const MimeHashAlg *alg)
{
    if (!alg)
        alg = hash_of(algorithm);
    MimeEcKey ec;
    if (alg && ec_key_of(key_info, &ec))
        return verify_ecdsa(&ec, alg, data, size, signature, signature_size);
    MimeRsa *rsa = alg ? key_of(key_info) : nullptr;
    if (!rsa)
        return FALSE;
    UCHAR hash[MIME_HASH_MAX_DIGEST];
    mime_hash(alg, data, size, hash);
    BOOLEAN ok = mime_rsa_pkcs1_verify(rsa, alg, hash, alg->digest_size, signature, signature_size) == MIME_CRYPTO_OK;
    mime_rsa_free(rsa);
    return ok;
}

/* a certificate signed by the key of another. */
static BOOLEAN signed_by(const CERT *c, const CERT *issuer)
{
    if (c->Signature.Length < 2 || c->Signature.Content[0])
        return FALSE;
    return verify(&issuer->KeyInfo, &c->Algorithm, c->Tbs.Start, c->Tbs.Total, c->Signature.Content + 1,
                  c->Signature.Length - 1, nullptr);
}

static BOOLEAN has_usage(const CERT *c, const UCHAR *usage, SIZE_T size)
{
    if (!c->Extensions.Start)
        return FALSE;
    DER d = der_of(&c->Extensions), list;
    TLV seq, ext;
    if (!der_take(&d, 0x30, &seq))
        return FALSE;
    list = der_of(&seq);
    while (der_take(&list, 0x30, &ext)) {
        DER e = der_of(&ext), uses;
        TLV oid, t, value, purposes, purpose;
        if (!der_take(&e, 0x06, &oid) || !oid_is(&oid, OID_EKU, sizeof(OID_EKU)) || !der_next(&e, &t))
            continue;
        value = t;
        if (t.Tag == 0x01 && !der_next(&e, &value))
            continue;
        DER inner = der_of(&value);
        if (value.Tag != 0x04 || !der_take(&inner, 0x30, &purposes))
            continue;
        uses = der_of(&purposes);
        while (der_take(&uses, 0x06, &purpose))
            if (oid_is(&purpose, usage, size))
                return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ the roots of the machine */

typedef struct KEY_BASIC_INFORMATION_ {
    LARGE_INTEGER LastWriteTime;
    ULONG TitleIndex, NameLength;
    WCHAR Name[64];
} KEY_BASIC_INFORMATION_;

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI ZwEnumerateKey(HANDLE key, ULONG index, ULONG klass, PVOID info, ULONG length, PULONG returned);
NTSTATUS NTAPI ZwClose(HANDLE handle);

#define STORES L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\SystemCertificates\\"
#define CERT_CERT_PROP_ID 32
#define KEY_READ_ 0x20019

/* the certificate of this root is in no store, code integrity holds its key. */
static const UCHAR g_code_verification_key[] = {
  0x30, 0x82, 0x02, 0x22, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
  0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00, 0x03, 0x82, 0x02, 0x0f, 0x00,
  0x30, 0x82, 0x02, 0x0a, 0x02, 0x82, 0x02, 0x01, 0x00, 0xbd, 0x77, 0xc9,
  0x1c, 0x7f, 0x15, 0x78, 0x38, 0xc5, 0x07, 0x43, 0x21, 0x5a, 0xfb, 0xe4,
  0xcc, 0x3b, 0xc6, 0x55, 0x31, 0xfc, 0x21, 0x89, 0xb1, 0xbc, 0xe7, 0x01,
  0x9c, 0xfb, 0x90, 0xbe, 0x20, 0x11, 0x55, 0x76, 0xa7, 0x4d, 0x02, 0xe7,
  0xb2, 0xf4, 0x2e, 0x8d, 0xef, 0xb2, 0x87, 0x46, 0x56, 0xca, 0x47, 0xce,
  0xc8, 0xc3, 0x63, 0xe3, 0x08, 0x03, 0x4b, 0x96, 0x06, 0xb9, 0x70, 0x22,
  0x44, 0xe6, 0x4b, 0x7b, 0x44, 0x3f, 0x75, 0xb7, 0xb8, 0xa6, 0x2b, 0x91,
  0x08, 0x41, 0xef, 0x4b, 0x07, 0x59, 0xd6, 0xa4, 0x19, 0x9d, 0xf6, 0xcb,
  0xa4, 0xbb, 0x8e, 0x02, 0x65, 0x4d, 0xca, 0xde, 0x0f, 0xb4, 0x90, 0x22,
  0xf1, 0xb5, 0x6b, 0x5c, 0x22, 0xf6, 0xca, 0xf9, 0x38, 0xaa, 0x28, 0x0b,
  0x06, 0x2d, 0x3c, 0x19, 0x8d, 0xb7, 0x35, 0x5f, 0x83, 0xed, 0xdd, 0x65,
  0x73, 0x84, 0x46, 0x92, 0x9f, 0x44, 0xe2, 0x89, 0x4a, 0x8c, 0xd5, 0x98,
  0xa7, 0x6d, 0x3d, 0xe8, 0x19, 0xcb, 0x44, 0xad, 0x18, 0x0b, 0xea, 0x5c,
  0x5f, 0x7c, 0x0b, 0xc3, 0x9a, 0x93, 0x68, 0x44, 0xf3, 0xb6, 0xbf, 0x97,
  0x99, 0x30, 0x72, 0x3f, 0x28, 0x59, 0xd0, 0x70, 0xc8, 0x05, 0x57, 0x78,
  0xf5, 0x4a, 0x82, 0x34, 0x0a, 0x24, 0xc1, 0x7a, 0xb0, 0x64, 0xa5, 0x3a,
  0x6e, 0x12, 0xd5, 0x03, 0x61, 0x38, 0xbb, 0x0e, 0x2d, 0xfd, 0x85, 0x9c,
  0xd6, 0x48, 0x75, 0x6a, 0x1c, 0xb2, 0xa2, 0xe8, 0x91, 0xfa, 0xb7, 0xe4,
  0xf5, 0x3c, 0x5f, 0xfd, 0xc9, 0x40, 0xac, 0xc7, 0xa0, 0x42, 0xf5, 0x74,
  0xd8, 0xb9, 0xdb, 0xd7, 0xfe, 0x73, 0x77, 0x1a, 0xe0, 0xc4, 0xb7, 0x09,
  0xb1, 0x05, 0x9a, 0x6d, 0xe3, 0x5e, 0x80, 0x38, 0x75, 0x78, 0x52, 0xb6,
  0x12, 0xd3, 0x79, 0xae, 0x43, 0xf7, 0x65, 0xa7, 0xd1, 0x16, 0x64, 0x69,
  0x85, 0x8f, 0x78, 0x3a, 0xb8, 0x94, 0xbf, 0x45, 0x12, 0x62, 0x5a, 0x4d,
  0x87, 0x48, 0xd6, 0xf8, 0x19, 0xbc, 0x59, 0x01, 0x06, 0xf5, 0x1a, 0xdb,
  0x60, 0x29, 0x9f, 0x01, 0x3f, 0x6e, 0x73, 0xf9, 0xfd, 0x80, 0x45, 0xce,
  0x95, 0xd7, 0x8a, 0xf6, 0x92, 0x0c, 0xc1, 0x73, 0x40, 0x2c, 0x6d, 0xaa,
  0x32, 0xa6, 0xf1, 0x7f, 0x30, 0xf8, 0x90, 0xf1, 0xae, 0x45, 0x27, 0xb9,
  0xb4, 0x0e, 0x30, 0x02, 0xbd, 0xc6, 0x0e, 0xec, 0x3c, 0x8c, 0x5b, 0xb6,
  0x34, 0x85, 0xcf, 0x14, 0x0b, 0x0c, 0x50, 0x0d, 0xa9, 0xe2, 0x59, 0x91,
  0x2e, 0xa8, 0x01, 0x39, 0xf4, 0x2c, 0x15, 0x63, 0x04, 0x80, 0xb8, 0x40,
  0xdf, 0x62, 0xf7, 0xfe, 0xb7, 0x4c, 0x13, 0xa8, 0x2c, 0xa9, 0x66, 0x13,
  0x38, 0x62, 0xfc, 0x40, 0x70, 0x62, 0x7b, 0x75, 0x77, 0xd5, 0x2b, 0x8e,
  0x1b, 0xa5, 0x99, 0xe5, 0xb9, 0xb7, 0xc7, 0xad, 0xea, 0x01, 0xa0, 0x25,
  0x7b, 0x58, 0x46, 0x52, 0x56, 0x54, 0xa2, 0xc9, 0x92, 0x2b, 0x58, 0x1d,
  0x48, 0x51, 0xc0, 0x1f, 0xfe, 0x37, 0x00, 0xd1, 0xe2, 0xab, 0x10, 0xc2,
  0xa9, 0x59, 0xe9, 0x42, 0x99, 0x6e, 0x8f, 0xb5, 0x1e, 0x47, 0x66, 0x74,
  0x1e, 0x98, 0x76, 0x57, 0x57, 0x04, 0x5e, 0xbd, 0x2f, 0x85, 0x93, 0xd5,
  0x0e, 0x0b, 0x9f, 0x2e, 0x7b, 0x26, 0x64, 0xa7, 0x86, 0x12, 0x09, 0x50,
  0x63, 0xe7, 0xd1, 0xc7, 0x8e, 0x7e, 0x0e, 0x3b, 0x07, 0xe7, 0xbb, 0xe4,
  0xcd, 0x1a, 0x40, 0xd4, 0x7a, 0xba, 0x05, 0x59, 0x4a, 0xd6, 0xd0, 0xee,
  0xdc, 0x96, 0x5e, 0x22, 0x4a, 0x27, 0x1c, 0x45, 0xe3, 0xde, 0xda, 0xb2,
  0xe9, 0xd3, 0x43, 0xfd, 0xe9, 0x6f, 0xc0, 0xc9, 0x7d, 0x1f, 0xfd, 0x9f,
  0x90, 0x9c, 0x86, 0x20, 0x08, 0xcc, 0x74, 0xdc, 0x40, 0xa7, 0x29, 0xb3,
  0xab, 0x58, 0x65, 0x6b, 0xb1, 0x02, 0x03, 0x01, 0x00, 0x01,
};

/*
 * the roots of microsoft, by the sha-256 of their subject public key info, with
 * the flags and the policy the root table of ci.dll gives them. ci.dll does not
 * give files under the last three the level of microsoft.
 */
static const struct {
  UCHAR Key[32];
  ULONG Flags;
  ULONG RootPolicy;
  UCHAR Level;
} g_microsoft_roots[] = {
  /* microsoft root certificate authority 2011. */
  {{
     0x02, 0x37, 0x6d, 0x09, 0x08, 0xac, 0x23, 0x04, 0x1c, 0xc7, 0xd6,
     0x66, 0xd9, 0xda, 0xf1, 0x92, 0x55, 0x4f, 0x7f, 0xc3, 0x63, 0x17,
     0xaa, 0x9c, 0xb8, 0x00, 0x90, 0x86, 0x16, 0xb2, 0x8a, 0xf8},
   0x80, 7, LEVEL_MICROSOFT},
  /* microsoft root certificate authority 2010. */
  {{
     0xc9, 0x90, 0x5b, 0x0e, 0xe0, 0x12, 0x02, 0x29, 0x3c, 0xa0, 0x26,
     0xe6, 0x4f, 0x08, 0x41, 0x24, 0x42, 0xc5, 0x50, 0x4c, 0x06, 0xe4,
     0x4c, 0xa7, 0xe9, 0x72, 0x6d, 0x61, 0xf2, 0x0e, 0x40, 0x89},
   0x802, 6, LEVEL_MICROSOFT},
  /* microsoft root certificate authority. */
  {{
     0xdf, 0x53, 0x0b, 0xac, 0x9f, 0xcd, 0x91, 0x4c, 0x25, 0x2c, 0x2f,
     0xbd, 0xce, 0xdd, 0xc6, 0x18, 0x3d, 0x4a, 0xe8, 0xc6, 0x80, 0xad,
     0x65, 0xf0, 0x3e, 0x20, 0x48, 0x61, 0xdd, 0x7b, 0x1c, 0x73},
   0x2, 5, LEVEL_MICROSOFT},
  /* microsoft root authority. */
  {{
     0x44, 0x62, 0xc1, 0x07, 0xc4, 0x85, 0xdd, 0x6a, 0x54, 0x43, 0xf5,
     0xe7, 0xa1, 0x60, 0x44, 0x16, 0x03, 0x4a, 0x37, 0x4c, 0x3f, 0x4d,
     0x10, 0x87, 0x5f, 0x1c, 0x37, 0x15, 0x02, 0x75, 0x63, 0xaf},
   0x2, 4, LEVEL_MICROSOFT},
  /* microsoft authenticode root authority. */
  {{
     0x85, 0xc4, 0xc9, 0xd9, 0x6a, 0xa2, 0xb0, 0x00, 0x3c, 0x7f, 0xf0,
     0xea, 0x1e, 0xcf, 0x61, 0xc1, 0x12, 0x20, 0x54, 0x51, 0x3d, 0x7c,
     0x8b, 0xb6, 0x63, 0x44, 0x49, 0xc9, 0xca, 0xac, 0x32, 0x8d},
   0x2, 3, LEVEL_MICROSOFT},
  /* microsoft code verification root. */
  {{
     0x29, 0x6b, 0x27, 0x40, 0x11, 0xcf, 0xcb, 0xaa, 0xf3, 0x37, 0xe9,
     0xd7, 0x95, 0x0e, 0x25, 0x6a, 0x65, 0x1a, 0xa5, 0x07, 0x1a, 0x24,
     0xe8, 0xa8, 0x39, 0x3e, 0x87, 0x24, 0x9b, 0x00, 0xd6, 0x2f},
   0x8, 8, LEVEL_AUTHENTICODE},
  /* microsoft ecc product root certificate authority 2018. */
  {{
     0x68, 0xde, 0xd9, 0xa2, 0x03, 0xff, 0x6e, 0x36, 0x7e, 0x12, 0xaa,
     0x49, 0x97, 0x7c, 0xd2, 0x00, 0xf7, 0x12, 0x7a, 0x80, 0x0f, 0xaa,
     0x6f, 0x85, 0x9f, 0x0b, 0xaf, 0xed, 0x82, 0x86, 0xa4, 0xfb},
   0x0, 18, LEVEL_AUTHENTICODE},
  /* microsoft identity verification root certificate authority 2020. */
  {{
     0xde, 0xdb, 0x13, 0xbc, 0xde, 0x23, 0x75, 0x99, 0x5a, 0x1c, 0x37,
     0xbd, 0x68, 0xa7, 0xc4, 0xa8, 0x2a, 0xf5, 0xcb, 0xb9, 0xc4, 0xdf,
     0x82, 0x1b, 0x62, 0xd5, 0x73, 0x30, 0x09, 0x02, 0x8f, 0x07},
   0x8000, 22, LEVEL_AUTHENTICODE},
};

/* the encoded certificate among the serialized elements of a Blob value. */
static BOOLEAN blob_certificate(const UCHAR *blob, ULONG size, const UCHAR **cert, ULONG *cert_size)
{
    for (ULONG at = 0; at + 12 <= size;) {
        ULONG id, length;
        memcpy(&id, blob + at, 4);
        memcpy(&length, blob + at + 8, 4);
        if (length > size - at - 12)
            return FALSE;
        if (id == CERT_CERT_PROP_ID) {
            *cert = blob + at + 12;
            *cert_size = length;
            return TRUE;
        }
        at += 12 + length;
    }
    return FALSE;
}

static BOOLEAN extract_cn(const TLV *name, const UCHAR **ptr, USHORT *len,
                          UCHAR *tag);

/* a certificate the code verification root of microsoft signed. */
static BOOLEAN code_verified(const CERT *c)
{
  static const char root[] = "Microsoft Code Verification Root";
  const UCHAR *name;
  USHORT length;
  UCHAR tag;
  if (!extract_cn(&c->Issuer, &name, &length, &tag) ||
      length != sizeof(root) - 1 || memcmp(name, root, length) ||
      c->Signature.Length < 2 || c->Signature.Content[0])
    return FALSE;
  DER d = {g_code_verification_key, sizeof(g_code_verification_key)};
  TLV key;
  return der_take(&d, 0x30, &key) &&
         verify(&key, &c->Algorithm, c->Tbs.Start, c->Tbs.Total,
                c->Signature.Content + 1, c->Signature.Length - 1, nullptr);
}

static void copy_key(const UCHAR *key, SIZE_T size, PUCHAR *out,
                     PULONG out_size)
{
  if (!out || !out_size || !size)
    return;
  *out = ExAllocatePool2(POOL_FLAG_PAGED, size, 'cSiC');
  if (!*out)
    return;
  memcpy(*out, key, size);
  *out_size = (ULONG)size;
}

/* the level of a root whose key ci.dll knows, or none. */
static UCHAR known_root_level(const CERT *root, PULONG out_flags,
                              PULONG out_root_policy)
{
  UCHAR hash[MIME_HASH_MAX_DIGEST];
  mime_hash(&mime_sha256, root->KeyInfo.Start, root->KeyInfo.Total, hash);
  for (ULONG m = 0; m < RTL_NUMBER_OF(g_microsoft_roots); m++) {
    if (memcmp(hash, g_microsoft_roots[m].Key,
               sizeof(g_microsoft_roots[m].Key)))
      continue;
    if (out_flags)
      *out_flags = g_microsoft_roots[m].Flags;
    if (out_root_policy)
      *out_root_policy = g_microsoft_roots[m].RootPolicy;
    return g_microsoft_roots[m].Level;
  }
  return 0;
}

/* the level of the root that issued the top of a chain: microsoft, another root of the machine, or none. */
static UCHAR root_level_ex(const CERT *top, PUCHAR *root_spki, PULONG root_spki_size, PULONG out_flags,
                           PULONG out_root_policy)
{
    if (root_spki)
        *root_spki = nullptr;
    if (root_spki_size)
        *root_spki_size = 0;
    if (out_flags)
        *out_flags = ROOT_FLAGS_OTHER;
    if (out_root_policy)
        *out_root_policy = 1; /* MINCRYPT_KNOWN_ROOT_NONE */
    static const PCWSTR stores[] = {L"ROOT", L"AuthRoot"};
    UCHAR level = 0;
    UCHAR *blob = ExAllocatePool2(POOL_FLAG_PAGED, 16384, 'cSiC');
    if (!blob)
        return 0;
    for (ULONG s = 0; s < RTL_NUMBER_OF(stores) && !level; s++) {
        WCHAR path[160];
        _snwprintf(path, RTL_NUMBER_OF(path), STORES L"%ls\\Certificates", stores[s]);
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, path);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        HANDLE key;
        if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ_, &oa)))
            continue;
        KEY_BASIC_INFORMATION_ info;
        ULONG returned;
        for (ULONG i = 0; !level && NT_SUCCESS(ZwEnumerateKey(key, i, 0, &info, sizeof(info) - 2, &returned)); i++) {
            WCHAR thumb[64] = {};
            ULONG chars = info.NameLength / sizeof(WCHAR) < 63 ? info.NameLength / sizeof(WCHAR) : 63;
            memcpy(thumb, info.Name, chars * sizeof(WCHAR));
            WCHAR entry[240];
            _snwprintf(entry, RTL_NUMBER_OF(entry), L"%ls\\%ls", path, thumb);
            ULONG type, length = 16384;
            const UCHAR *der;
            ULONG der_size;
            CERT root;
            if (!NT_SUCCESS(CmQueryValue(entry, L"Blob", &type, blob, &length)) ||
                !blob_certificate(blob, length, &der, &der_size) || !cert_parse(der, der_size, &root) ||
                !same(&root.Subject, &top->Issuer) || !signed_by(top, &root))
                continue;
            level = known_root_level(&root, out_flags, out_root_policy);
            if (!level)
              level = LEVEL_AUTHENTICODE;
            copy_key(root.KeyInfo.Start, root.KeyInfo.Total, root_spki, root_spki_size);
        }
        ZwClose(key);
    }
    ExFreePool(blob);
    if (!level && code_verified(top)) {
        level = LEVEL_AUTHENTICODE;
        if (out_flags)
            *out_flags = 0x8;
        if (out_root_policy)
            *out_root_policy = 8;
        copy_key(g_code_verification_key, sizeof(g_code_verification_key), root_spki, root_spki_size);
    }
    return level;
}

/* the same for a root the signature brings along, which has to be known. */
static UCHAR own_root_level(const CERT *certs, ULONG count, const CERT *top,
                            PUCHAR *root_spki, PULONG root_spki_size,
                            PULONG out_flags, PULONG out_root_policy)
{
  for (ULONG i = 0; i < count; i++) {
    const CERT *root = &certs[i];
    if (!same(&root->Subject, &root->Issuer) ||
        !same(&root->Subject, &top->Issuer) || !signed_by(top, root))
      continue;
    UCHAR level = known_root_level(root, out_flags, out_root_policy);
    if (level) {
      copy_key(root->KeyInfo.Start, root->KeyInfo.Total, root_spki,
               root_spki_size);
      return level;
    }
  }
  return 0;
}

/* changes with every certificate added to, changed in or taken from them. */
static ULONG64 root_stores_stamp(void)
{
  return CmChildrenStamp(STORES L"ROOT\\Certificates") * 31 +
         CmChildrenStamp(STORES L"AuthRoot\\Certificates");
}

/* the cross certificate microsoft gave the root that issued a certificate. */
static CERT *cross_certificate(CERT *certs, ULONG count, const CERT *top)
{
  for (ULONG i = 0; i < count; i++)
    if (same(&certs[i].Subject, &top->Issuer) && code_verified(&certs[i]) &&
        signed_by(top, &certs[i]))
      return &certs[i];
  return nullptr;
}

static BOOLEAN root_accepted(ULONG flags, ULONG roots)
{
  return roots == ANY_ROOT || (flags & roots) != 0;
}

/* the flags of the roots ci.dll takes for the policy a caller asks for. */
static ULONG accepted_roots(ULONG policy_flags, UCHAR level)
{
  if (!(policy_flags & 7u))
    return ANY_ROOT;
  ULONG roots = 0x2Au;
  if (policy_flags & 4u)
    roots = 0x2u;
  else if (policy_flags & 2u)
    roots = 0x6Fu;
  if ((policy_flags & 0x20u) || level == 2 || level == 3 || level == 7)
    roots |= 0xA4FFu;
  return roots;
}

/* A trusted root can terminate a chain before a cross-signed issuer. */
static UCHAR build_trusted_chain(CERT *certs, ULONG cert_count, CERT *leaf, CERT **chain, ULONG max_chain,
                                 ULONG *out_chain_count, PUCHAR *root_spki, PULONG root_spki_size, PULONG out_flags,
                                 PULONG out_root_policy)
{
    CERT *top = leaf;
    CERT *visited[16];
    ULONG n = 0;
    visited[n++] = leaf;
    if (chain && max_chain)
        chain[0] = leaf;
    for (ULONG depth = 0; depth <= cert_count; depth++) {
        UCHAR level = root_level_ex(top, root_spki, root_spki_size, out_flags, out_root_policy);
        if (!level)
          level = own_root_level(certs, cert_count, top, root_spki, root_spki_size, out_flags, out_root_policy);
        if (level) {
            /* windows goes on to the root of microsoft when there is a way. */
            CERT *cross = out_flags && *out_flags == ROOT_FLAGS_OTHER ? cross_certificate(certs, cert_count, top)
                                                                      : nullptr;
            if (cross) {
                if (root_spki && *root_spki)
                    ExFreePool(*root_spki);
                level = root_level_ex(cross, root_spki, root_spki_size, out_flags, out_root_policy);
                if (chain && n < max_chain)
                    chain[n] = cross;
                n++;
            }
            if (out_chain_count)
                *out_chain_count = n < max_chain ? n : max_chain;
            return level;
        }
        if (same(&top->Subject, &top->Issuer) || n >= RTL_NUMBER_OF(visited))
            break;
        CERT *up = nullptr;
        for (ULONG i = 0; i < cert_count && !up; i++) {
            if (&certs[i] == top || !same(&certs[i].Subject, &top->Issuer) ||
                same(&certs[i].Subject, &certs[i].Issuer))
                continue;
            BOOLEAN seen = FALSE;
            for (ULONG j = 0; j < n; j++)
                if (visited[j] == &certs[i])
                    seen = TRUE;
            if (!seen)
                up = &certs[i];
        }
        if (!up || !signed_by(top, up))
            break;
        top = up;
        visited[n] = top;
        if (chain && n < max_chain)
            chain[n] = top;
        n++;
    }
    if (out_chain_count)
        *out_chain_count = 0;
    return 0;
}

/* ------------------------------------------------------------------ the file */

/* the digest last taken, a check often needs the same one again. */
typedef struct DIGEST {
  const MimeHashAlg *Alg;
  UCHAR Value[MIME_HASH_MAX_DIGEST];
} DIGEST;

typedef struct IMAGE {
    HANDLE File;
    LONG64 Size;
    ULONG ChecksumAt, DirectoryAt, SignatureAt, SignatureSize;
    DIGEST *Last;
} IMAGE;

static NTSTATUS read_at(HANDLE file, LONG64 offset, void *buffer, ULONG length)
{
    IO_STATUS_BLOCK io = {};
    LARGE_INTEGER at = {.QuadPart = offset};
    NTSTATUS status = ZwReadFile(file, nullptr, nullptr, nullptr, &io, buffer, length, &at, nullptr);
    if (NT_SUCCESS(status) && io.Information != length)
        status = STATUS_END_OF_FILE;
    return status;
}

/* where the headers of a pe keep the checksum and the certificate table, and where that table is. */
static BOOLEAN image_layout(IMAGE *m)
{
    UCHAR head[1024];
    if (m->Size < (LONG64)sizeof(head) || !NT_SUCCESS(read_at(m->File, 0, head, sizeof(head))) || head[0] != 'M' ||
        head[1] != 'Z')
        return FALSE;
    ULONG pe;
    memcpy(&pe, head + 0x3c, 4);
    if (pe > sizeof(head) - 0xa8 || memcmp(head + pe, "PE\0\0", 4))
        return FALSE;
    ULONG optional = pe + 24;
    USHORT magic;
    memcpy(&magic, head + optional, 2);
    ULONG directories = optional + (magic == 0x20b ? 112 : 96);
    if (directories + 5 * 8 > sizeof(head))
        return FALSE;
    m->ChecksumAt = optional + 64;
    m->DirectoryAt = directories + 4 * 8;
    memcpy(&m->SignatureAt, head + m->DirectoryAt, 4);
    memcpy(&m->SignatureSize, head + m->DirectoryAt + 4, 4);
    return TRUE;
}

static void hash_update(const MimeHashAlg *alg, MimeHashCtx *ctx,
                        const UCHAR *data, ULONG length)
{
  while (length) {
    ULONG n = length < TURN_BYTES ? length : TURN_BYTES;
    TURN turn = begin_turn();

    alg->update(ctx, data, n);
    end_turn(turn);
    data += n;
    length -= n;
  }
}

/* the authenticode hash: the file but its checksum, its certificate entry and the table itself. */
static BOOLEAN image_hash(const IMAGE *m, const MimeHashAlg *alg, UCHAR *out)
{
    if (m->Last && m->Last->Alg == alg) {
      memcpy(out, m->Last->Value, alg->digest_size);
      return TRUE;
    }
    UCHAR *buffer = ExAllocatePool2(POOL_FLAG_PAGED, CHUNK, 'cSiC');
    MimeHashCtx *ctx = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(MimeHashCtx), 'cSiC');
    BOOLEAN ok = buffer && ctx;
    if (ok)
        alg->init(ctx);
    LONG64 sig_at = m->SignatureSize ? (LONG64)m->SignatureAt : m->Size;
    LONG64 sig_end = m->SignatureSize ? (LONG64)m->SignatureAt + m->SignatureSize : m->Size;
    LONG64 ranges[4][2] = {{0, m->ChecksumAt},
                           {m->ChecksumAt + 4, m->DirectoryAt},
                           {m->DirectoryAt + 8, sig_at},
                           {sig_end, m->Size}};
    for (ULONG r = 0; ok && r < 4; r++) {
        for (LONG64 at = ranges[r][0]; ok && at < ranges[r][1];) {
            ULONG n = ranges[r][1] - at < CHUNK ? (ULONG)(ranges[r][1] - at) : CHUNK;
            ok = NT_SUCCESS(read_at(m->File, at, buffer, n));
            if (ok)
                hash_update(alg, ctx, buffer, n);
            at += n;
        }
    }
    if (ok)
        alg->final(ctx, out);
    if (ok && m->Last) {
      m->Last->Alg = alg;
      memcpy(m->Last->Value, out, alg->digest_size);
    }
    if (buffer)
        ExFreePool(buffer);
    if (ctx)
        ExFreePool(ctx);
    return ok;
}

/* ------------------------------------------------------------------ the signature */

/*
 * the level an authenticode signature gives a file and the sha-256 of its signer's tbs certificate: the hash of the
 * image, the digest of the signed attributes, the signer's signature, the chain to a root of the machine.
 */
static UCHAR signature_level(IMAGE *m, UCHAR *thumbprint)
{
    if (!m->SignatureSize || m->SignatureSize > MAX_SIGNATURE || m->SignatureSize < 8 ||
        (LONG64)m->SignatureAt + m->SignatureSize > m->Size)
        return 0;
    UCHAR *table = ExAllocatePool2(POOL_FLAG_PAGED, m->SignatureSize, 'cSiC');
    CERT *certs = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'cSiC');
    UCHAR level = 0;
    if (!table || !certs || !NT_SUCCESS(read_at(m->File, m->SignatureAt, table, m->SignatureSize)))
        goto done;
    ULONG length;
    USHORT revision, type;
    memcpy(&length, table, 4);
    memcpy(&revision, table + 4, 2);
    memcpy(&type, table + 6, 2);
    if (length > m->SignatureSize || length < 8 || type != 2 /* WIN_CERT_TYPE_PKCS_SIGNED_DATA */)
        goto done;
    DER d = {table + 8, length - 8}, x;
    TLV info, oid, explicit, sd, version, algorithms, content, certificates, signers = {}, t;
    if (!der_take(&d, 0x30, &info))
        goto done;
    x = der_of(&info);
    if (!der_take(&x, 0x06, &oid) || !der_take(&x, 0xa0, &explicit))
        goto done;
    x = der_of(&explicit);
    if (!der_take(&x, 0x30, &sd))
        goto done;
    x = der_of(&sd);
    if (!der_take(&x, 0x02, &version) || !der_take(&x, 0x31, &algorithms) || !der_take(&x, 0x30, &content))
        goto done;
    memset(&certificates, 0, sizeof(certificates));
    while (der_next(&x, &t)) {
        if (t.Tag == 0xa0)
            certificates = t;
        else if (t.Tag == 0x31)
            signers = t;
    }
    if (!certificates.Start || signers.Tag != 0x31)
        goto done;

    /* the indirect data: the hash of the image it was signed for. */
    DER c = der_of(&content);
    TLV ctype, wrapped, indirect, attribute, digest_info, digest_alg, digest;
    if (!der_take(&c, 0x06, &ctype) || !der_take(&c, 0xa0, &wrapped))
        goto done;
    c = der_of(&wrapped);
    if (!der_take(&c, 0x30, &indirect))
        goto done;
    c = der_of(&indirect);
    if (!der_take(&c, 0x30, &attribute) || !der_take(&c, 0x30, &digest_info))
        goto done;
    c = der_of(&digest_info);
    if (!der_take(&c, 0x30, &digest_alg) || !der_take(&c, 0x04, &digest))
        goto done;
    const MimeHashAlg *alg = hash_of(&digest_alg);
    UCHAR hash[MIME_HASH_MAX_DIGEST];
    if (!alg || digest.Length != alg->digest_size || !image_hash(m, alg, hash) ||
        memcmp(hash, digest.Content, digest.Length))
        goto done;

    /* the certificates. */
    ULONG count = 0;
    DER list = der_of(&certificates);
    while (count < 16 && der_next(&list, &t))
        if (t.Tag == 0x30 && cert_parse(t.Start, t.Total, &certs[count]))
            count++;

    /* the signer: its certificate, the digest of the signed attributes and their signature. */
    DER s = der_of(&signers);
    TLV signer, sv, issuer_serial, salg, attributes, ealg, signature;
    if (!der_take(&s, 0x30, &signer))
        goto done;
    s = der_of(&signer);
    if (!der_take(&s, 0x02, &sv) || !der_take(&s, 0x30, &issuer_serial) || !der_take(&s, 0x30, &salg) ||
        !der_take(&s, 0xa0, &attributes) || !der_take(&s, 0x30, &ealg) || !der_take(&s, 0x04, &signature))
        goto done;
    DER is = der_of(&issuer_serial);
    TLV issuer, serial;
    if (!der_take(&is, 0x30, &issuer) || !der_take(&is, 0x02, &serial))
        goto done;
    CERT *leaf = nullptr;
    for (ULONG i = 0; i < count && !leaf; i++)
        if (same(&certs[i].Issuer, &issuer) && same(&certs[i].Serial, &serial))
            leaf = &certs[i];
    const MimeHashAlg *salgo = hash_of(&salg);
    if (!leaf || !salgo)
        goto done;
    UCHAR content_hash[MIME_HASH_MAX_DIGEST];
    mime_hash(salgo, indirect.Content, indirect.Length, content_hash);
    BOOLEAN matched = FALSE;
    DER attrs = der_of(&attributes);
    TLV a;
    while (der_take(&attrs, 0x30, &a)) {
        DER ad = der_of(&a), values;
        TLV aoid, set, value;
        if (!der_take(&ad, 0x06, &aoid) || !oid_is(&aoid, OID_MESSAGE_DIGEST, sizeof(OID_MESSAGE_DIGEST)) ||
            !der_take(&ad, 0x31, &set))
            continue;
        values = der_of(&set);
        matched = der_take(&values, 0x04, &value) && value.Length == salgo->digest_size &&
                  !memcmp(value.Content, content_hash, value.Length);
    }
    if (!matched)
        goto done;
    /* the signed attributes are signed as a set, the tag their implicit context tag stands for. */
    UCHAR *set = ExAllocatePool2(POOL_FLAG_PAGED, attributes.Total, 'cSiC');
    if (!set)
        goto done;
    memcpy(set, attributes.Start, attributes.Total);
    set[0] = 0x31;
    BOOLEAN good = verify(&leaf->KeyInfo, &ealg, set, attributes.Total, signature.Content, signature.Length, salgo);
    ExFreePool(set);
    if (!good)
        goto done;

    /* the chain within the signature, stopping at the first trusted root in ROOT/AuthRoot. */
    level = build_trusted_chain(certs, count, leaf, nullptr, 0, nullptr, nullptr, nullptr, nullptr, nullptr);
    if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_TCB, sizeof(OID_WINDOWS_TCB)))
        level = LEVEL_WINDOWS_TCB;
    else if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_COMPONENT, sizeof(OID_WINDOWS_COMPONENT)))
        level = LEVEL_WINDOWS;
    if (level)
        mime_hash(&mime_sha256, leaf->Tbs.Start, leaf->Tbs.Total, thumbprint);
done:
    if (table)
        ExFreePool(table);
    if (certs)
        ExFreePool(certs);
    return level;
}

/* ------------------------------------------------------------------ the cache */

/* the identity of a file and the state its level was taken in. */
static NTSTATUS file_state(HANDLE file, SIGNING_ENTRY *e)
{
    IO_STATUS_BLOCK io;
    FILE_BASIC_INFORMATION basic;
    FILE_STANDARD_INFORMATION standard;
    LARGE_INTEGER id;
    NTSTATUS status = ZwQueryInformationFile(file, &io, &id, sizeof(id), FileInternalInformation);
    if (NT_SUCCESS(status))
        status = ZwQueryInformationFile(file, &io, &basic, sizeof(basic), FileBasicInformation);
    if (NT_SUCCESS(status))
        status = ZwQueryInformationFile(file, &io, &standard, sizeof(standard), FileStandardInformation);
    if (NT_SUCCESS(status)) {
        e->FileId = id;
        e->Created = basic.CreationTime;
        e->Changed = basic.ChangeTime;
        e->LastWrite = basic.LastWriteTime;
        e->Size = standard.EndOfFile;
    }
    return status;
}

static NTSTATUS file_handle(HANDLE handle, ACCESS_MASK *granted)
{
    PVOID object;
    NTSTATUS status = ObReferenceHandle(handle, IoFileObjectTypeObject, UserMode, &object, granted);
    if (NT_SUCCESS(status))
        ObDereferenceObject(object);
    return status;
}

void SeForgetSigningLevel(ULONG64 file_id)
{
    if (!__atomic_load_n(&g_entries, __ATOMIC_ACQUIRE))
        return;
    SIGNING_ENTRY *gone = nullptr;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    for (SIGNING_ENTRY **link = &g_entries; *link;) {
        SIGNING_ENTRY *e = *link;
        if ((ULONG64)e->FileId.QuadPart == file_id) {
            *link = e->Next;
            e->Next = gone;
            gone = e;
        } else {
            link = &e->Next;
        }
    }
    KeReleaseSpinLock(&g_lock, irql);
    while (gone) {
        SIGNING_ENTRY *next = gone->Next;
        ExFreePool(gone);
        gone = next;
    }
}

static SIGNING_ENTRY *find_entry(const LARGE_INTEGER *id)
{
    for (SIGNING_ENTRY *e = g_entries; e; e = e->Next)
        if (e->FileId.QuadPart == id->QuadPart)
            return e;
    return nullptr;
}

/*
 * a level is set only for the files given, with flag 4 whatever else is set; without it
 * the call is refused, flag 2 and an empty list are wrong parameters, a handle that may write the file is refused. a
 * file signed for microsoft gets level 8 and the sha-256 of the signer's tbs certificate as thumbprint, an unsigned one
 * level 2 and none.
 */
NTSTATUS NTAPI NtSetCachedSigningLevel(ULONG flags, UCHAR input_level, PHANDLE sources, ULONG count, HANDLE target)
{
    if (!count || !sources || (flags & 2))
        return STATUS_INVALID_PARAMETER;
    /* measured: without flag 4 it is refused, and the other flags are let through. */
    if (!(flags & SIGNING_FLAG_CACHE))
        return STATUS_ACCESS_DENIED;
    ACCESS_MASK granted = 0;
    NTSTATUS status = file_handle(target, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (granted & GENERIC_WRITE_)
        granted |= FILE_WRITE_DATA_;
    if (granted & (GENERIC_READ_ | GENERIC_ALL_))
        granted |= FILE_READ_DATA_;
    if (granted & (FILE_WRITE_DATA_ | FILE_APPEND_DATA_ | GENERIC_ALL_))
        return STATUS_WRITABLE_;
    if (!(granted & FILE_READ_DATA_))
        return STATUS_ACCESS_DENIED;
    SIGNING_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), 'cSiC');
    if (!e)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(e, 0, sizeof(*e));
    e->AttributesWritable = (granted & FILE_WRITE_ATTRIBUTES_) != 0;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    status = file_state(target, e);
    if (NT_SUCCESS(status)) {
        IMAGE m = {target, e->Size.QuadPart};
        UCHAR level = image_layout(&m) ? signature_level(&m, e->Thumbprint) : 0;
        e->HasThumbprint = level != 0;
        e->Level = level ? level : LEVEL_UNSIGNED_CACHED;
        e->SignatureType = level ? (level >= LEVEL_WINDOWS ? 7 : 2) : 0;
    }
    thread->PreviousMode = mode;
    if (!NT_SUCCESS(status)) {
        ExFreePool(e);
        return status;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    SIGNING_ENTRY *old = find_entry(&e->FileId);
    if (old) {
        old->Created = e->Created;
        old->Changed = e->Changed;
        old->LastWrite = e->LastWrite;
        old->AttributesWritable = e->AttributesWritable;
        old->Size = e->Size;
        old->Level = e->Level;
        old->SignatureType = e->SignatureType;
        old->HasThumbprint = e->HasThumbprint;
        memcpy(old->Thumbprint, e->Thumbprint, sizeof(e->Thumbprint));
    } else {
        e->Next = g_entries;
        g_entries = e;
        e = nullptr;
    }
    KeReleaseSpinLock(&g_lock, irql);
    if (e)
        ExFreePool(e);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetCachedSigningLevel2(ULONG flags, UCHAR input_level,
                                        PHANDLE sources, ULONG count,
                                        HANDLE target, PVOID extra)
{
  if (extra && KeGetPreviousMode() == UserMode) {
    ULONG size = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&size, extra, sizeof(size))))
      return STATUS_ACCESS_VIOLATION;
    if (size < sizeof(ULONG))
      return STATUS_INVALID_PARAMETER;
  }
  return NtSetCachedSigningLevel(flags, input_level, sources, count, target);
}

NTSTATUS NTAPI NtCompareSigningLevels(UCHAR first, UCHAR second)
{
  if (first > 15 || second > 15)
    return STATUS_INVALID_PARAMETER;
  return first >= second ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
}

/* the level cached for a file, if it was not written since. */
static NTSTATUS cached_level(HANDLE file, SIGNING_ENTRY *found)
{
    SIGNING_ENTRY now = {};
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    NTSTATUS status = file_state(file, &now);
    thread->PreviousMode = mode;
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN valid = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    SIGNING_ENTRY *e = find_entry(&now.FileId);
    /* a file written since its level was taken has none. */
    if (e && e->Created.QuadPart == now.Created.QuadPart && e->Changed.QuadPart == now.Changed.QuadPart &&
        e->LastWrite.QuadPart == now.LastWrite.QuadPart && e->Size.QuadPart == now.Size.QuadPart) {
        *found = *e;
        valid = TRUE;
    }
    KeReleaseSpinLock(&g_lock, irql);
    return valid ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI NtGetCachedSigningLevel(HANDLE file, PULONG flags, PUCHAR level, PUCHAR thumbprint,
                                       PULONG thumbprint_size, PULONG algorithm)
{
    ACCESS_MASK granted;
    NTSTATUS status = file_handle(file, &granted);
    if (!NT_SUCCESS(status))
        return status;
    SIGNING_ENTRY found = {};
    status = cached_level(file, &found);
    if (!NT_SUCCESS(status))
        return status;
    ULONG room = 0, value = CACHE_FLAGS | (!found.HasThumbprint && found.AttributesWritable ? 0x4000 : 0);
    if (thumbprint_size && !NT_SUCCESS(KiCopyFromUser(&room, thumbprint_size, sizeof(room))))
        return STATUS_ACCESS_VIOLATION;
    ULONG size = found.HasThumbprint ? sizeof(found.Thumbprint) : 0, alg = found.HasThumbprint ? CALG_SHA_256_ : 0;
    if (size && thumbprint_size && room < size) {
        KiCopyToUser(thumbprint_size, &size, sizeof(size));
        return STATUS_BUFFER_TOO_SMALL;
    }
    if ((flags && !NT_SUCCESS(KiCopyToUser(flags, &value, sizeof(value)))) ||
        (level && !NT_SUCCESS(KiCopyToUser(level, &found.Level, sizeof(found.Level)))) ||
        (thumbprint_size && !NT_SUCCESS(KiCopyToUser(thumbprint_size, &size, sizeof(size)))) ||
        (algorithm && !NT_SUCCESS(KiCopyToUser(algorithm, &alg, sizeof(alg)))) ||
        (size && thumbprint && !NT_SUCCESS(KiCopyToUser(thumbprint, found.Thumbprint, size))))
        return STATUS_ACCESS_VIOLATION;
    return STATUS_SUCCESS;
}

/* the cached level of a file object, for a driver: its flags and level, the thumbprint when there is room for it. */
NTSTATUS NTAPI SeGetCachedSigningLevel(PFILE_OBJECT file, PULONG flags, PUCHAR level, PUCHAR thumbprint,
                                       PULONG thumbprint_size, PULONG algorithm)
{
    if (!file || !flags || !level)
        return STATUS_INVALID_PARAMETER;
    HANDLE h;
    NTSTATUS status = ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0, IoFileObjectTypeObject, KernelMode,
                                            &h);
    if (!NT_SUCCESS(status))
        return status;
    SIGNING_ENTRY found = {};
    status = cached_level(h, &found);
    ZwClose(h);
    if (!NT_SUCCESS(status))
        return status;
    ULONG size = found.HasThumbprint ? sizeof(found.Thumbprint) : 0;
    if (size && thumbprint_size && *thumbprint_size < size) {
        *thumbprint_size = size;
        return STATUS_BUFFER_TOO_SMALL;
    }
    *flags = CACHE_FLAGS | (!found.HasThumbprint && found.AttributesWritable ? 0x4000 : 0);
    *level = found.Level;
    if (thumbprint_size)
        *thumbprint_size = size;
    if (algorithm)
        *algorithm = found.HasThumbprint ? CALG_SHA_256_ : 0;
    if (size && thumbprint)
        memcpy(thumbprint, found.Thumbprint, size);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ CiValidateFileObject */

#define CI_CHAIN_TAG 0x72634943u /* 'CIcr' */
#define STATUS_INVALID_IMAGE_HASH_ ((NTSTATUS)0xC0000428L)

static BOOLEAN extract_cn(const TLV *name, const UCHAR **ptr, USHORT *len, UCHAR *tag)
{
    DER seq = der_of(name);
    TLV rdn;
    while (der_take(&seq, 0x31, &rdn)) {
        DER r = der_of(&rdn);
        TLV atv;
        while (der_take(&r, 0x30, &atv)) {
            DER a = der_of(&atv);
            TLV oid, val;
            if (der_take(&a, 0x06, &oid) && oid_is(&oid, OID_COMMON_NAME, sizeof(OID_COMMON_NAME)) &&
                der_next(&a, &val) && val.Length <= 0xFFFF) {
                *ptr = val.Content;
                *len = (USHORT)val.Length;
                *tag = val.Tag;
                return TRUE;
            }
        }
    }
    return FALSE;
}

static ULONG parse_2digits(const UCHAR *p)
{
    return (ULONG)(p[0] - '0') * 10 + (ULONG)(p[1] - '0');
}

static BOOLEAN parse_x509_time(const TLV *t, LARGE_INTEGER *out)
{
    BOOLEAN NTAPI RtlTimeFieldsToTime(PTIME_FIELDS fields, PLARGE_INTEGER time);
    TIME_FIELDS tf = {};
    const UCHAR *p = t->Content;
    if (t->Tag == 0x17 && t->Length >= 13) { /* UTCTime: YYMMDDHHMMSSZ */
        ULONG yy = parse_2digits(p);
        tf.Year = (SHORT)(yy >= 50 ? 1900 + yy : 2000 + yy);
        p += 2;
    } else if (t->Tag == 0x18 && t->Length >= 15) { /* GeneralizedTime: YYYYMMDDHHMMSSZ */
        tf.Year = (SHORT)(parse_2digits(p) * 100 + parse_2digits(p + 2));
        p += 4;
    } else {
        return FALSE;
    }
    tf.Month = (SHORT)parse_2digits(p);
    tf.Day = (SHORT)parse_2digits(p + 2);
    tf.Hour = (SHORT)parse_2digits(p + 4);
    tf.Minute = (SHORT)parse_2digits(p + 6);
    tf.Second = (SHORT)parse_2digits(p + 8);
    return RtlTimeFieldsToTime(&tf, out);
}

static ULONG collect_ekus(const CERT *c, TLV *out, ULONG max)
{
    ULONG n = 0;
    if (!c->Extensions.Start)
        return 0;
    DER d = der_of(&c->Extensions);
    TLV seq, ext;
    if (!der_take(&d, 0x30, &seq))
        return 0;
    DER list = der_of(&seq);
    while (der_take(&list, 0x30, &ext)) {
        DER e = der_of(&ext);
        TLV oid, t, value, purposes, purpose;
        if (!der_take(&e, 0x06, &oid) || !oid_is(&oid, OID_EKU, sizeof(OID_EKU)) || !der_next(&e, &t))
            continue;
        value = t;
        if (t.Tag == 0x01 && !der_next(&e, &value))
            continue;
        DER inner = der_of(&value);
        if (value.Tag != 0x04 || !der_take(&inner, 0x30, &purposes))
            continue;
        DER uses = der_of(&purposes);
        while (n < max && der_take(&uses, 0x06, &purpose))
            out[n++] = purpose;
    }
    return n;
}

static void cache_signing_entry(const SIGNING_ENTRY *entry)
{
    SIGNING_ENTRY *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy), 'cSiC');
    if (!copy)
        return;
    *copy = *entry;
    copy->Next = nullptr;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_lock);
    SIGNING_ENTRY *old = find_entry(&copy->FileId);
    if (old) {
        old->Created = copy->Created;
        old->Changed = copy->Changed;
        old->LastWrite = copy->LastWrite;
        old->AttributesWritable = copy->AttributesWritable;
        old->Size = copy->Size;
        old->Level = copy->Level;
        old->SignatureType = copy->SignatureType;
        old->HasThumbprint = copy->HasThumbprint;
        memcpy(old->Thumbprint, copy->Thumbprint, sizeof(copy->Thumbprint));
    } else {
        copy->Next = g_entries;
        g_entries = copy;
        copy = nullptr;
    }
    KeReleaseSpinLock(&g_lock, irql);
    if (copy)
        ExFreePool(copy);
}

static NTSTATUS build_policy_info(CERT *chain[], ULONG chain_count,
                                  const UCHAR *root_spki, ULONG root_spki_size,
                                  const UCHAR *signer_policy,
                                  ULONG signer_policy_size, ULONG pi_flags,
                                  ULONG root_policy, PVOID policy_out)
{
    CERT *leaf = chain[0];
    TLV ekus[16];
    ULONG eku_count = collect_ekus(leaf, ekus, 16);
    ULONG pubkey_count = chain_count + (root_spki ? 1 : 0);

    SIZE_T payload = (SIZE_T)(eku_count + pubkey_count) * sizeof(CI_BLOB_) + 8;
    for (ULONG i = 0; i < eku_count; i++)
        payload += (ekus[i].Length + 3) & ~(SIZE_T)3;
    for (ULONG i = 0; i < chain_count; i++)
        payload += (chain[i]->KeyInfo.Total + 3) & ~(SIZE_T)3;
    if (root_spki)
        payload += (root_spki_size + 3) & ~(SIZE_T)3;
    if (signer_policy && signer_policy_size)
        payload += ((SIZE_T)signer_policy_size + 3) & ~(SIZE_T)3;
    payload += (SIZE_T)chain_count * sizeof(CI_CHAIN_MEMBER_);

    const UCHAR *subj_p[16] = {}, *iss_p[16] = {};
    USHORT subj_l[16] = {}, iss_l[16] = {};
    UCHAR subj_t[16] = {}, iss_t[16] = {};
    for (ULONG i = 0; i < chain_count; i++) {
        extract_cn(&chain[i]->Subject, &subj_p[i], &subj_l[i], &subj_t[i]);
        extract_cn(&chain[i]->Issuer, &iss_p[i], &iss_l[i], &iss_t[i]);
        payload += subj_l[i] + iss_l[i] + chain[i]->Whole.Total;
    }

    SIZE_T total = sizeof(CI_CHAIN_INFO_HEADER_) + payload;
    CI_CHAIN_INFO_HEADER_ *chain_hdr = ExAllocatePool2(POOL_FLAG_PAGED, total, CI_CHAIN_TAG);
    if (!chain_hdr)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(chain_hdr, 0, total);
    chain_hdr->BufferSize = (ULONG)total;
    chain_hdr->RootPolicy = root_policy;

    CI_BLOB_ *eku_arr = (CI_BLOB_ *)(chain_hdr + 1);
    CI_BLOB_ *pk_arr = eku_arr + eku_count;
    PUCHAR cursor = (PUCHAR)(pk_arr + pubkey_count);

    chain_hdr->PtrToEKUs = eku_arr;
    chain_hdr->NumberOfEKUs = eku_count;
    for (ULONG i = 0; i < eku_count; i++) {
        memcpy(cursor, ekus[i].Content, ekus[i].Length);
        eku_arr[i].Length = (ULONG)ekus[i].Length;
        eku_arr[i].Data = cursor;
        cursor += (ekus[i].Length + 3) & ~(SIZE_T)3;
    }

    chain_hdr->PtrToPublicKeys = pk_arr;
    chain_hdr->NumberOfPublicKeys = pubkey_count;
    for (ULONG i = 0; i < chain_count; i++) {
        memcpy(cursor, chain[i]->KeyInfo.Start, chain[i]->KeyInfo.Total);
        pk_arr[i].Length = (ULONG)chain[i]->KeyInfo.Total;
        pk_arr[i].Data = cursor;
        cursor += (chain[i]->KeyInfo.Total + 3) & ~(SIZE_T)3;
    }
    if (root_spki) {
        memcpy(cursor, root_spki, root_spki_size);
        pk_arr[chain_count].Length = root_spki_size;
        pk_arr[chain_count].Data = cursor;
        cursor += (root_spki_size + 3) & ~(SIZE_T)3;
    }
    if (signer_policy && signer_policy_size) {
        memcpy(cursor, signer_policy, signer_policy_size);
        chain_hdr->SignerPolicy.Length = signer_policy_size;
        chain_hdr->SignerPolicy.Data = cursor;
        cursor += ((SIZE_T)signer_policy_size + 3) & ~(SIZE_T)3;
    }

    cursor = (PUCHAR)(((ULONG_PTR)cursor + 7) & ~(ULONG_PTR)7);
    CI_CHAIN_MEMBER_ *members = (CI_CHAIN_MEMBER_ *)cursor;
    cursor += (SIZE_T)chain_count * sizeof(CI_CHAIN_MEMBER_);
    chain_hdr->PtrToCertChainMembers = members;
    chain_hdr->NumberOfCertChainMembers = chain_count;

    for (ULONG i = 0; i < chain_count; i++) {
        const MimeHashAlg *calg = hash_of(&chain[i]->Algorithm);
        if (!calg)
            calg = &mime_sha256;
        members[i].DigestId = calg_of(calg);
        members[i].DigestSize = (ULONG)calg->digest_size;
        mime_hash(calg, chain[i]->Tbs.Start, chain[i]->Tbs.Total, members[i].DigestBuffer);
        if (subj_l[i]) {
            memcpy(cursor, subj_p[i], subj_l[i]);
            members[i].SubjectName.Pointer = cursor;
            members[i].SubjectName.Length = subj_l[i];
            members[i].SubjectName.Tag = subj_t[i];
            cursor += subj_l[i];
        }
        if (iss_l[i]) {
            memcpy(cursor, iss_p[i], iss_l[i]);
            members[i].IssuerName.Pointer = cursor;
            members[i].IssuerName.Length = iss_l[i];
            members[i].IssuerName.Tag = iss_t[i];
            cursor += iss_l[i];
        }
        memcpy(cursor, chain[i]->Whole.Start, chain[i]->Whole.Total);
        members[i].Certificate.Length = (ULONG)chain[i]->Whole.Total;
        members[i].Certificate.Data = cursor;
        cursor += chain[i]->Whole.Total;
    }

    CI_POLICY_INFO_ pi = {};
    pi.StructSize = sizeof(pi);
    pi.VerificationStatus = STATUS_SUCCESS;
    pi.Flags = pi_flags;
    pi.CertChainInfo = chain_hdr;
    DER val_d = der_of(&leaf->Validity);
    TLV nb, na;
    if (der_next(&val_d, &nb) && der_next(&val_d, &na)) {
        parse_x509_time(&nb, &pi.NotBeforeTime);
        parse_x509_time(&na, &pi.NotAfterTime);
    }
    memcpy(policy_out, &pi, sizeof(pi));
    return STATUS_SUCCESS;
}

static NTSTATUS verify_pkcs9_countersign(const TLV *cs_si,
                                         const TLV *outer_sig,
                                         CERT *outer_certs,
                                         ULONG outer_cert_count,
                                         PVOID tsa_policy_out,
                                         PLARGE_INTEGER signing_time,
                                         PULONG fail_flags)
{
  DER si_d = der_of(cs_si);
  TLV siv, is_t, salg, sattrs, ealg, tsig;
  if (!der_take(&si_d, 0x02, &siv) || !der_take(&si_d, 0x30, &is_t) ||
      !der_take(&si_d, 0x30, &salg) || !der_take(&si_d, 0xa0, &sattrs) ||
      !der_take(&si_d, 0x30, &ealg) || !der_take(&si_d, 0x04, &tsig)) {
    *fail_flags |= 0x50000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }

  DER isd = der_of(&is_t);
  TLV iss, ser;
  CERT *tleaf = nullptr;
  if (der_take(&isd, 0x30, &iss) && der_take(&isd, 0x02, &ser)) {
    for (ULONG i = 0; i < outer_cert_count && !tleaf; i++) {
      if (same(&outer_certs[i].Issuer, &iss) &&
          same(&outer_certs[i].Serial, &ser))
        tleaf = &outer_certs[i];
    }
  }
  if (!tleaf) {
    *fail_flags |= 0x60000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }

  CERT *tchain[16];
  ULONG tcc = 0, tflags = 0, trpol = 1;
  PUCHAR tspki = nullptr;
  ULONG tspki_sz = 0;
  if (!build_trusted_chain(outer_certs, outer_cert_count, tleaf, tchain, 16,
                           &tcc, &tspki, &tspki_sz, &tflags, &trpol)) {
    if (tspki)
      ExFreePool(tspki);
    *fail_flags |= 0x60000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }

  NTSTATUS status = STATUS_INVALID_IMAGE_HASH_;
  const MimeHashAlg *salgo = hash_of(&salg);
  if (!salgo) {
    *fail_flags |= 0x40000u;
    goto done;
  }

  UCHAR chash[MIME_HASH_MAX_DIGEST];
  mime_hash(salgo, outer_sig->Content, outer_sig->Length, chash);

  BOOLEAN digest_ok = FALSE;
  BOOLEAN has_time = FALSE;
  TLV time_tlv = {};
  DER sa = der_of(&sattrs);
  TLV a;
  while (der_take(&sa, 0x30, &a)) {
    DER aad = der_of(&a);
    TLV aoid, aset;
    if (!der_take(&aad, 0x06, &aoid) || !der_take(&aad, 0x31, &aset))
      continue;
    DER avd = der_of(&aset);
    if (oid_is(&aoid, OID_MESSAGE_DIGEST, sizeof(OID_MESSAGE_DIGEST))) {
      TLV aval;
      if (der_take(&avd, 0x04, &aval) && aval.Length == salgo->digest_size &&
          !memcmp(aval.Content, chash, aval.Length))
        digest_ok = TRUE;
    }
    else if (oid_is(&aoid, OID_SIGNING_TIME, sizeof(OID_SIGNING_TIME))) {
      if (der_next(&avd, &time_tlv))
        has_time = TRUE;
    }
  }
  if (!digest_ok) {
    *fail_flags |= 0x40000u;
    goto done;
  }

  UCHAR *sbuf = ExAllocatePool2(POOL_FLAG_PAGED, sattrs.Total, 'cSiC');
  if (!sbuf) {
    status = STATUS_INSUFFICIENT_RESOURCES;
    goto done;
  }
  memcpy(sbuf, sattrs.Start, sattrs.Total);
  sbuf[0] = 0x31;
  BOOLEAN verified = verify(&tleaf->KeyInfo, &ealg, sbuf, sattrs.Total,
                            tsig.Content, tsig.Length, salgo);
  ExFreePool(sbuf);
  if (!verified) {
    *fail_flags |= 0x40000u;
    goto done;
  }

  if (!has_time)
    goto done;

  LARGE_INTEGER st_time = {};
  if (!parse_x509_time(&time_tlv, &st_time))
    st_time.QuadPart = 0;

  if (tsa_policy_out) {
    status = build_policy_info(tchain, tcc, tspki, tspki_sz, sattrs.Start,
                               (ULONG)sattrs.Total, tflags, trpol,
                               tsa_policy_out);
    if (!NT_SUCCESS(status))
      goto done;
  }
  if (signing_time)
    *signing_time = st_time;
  status = STATUS_SUCCESS;

done:
  if (tspki)
    ExFreePool(tspki);
  return status;
}

static NTSTATUS verify_rfc3161_token(const TLV *ci, const TLV *outer_sig,
                                     PVOID tsa_policy_out,
                                     PLARGE_INTEGER signing_time,
                                     PULONG fail_flags)
{
  TLV coid, cexp, sd, ver, algs, cont, t, certs_t = {}, signers_t = {};
  DER cid = der_of(ci);
  if (!der_take(&cid, 0x06, &coid) || !der_take(&cid, 0xa0, &cexp)) {
    *fail_flags |= 0x40000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  DER sdd = der_of(&cexp);
  if (!der_take(&sdd, 0x30, &sd)) {
    *fail_flags |= 0x40000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  sdd = der_of(&sd);
  if (!der_take(&sdd, 0x02, &ver) || !der_take(&sdd, 0x31, &algs) ||
      !der_take(&sdd, 0x30, &cont)) {
    *fail_flags |= 0x40000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  while (der_next(&sdd, &t)) {
    if (t.Tag == 0xa0)
      certs_t = t;
    else if (t.Tag == 0x31)
      signers_t = t;
  }
  if (!certs_t.Start || signers_t.Tag != 0x31) {
    *fail_flags |= 0x40000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }

  DER ec = der_of(&cont);
  TLV ec_oid, ec_exp, ec_oct;
  if (!der_take(&ec, 0x06, &ec_oid) || !der_take(&ec, 0xa0, &ec_exp)) {
    *fail_flags |= 0x50000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  ec = der_of(&ec_exp);
  if (!der_take(&ec, 0x04, &ec_oct)) {
    *fail_flags |= 0x50000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  DER tst_d = der_of(&ec_oct);
  TLV tst, tst_ver, tst_pol, mi, mi_alg, mi_hash, tst_ser, gen_time;
  if (!der_take(&tst_d, 0x30, &tst)) {
    *fail_flags |= 0x50000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  tst_d = der_of(&tst);
  if (!der_take(&tst_d, 0x02, &tst_ver) || !der_take(&tst_d, 0x06, &tst_pol) ||
      !der_take(&tst_d, 0x30, &mi) || !der_take(&tst_d, 0x02, &tst_ser) ||
      !der_next(&tst_d, &gen_time)) {
    *fail_flags |= 0x50000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  DER mi_d = der_of(&mi);
  if (!der_take(&mi_d, 0x30, &mi_alg) || !der_take(&mi_d, 0x04, &mi_hash)) {
    *fail_flags |= 0x50000u;
    return STATUS_INVALID_IMAGE_HASH_;
  }
  const MimeHashAlg *malg = hash_of(&mi_alg);
  UCHAR sig_digest[MIME_HASH_MAX_DIGEST];
  if (!malg || mi_hash.Length != malg->digest_size)
    return STATUS_INVALID_IMAGE_HASH_;
  mime_hash(malg, outer_sig->Content, outer_sig->Length, sig_digest);
  if (memcmp(sig_digest, mi_hash.Content, mi_hash.Length))
    return STATUS_INVALID_IMAGE_HASH_;

  CERT *tcerts = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'cSiC');
  if (!tcerts)
    return STATUS_INSUFFICIENT_RESOURCES;
  ULONG tcount = 0;
  DER cl = der_of(&certs_t);
  while (tcount < 16 && der_next(&cl, &t)) {
    if (t.Tag == 0x30 && cert_parse(t.Start, t.Total, &tcerts[tcount]))
      tcount++;
  }

  DER si_d = der_of(&signers_t);
  TLV si, siv, is_t, salg, sattrs, ealg, tsig;
  NTSTATUS status = STATUS_INVALID_IMAGE_HASH_;
  PUCHAR tspki = nullptr;
  ULONG tspki_sz = 0;
  if (der_take(&si_d, 0x30, &si)) {
    si_d = der_of(&si);
    if (der_take(&si_d, 0x02, &siv) && der_take(&si_d, 0x30, &is_t) &&
        der_take(&si_d, 0x30, &salg) && der_take(&si_d, 0xa0, &sattrs) &&
        der_take(&si_d, 0x30, &ealg) && der_take(&si_d, 0x04, &tsig)) {
      DER isd = der_of(&is_t);
      TLV iss, ser;
      CERT *tleaf = nullptr;
      const MimeHashAlg *salgo = hash_of(&salg);
      if (salgo && der_take(&isd, 0x30, &iss) && der_take(&isd, 0x02, &ser)) {
        for (ULONG i = 0; i < tcount && !tleaf; i++) {
          if (same(&tcerts[i].Issuer, &iss) && same(&tcerts[i].Serial, &ser))
            tleaf = &tcerts[i];
        }
      }
      if (tleaf) {
        UCHAR chash[MIME_HASH_MAX_DIGEST];
        mime_hash(salgo, ec_oct.Content, ec_oct.Length, chash);
        BOOLEAN m = FALSE;
        DER sa = der_of(&sattrs);
        TLV a;
        while (der_take(&sa, 0x30, &a)) {
          DER aad = der_of(&a);
          TLV aoid2, aset2, aval2;
          if (!der_take(&aad, 0x06, &aoid2) ||
              !oid_is(&aoid2, OID_MESSAGE_DIGEST, sizeof(OID_MESSAGE_DIGEST)) ||
              !der_take(&aad, 0x31, &aset2))
            continue;
          DER avd = der_of(&aset2);
          m = der_take(&avd, 0x04, &aval2) &&
              aval2.Length == salgo->digest_size &&
              !memcmp(aval2.Content, chash, aval2.Length);
        }
        if (m) {
          UCHAR *sbuf = ExAllocatePool2(POOL_FLAG_PAGED, sattrs.Total, 'cSiC');
          if (sbuf) {
            memcpy(sbuf, sattrs.Start, sattrs.Total);
            sbuf[0] = 0x31;
            BOOLEAN v = verify(&tleaf->KeyInfo, &ealg, sbuf, sattrs.Total,
                               tsig.Content, tsig.Length, salgo);
            ExFreePool(sbuf);
            if (v) {
              CERT *tchain[16];
              ULONG tcc = 0, tflags = 0, trpol = 1;
              if (build_trusted_chain(tcerts, tcount, tleaf, tchain, 16, &tcc,
                                      &tspki, &tspki_sz, &tflags, &trpol)) {
                LARGE_INTEGER st_time = {};
                if (!parse_x509_time(&gen_time, &st_time))
                  st_time.QuadPart = 0;
                if (tsa_policy_out) {
                  status = build_policy_info(tchain, tcc, tspki, tspki_sz,
                                             sattrs.Start, (ULONG)sattrs.Total,
                                             tflags, trpol, tsa_policy_out);
                }
                else {
                  status = STATUS_SUCCESS;
                }
                if (NT_SUCCESS(status) && signing_time)
                  *signing_time = st_time;
              }
            }
          }
        }
      }
    }
  }
  if (!NT_SUCCESS(status))
    *fail_flags |= 0x40000u;
  if (tspki)
    ExFreePool(tspki);
  ExFreePool(tcerts);
  return status;
}

static NTSTATUS verify_timestamp(const TLV *uattrs, const TLV *outer_sig,
                                 CERT *outer_certs, ULONG outer_cert_count,
                                 PVOID tsa_policy_out,
                                 PLARGE_INTEGER signing_time)
{
  if (tsa_policy_out)
    memset(tsa_policy_out, 0, sizeof(CI_POLICY_INFO_));
  if (signing_time)
    signing_time->QuadPart = 0;

  NTSTATUS status = STATUS_NOT_FOUND;
  ULONG fail_flags = 0;
  BOOLEAN found = FALSE;

  if (uattrs && uattrs->Start) {
    DER ua = der_of(uattrs);
    TLV attr;
    while (!found && der_take(&ua, 0x30, &attr)) {
      DER ad = der_of(&attr);
      TLV aoid, aset, val;
      if (!der_take(&ad, 0x06, &aoid) ||
          !oid_is(&aoid, OID_PKCS9_COUNTERSIGN,
                  sizeof(OID_PKCS9_COUNTERSIGN)) ||
          !der_take(&ad, 0x31, &aset))
        continue;
      DER sv = der_of(&aset);
      if (der_take(&sv, 0x30, &val)) {
        found = TRUE;
        status = verify_pkcs9_countersign(&val, outer_sig, outer_certs,
                                          outer_cert_count, tsa_policy_out,
                                          signing_time, &fail_flags);
      }
    }

    if (!found) {
      ua = der_of(uattrs);
      while (!found && der_take(&ua, 0x30, &attr)) {
        DER ad = der_of(&attr);
        TLV aoid, aset, val;
        if (!der_take(&ad, 0x06, &aoid) ||
            !oid_is(&aoid, OID_RFC3161_COUNTERSIGN,
                    sizeof(OID_RFC3161_COUNTERSIGN)) ||
            !der_take(&ad, 0x31, &aset))
          continue;
        DER sv = der_of(&aset);
        if (der_take(&sv, 0x30, &val)) {
          found = TRUE;
          status = verify_rfc3161_token(&val, outer_sig, tsa_policy_out,
                                        signing_time, &fail_flags);
        }
      }
    }
  }

  if (!found)
    fail_flags = 0x04000000u;

  if (!NT_SUCCESS(status) && tsa_policy_out) {
    CI_POLICY_INFO_ *tp = (CI_POLICY_INFO_ *)tsa_policy_out;
    if (!tp->StructSize) {
      memset(tp, 0, sizeof(*tp));
      tp->StructSize = sizeof(*tp);
      tp->VerificationStatus = status;
      tp->Flags = fail_flags ? fail_flags : 0x10000000u;
    }
  }
  return status;
}

/*
 * verifies a WIN_CERTIFICATE (PKCS#7 Authenticode SignedData) against either an expected file hash (CiCheckSignedFile)
 * or an opened PE IMAGE (CiValidateFileObject). populates signer PolicyInfo, RFC 3161 TSA PolicyInfo, SigningTime,
 * and file digest outputs matching Windows 11 ci.dll.
 */
/*
 * verifies one DER PKCS#7 ContentInfo (Authenticode SignedData) against either an expected file hash or an opened PE
 * IMAGE. when allow_nested is TRUE and the outer signature fails or does not meet requested_level, also tries any
 * szOID_NESTED_SIGNATURE (1.3.6.1.4.1.311.2.4.1) nested signatures (such as WHQL / attestation dual-signatures).
 */
static NTSTATUS verify_authenticode_pkcs7(const UCHAR *der_bytes, ULONG der_size, const UCHAR *expected_hash,
                                          ULONG expected_hash_size, ULONG expected_alg, const IMAGE *image,
                                          UCHAR requested_level, ULONG roots, BOOLEAN allow_nested,
                                          PVOID signer_policy_out, PVOID tsa_policy_out, PLARGE_INTEGER signing_time,
                                          PUCHAR out_hash, PULONG out_hash_size, PULONG out_alg, UCHAR *out_level,
                                          UCHAR out_leaf_thumb[32])
{
    CERT *certs = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'cSiC');
    PUCHAR root_spki = nullptr;
    ULONG root_spki_size = 0;
    NTSTATUS status = STATUS_INVALID_IMAGE_HASH_;
    if (!certs)
        return STATUS_INSUFFICIENT_RESOURCES;

    DER d = {der_bytes, der_size}, x;
    TLV info, oid, explicit_t, sd, version, algorithms, content, certificates = {}, signers = {}, t;
    TLV uattrs = {};
    if (!der_take(&d, 0x30, &info))
        goto done;
    x = der_of(&info);
    if (!der_take(&x, 0x06, &oid) || !der_take(&x, 0xa0, &explicit_t))
        goto done;
    x = der_of(&explicit_t);
    if (!der_take(&x, 0x30, &sd))
        goto done;
    x = der_of(&sd);
    if (!der_take(&x, 0x02, &version) || !der_take(&x, 0x31, &algorithms) || !der_take(&x, 0x30, &content))
        goto done;
    while (der_next(&x, &t)) {
        if (t.Tag == 0xa0)
            certificates = t;
        else if (t.Tag == 0x31)
            signers = t;
    }
    if (!certificates.Start || signers.Tag != 0x31)
        goto done;

    DER s = der_of(&signers);
    TLV signer, sv, issuer_serial, salg, attributes, ealg, signature;
    if (!der_take(&s, 0x30, &signer))
        goto done;
    s = der_of(&signer);
    if (!der_take(&s, 0x02, &sv) || !der_take(&s, 0x30, &issuer_serial) || !der_take(&s, 0x30, &salg) ||
        !der_take(&s, 0xa0, &attributes) || !der_take(&s, 0x30, &ealg) || !der_take(&s, 0x04, &signature))
        goto done;
    der_take(&s, 0xa1, &uattrs);

    DER c = der_of(&content);
    TLV ctype_t, wrapped, indirect, attribute, digest_info, digest_alg, digest;
    if (!der_take(&c, 0x06, &ctype_t) || !der_take(&c, 0xa0, &wrapped))
        goto try_nested;
    c = der_of(&wrapped);
    if (!der_take(&c, 0x30, &indirect))
        goto try_nested;
    c = der_of(&indirect);
    if (!der_take(&c, 0x30, &attribute) || !der_take(&c, 0x30, &digest_info))
        goto try_nested;
    c = der_of(&digest_info);
    if (!der_take(&c, 0x30, &digest_alg) || !der_take(&c, 0x04, &digest))
        goto try_nested;
    const MimeHashAlg *alg = hash_of(&digest_alg);
    UCHAR img_hash[MIME_HASH_MAX_DIGEST];
    if (!alg || digest.Length != alg->digest_size)
        goto try_nested;
    if (expected_hash) {
        if (expected_hash_size != alg->digest_size || (expected_alg && expected_alg != calg_of(alg)) ||
            memcmp(expected_hash, digest.Content, digest.Length))
            goto try_nested;
        memcpy(img_hash, expected_hash, digest.Length);
    } else if (!image || !image_hash(image, alg, img_hash) || memcmp(img_hash, digest.Content, digest.Length)) {
        goto try_nested;
    }

    ULONG cert_count = 0;
    DER list = der_of(&certificates);
    while (cert_count < 16 && der_next(&list, &t))
        if (t.Tag == 0x30 && cert_parse(t.Start, t.Total, &certs[cert_count]))
            cert_count++;

    DER is = der_of(&issuer_serial);
    TLV issuer, serial;
    if (!der_take(&is, 0x30, &issuer) || !der_take(&is, 0x02, &serial))
        goto try_nested;
    CERT *leaf = nullptr;
    for (ULONG i = 0; i < cert_count && !leaf; i++)
        if (same(&certs[i].Issuer, &issuer) && same(&certs[i].Serial, &serial))
            leaf = &certs[i];
    const MimeHashAlg *salgo = hash_of(&salg);
    if (!leaf || !salgo)
        goto try_nested;
    UCHAR content_hash[MIME_HASH_MAX_DIGEST];
    mime_hash(salgo, indirect.Content, indirect.Length, content_hash);
    BOOLEAN matched = FALSE;
    DER attrs = der_of(&attributes);
    TLV a;
    while (der_take(&attrs, 0x30, &a)) {
        DER ad = der_of(&a), values;
        TLV aoid, set_t, value;
        if (!der_take(&ad, 0x06, &aoid) || !oid_is(&aoid, OID_MESSAGE_DIGEST, sizeof(OID_MESSAGE_DIGEST)) ||
            !der_take(&ad, 0x31, &set_t))
            continue;
        values = der_of(&set_t);
        matched = der_take(&values, 0x04, &value) && value.Length == salgo->digest_size &&
                  !memcmp(value.Content, content_hash, value.Length);
    }
    if (!matched)
        goto try_nested;
    UCHAR *set_buf = ExAllocatePool2(POOL_FLAG_PAGED, attributes.Total, 'cSiC');
    if (!set_buf) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }
    memcpy(set_buf, attributes.Start, attributes.Total);
    set_buf[0] = 0x31;
    BOOLEAN good = verify(&leaf->KeyInfo, &ealg, set_buf, attributes.Total, signature.Content, signature.Length, salgo);
    ExFreePool(set_buf);
    if (!good)
        goto try_nested;

    CERT *chain[16];
    ULONG chain_count = 0, pi_flags = 0, root_policy = 1;
    UCHAR level = build_trusted_chain(certs, cert_count, leaf, chain, 16, &chain_count, &root_spki, &root_spki_size,
                                      &pi_flags, &root_policy);
    if (!level || !root_accepted(pi_flags, roots))
        goto try_nested;
    if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_TCB, sizeof(OID_WINDOWS_TCB)))
        level = LEVEL_WINDOWS_TCB;
    else if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_COMPONENT, sizeof(OID_WINDOWS_COMPONENT)))
        level = LEVEL_WINDOWS;
    if (requested_level && level < requested_level)
        goto try_nested;

    if (out_level)
        *out_level = level;
    if (out_leaf_thumb)
        mime_hash(&mime_sha256, leaf->Tbs.Start, leaf->Tbs.Total, out_leaf_thumb);

    if (signer_policy_out) {
        status = build_policy_info(chain, chain_count, root_spki, root_spki_size,
                                   attributes.Start, (ULONG)attributes.Total,
                                   pi_flags, root_policy, signer_policy_out);
        if (!NT_SUCCESS(status))
            goto done;
    }
    verify_timestamp(uattrs.Start ? &uattrs : nullptr, &signature, certs,
                     cert_count, tsa_policy_out, signing_time);
    if (out_alg)
        *out_alg = calg_of(alg);
    if (out_hash_size) {
      ULONG needed = (ULONG)alg->digest_size;
      if (*out_hash_size < needed) {
        *out_hash_size = needed;
        status = STATUS_BUFFER_TOO_SMALL;
        goto done;
      }
      *out_hash_size = needed;
      if (out_hash)
        memcpy(out_hash, img_hash, needed);
    }
    status = STATUS_SUCCESS;
    goto done;

try_nested:
    if (allow_nested && uattrs.Start) {
        DER ua = der_of(&uattrs);
        TLV attr;
        while (der_take(&ua, 0x30, &attr)) {
            DER ad = der_of(&attr);
            TLV aoid, set_t, nested;
            if (!der_take(&ad, 0x06, &aoid) || !oid_is(&aoid, OID_NESTED_SIGNATURE, sizeof(OID_NESTED_SIGNATURE)) ||
                !der_take(&ad, 0x31, &set_t))
                continue;
            DER vals = der_of(&set_t);
            while (der_take(&vals, 0x30, &nested)) {
                NTSTATUS ns = verify_authenticode_pkcs7(nested.Start, (ULONG)nested.Total, expected_hash,
                                                        expected_hash_size, expected_alg, image, requested_level, roots,
                                                        FALSE, signer_policy_out, tsa_policy_out, signing_time,
                                                        out_hash, out_hash_size, out_alg, out_level, out_leaf_thumb);
                if (NT_SUCCESS(ns) || ns == STATUS_BUFFER_TOO_SMALL) {
                    status = ns;
                    goto done;
                }
            }
        }
    }

done:
    if (root_spki)
        ExFreePool(root_spki);
    ExFreePool(certs);
    return status;
}

static NTSTATUS verify_authenticode_blob(const UCHAR *table, ULONG table_size, const UCHAR *expected_hash,
                                         ULONG expected_hash_size, ULONG expected_alg, const IMAGE *image,
                                         UCHAR requested_level, ULONG roots, PVOID signer_policy_out,
                                         PVOID tsa_policy_out, PLARGE_INTEGER signing_time, PUCHAR out_hash,
                                         PULONG out_hash_size, PULONG out_alg, UCHAR *out_level,
                                         UCHAR out_leaf_thumb[32])
{
    if (!table || table_size < 8)
        return STATUS_INVALID_IMAGE_HASH_;
    ULONG sig_len;
    USHORT rev, ctype;
    memcpy(&sig_len, table, 4);
    memcpy(&rev, table + 4, 2);
    memcpy(&ctype, table + 6, 2);
    if (sig_len > table_size || sig_len < 8 || ctype != 2)
        return STATUS_INVALID_IMAGE_HASH_;
    return verify_authenticode_pkcs7(table + 8, sig_len - 8, expected_hash, expected_hash_size, expected_alg, image,
                                     requested_level, roots, TRUE, signer_policy_out, tsa_policy_out, signing_time,
                                     out_hash, out_hash_size, out_alg, out_level, out_leaf_thumb);
}

/*
 * verifies a raw DER PKCS#7 SignedData (.cat catalog file) and confirms expected_hash appears as a DER OCTET STRING
 * inside the signed CTL content. populates signer PolicyInfo, RFC 3161 TSA PolicyInfo, and SigningTime.
 */
static NTSTATUS verify_catalog_blob(const UCHAR *der_bytes, ULONG der_size, const UCHAR *expected_hash,
                                    ULONG expected_hash_size, ULONG match_offset, UCHAR requested_level, ULONG roots,
                                    PVOID signer_policy_out, PVOID tsa_policy_out, PLARGE_INTEGER signing_time,
                                    UCHAR *out_level, UCHAR out_leaf_thumb[32])
{
    if (!der_bytes || der_size < 16 || !expected_hash || (expected_hash_size != 20 && expected_hash_size != 32))
        return STATUS_NOT_FOUND;

    CERT *certs = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'cSiC');
    PUCHAR root_spki = nullptr;
    ULONG root_spki_size = 0;
    NTSTATUS status = STATUS_INVALID_IMAGE_HASH_;
    if (!certs)
        return STATUS_INSUFFICIENT_RESOURCES;

    DER d = {der_bytes, der_size}, x;
    TLV info, oid, explicit_t, sd, version, algorithms, content, certificates = {}, signers = {}, t;
    if (!der_take(&d, 0x30, &info))
        goto done;
    x = der_of(&info);
    if (!der_take(&x, 0x06, &oid) || !der_take(&x, 0xa0, &explicit_t))
        goto done;
    x = der_of(&explicit_t);
    if (!der_take(&x, 0x30, &sd))
        goto done;
    x = der_of(&sd);
    if (!der_take(&x, 0x02, &version) || !der_take(&x, 0x31, &algorithms) || !der_take(&x, 0x30, &content))
        goto done;
    while (der_next(&x, &t)) {
        if (t.Tag == 0xa0)
            certificates = t;
        else if (t.Tag == 0x31)
            signers = t;
    }
    if (!certificates.Start || signers.Tag != 0x31)
        goto done;

    DER c = der_of(&content);
    TLV ctype_t, wrapped, ctl;
    if (!der_take(&c, 0x06, &ctype_t) || !der_take(&c, 0xa0, &wrapped))
        goto done;
    c = der_of(&wrapped);
    if (!der_take(&c, 0x30, &ctl))
        goto done;

    /* confirm the matched OCTET STRING lies inside the signed CTL body. */
    const UCHAR *hit = der_bytes + match_offset;
    if (hit < ctl.Content || hit + 2 + expected_hash_size > ctl.Content + ctl.Length || hit[0] != 0x04 ||
        hit[1] != (UCHAR)expected_hash_size || memcmp(hit + 2, expected_hash, expected_hash_size)) {
        status = STATUS_NOT_FOUND;
        goto done;
    }

    ULONG cert_count = 0;
    DER list = der_of(&certificates);
    while (cert_count < 16 && der_next(&list, &t))
        if (t.Tag == 0x30 && cert_parse(t.Start, t.Total, &certs[cert_count]))
            cert_count++;

    DER s = der_of(&signers);
    TLV signer, sv, issuer_serial, salg, attributes, ealg, signature, uattrs = {};
    if (!der_take(&s, 0x30, &signer))
        goto done;
    s = der_of(&signer);
    if (!der_take(&s, 0x02, &sv) || !der_take(&s, 0x30, &issuer_serial) || !der_take(&s, 0x30, &salg) ||
        !der_take(&s, 0xa0, &attributes) || !der_take(&s, 0x30, &ealg) || !der_take(&s, 0x04, &signature))
        goto done;
    der_take(&s, 0xa1, &uattrs);
    DER is = der_of(&issuer_serial);
    TLV issuer, serial;
    if (!der_take(&is, 0x30, &issuer) || !der_take(&is, 0x02, &serial))
        goto done;
    CERT *leaf = nullptr;
    for (ULONG i = 0; i < cert_count && !leaf; i++)
        if (same(&certs[i].Issuer, &issuer) && same(&certs[i].Serial, &serial))
            leaf = &certs[i];
    const MimeHashAlg *salgo = hash_of(&salg);
    if (!leaf || !salgo)
        goto done;

    UCHAR content_hash[MIME_HASH_MAX_DIGEST];
    mime_hash(salgo, ctl.Content, ctl.Length, content_hash);
    BOOLEAN matched = FALSE;
    DER attrs = der_of(&attributes);
    TLV a;
    while (der_take(&attrs, 0x30, &a)) {
        DER ad = der_of(&a), values;
        TLV aoid, set_t, value;
        if (!der_take(&ad, 0x06, &aoid) || !oid_is(&aoid, OID_MESSAGE_DIGEST, sizeof(OID_MESSAGE_DIGEST)) ||
            !der_take(&ad, 0x31, &set_t))
            continue;
        values = der_of(&set_t);
        matched = der_take(&values, 0x04, &value) && value.Length == salgo->digest_size &&
                  !memcmp(value.Content, content_hash, value.Length);
    }
    if (!matched)
        goto done;

    UCHAR *set_buf = ExAllocatePool2(POOL_FLAG_PAGED, attributes.Total, 'cSiC');
    if (!set_buf) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }
    memcpy(set_buf, attributes.Start, attributes.Total);
    set_buf[0] = 0x31;
    BOOLEAN good = verify(&leaf->KeyInfo, &ealg, set_buf, attributes.Total, signature.Content, signature.Length, salgo);
    ExFreePool(set_buf);
    if (!good)
        goto done;

    CERT *chain[16];
    ULONG chain_count = 0, pi_flags = 0, root_policy = 1;
    UCHAR level = build_trusted_chain(certs, cert_count, leaf, chain, 16, &chain_count, &root_spki, &root_spki_size,
                                      &pi_flags, &root_policy);
    if (!level || !root_accepted(pi_flags, roots))
        goto done;
    if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_TCB, sizeof(OID_WINDOWS_TCB)))
        level = LEVEL_WINDOWS_TCB;
    else if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_COMPONENT, sizeof(OID_WINDOWS_COMPONENT)))
        level = LEVEL_WINDOWS;
    if (requested_level && level < requested_level)
        goto done;

    if (out_level)
        *out_level = level;
    if (out_leaf_thumb)
        mime_hash(&mime_sha256, leaf->Tbs.Start, leaf->Tbs.Total, out_leaf_thumb);

    if (signer_policy_out) {
        status = build_policy_info(chain, chain_count, root_spki, root_spki_size,
                                   attributes.Start, (ULONG)attributes.Total,
                                   pi_flags, root_policy, signer_policy_out);
        if (!NT_SUCCESS(status))
            goto done;
    }
    verify_timestamp(uattrs.Start ? &uattrs : nullptr, &signature, certs,
                     cert_count, tsa_policy_out, signing_time);
    status = STATUS_SUCCESS;

done:
    if (root_spki)
        ExFreePool(root_spki);
    ExFreePool(certs);
    return status;
}

/* ------------------------------------------------------------------ kernel CatRoot index */

#define CI_CATROOT_DIR L"\\SystemRoot\\System32\\CatRoot\\{F750E6C3-38EE-11D1-85E5-00C04FC295EE}"
#define CI_CAT_ENTRY_LIMIT 0x100000u
#define CI_CAT_FILE_LIMIT 0x4000u

typedef struct CI_CAT_ENTRY_ {
    ULONG64 Key;
    ULONG CatIndex;
    ULONG Offset;
} CI_CAT_ENTRY_;

static FAST_MUTEX g_cat_lock;
static BOOLEAN g_cat_lock_init;
static BOOLEAN g_cat_loaded;
static BOOLEAN g_cat_has_dir;
static LONGLONG g_cat_stamp;
static CI_CAT_ENTRY_ *g_cat_entries;
static ULONG g_cat_entry_count;
static PWSTR *g_cat_names;
static ULONG g_cat_count;
static ULONG g_cat_generation; /* counts the indexes built. */

static BOOLEAN catroot_stamp(LONGLONG *stamp)
{
    UNICODE_STRING dir_name = RTL_CONSTANT_STRING(CI_CATROOT_DIR);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &dir_name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    IO_STATUS_BLOCK io = {};
    HANDLE dir = nullptr;
    if (!NT_SUCCESS(ZwCreateFile(&dir, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &io, nullptr, 0,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                 FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0)))
        return FALSE;
    FILE_BASIC_INFORMATION fbi = {};
    BOOLEAN ok = NT_SUCCESS(ZwQueryInformationFile(dir, &io, &fbi, sizeof(fbi), FileBasicInformation));
    ZwClose(dir);
    if (ok)
        *stamp = fbi.LastWriteTime.QuadPart;
    return ok;
}

static BOOLEAN cat_entry_before(const CI_CAT_ENTRY_ *a, const CI_CAT_ENTRY_ *b)
{
    return a->Key != b->Key ? a->Key < b->Key : a->CatIndex != b->CatIndex ? a->CatIndex < b->CatIndex
                                                                           : a->Offset < b->Offset;
}

static void cat_sift(CI_CAT_ENTRY_ *e, ULONG at, ULONG count)
{
    for (;;) {
        ULONG child = at * 2 + 1;
        if (child >= count)
            return;
        if (child + 1 < count && cat_entry_before(&e[child], &e[child + 1]))
            child++;
        if (!cat_entry_before(&e[at], &e[child]))
            return;
        CI_CAT_ENTRY_ t = e[at];
        e[at] = e[child];
        e[child] = t;
        at = child;
    }
}

static void cat_sort(CI_CAT_ENTRY_ *e, ULONG count)
{
    for (ULONG i = count / 2; i;) {
        TURN turn = begin_turn();
        for (ULONG n = 0; i && n < TURN_ENTRIES; n++)
            cat_sift(e, --i, count);
        end_turn(turn);
    }
    for (ULONG i = count; i > 1;) {
        TURN turn = begin_turn();
        for (ULONG n = 0; i > 1 && n < TURN_ENTRIES; n++) {
            CI_CAT_ENTRY_ t = e[0];
            e[0] = e[--i];
            e[i] = t;
            cat_sift(e, 0, i);
        }
        end_turn(turn);
    }
}

/* the digests of a catalog: every octet string as long as one. */
static void index_catalog(const UCHAR *data, ULONG size, ULONG cat_index)
{
  for (ULONG i = 0; i + 22 <= size && g_cat_entry_count < CI_CAT_ENTRY_LIMIT;) {
    TURN turn = begin_turn();
    ULONG stop = size - i < TURN_BYTES ? size : i + TURN_BYTES;

    while (i < stop && i + 22 <= size &&
           g_cat_entry_count < CI_CAT_ENTRY_LIMIT) {
      ULONG length = data[i] == 0x04 ? data[i + 1] : 0;

      if ((length == 32 && i + 34 <= size) || length == 20) {
        ULONG64 key;

        memcpy(&key, data + i + 2, sizeof(key));
        g_cat_entries[g_cat_entry_count++] =
          (CI_CAT_ENTRY_){key, cat_index, i};
        i += 2 + length;
      }
      else {
        i++;
      }
    }
    end_turn(turn);
  }
}

static BOOLEAN ends_with_cat(const WCHAR *name, ULONG chars)
{
    if (chars < 5)
        return FALSE;
    const WCHAR *s = name + chars - 4;
    return s[0] == L'.' && (s[1] == L'c' || s[1] == L'C') && (s[2] == L'a' || s[2] == L'A') &&
           (s[3] == L't' || s[3] == L'T');
}

static void build_cat_index_locked(void)
{
    if (g_cat_entries) {
        ExFreePool(g_cat_entries);
        g_cat_entries = nullptr;
    }
    if (g_cat_names) {
        for (ULONG i = 0; i < g_cat_count; i++)
            if (g_cat_names[i])
                ExFreePool(g_cat_names[i]);
        ExFreePool(g_cat_names);
        g_cat_names = nullptr;
    }
    g_cat_entry_count = 0;
    g_cat_count = 0;
    g_cat_generation++;

    UNICODE_STRING dir_name = RTL_CONSTANT_STRING(CI_CATROOT_DIR);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &dir_name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    IO_STATUS_BLOCK io = {};
    HANDLE dir = nullptr;
    NTSTATUS status = ZwCreateFile(&dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa, &io, nullptr, 0,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                   FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (!NT_SUCCESS(status)) {
        g_cat_loaded = TRUE;
        return;
    }

    UCHAR *dir_buf = ExAllocatePool2(POOL_FLAG_PAGED, 65536, 'cSiC');
    g_cat_entries = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)CI_CAT_ENTRY_LIMIT * sizeof(CI_CAT_ENTRY_), 'cSiC');
    g_cat_names = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)CI_CAT_FILE_LIMIT * sizeof(PWSTR), 'cSiC');
    UCHAR *file_buf = nullptr;
    ULONG file_cap = 0;
    if (!dir_buf || !g_cat_entries || !g_cat_names)
        goto cleanup;

    BOOLEAN restart = TRUE;
    for (;;) {
        status = ZwQueryDirectoryFile(dir, nullptr, nullptr, nullptr, &io, dir_buf, 65536, FileDirectoryInformation,
                                      FALSE, nullptr, restart);
        restart = FALSE;
        if (!NT_SUCCESS(status) || !io.Information)
            break;
        PFILE_DIRECTORY_INFORMATION info = (PFILE_DIRECTORY_INFORMATION)dir_buf;
        for (;;) {
            ULONG chars = info->FileNameLength / sizeof(WCHAR);
            if (!(info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && ends_with_cat(info->FileName, chars) &&
                g_cat_count < CI_CAT_FILE_LIMIT) {
                ULONG prefix_chars = (ULONG)(sizeof(CI_CATROOT_DIR) / sizeof(WCHAR) - 1);
                SIZE_T full_chars = prefix_chars + 1 + chars;
                PWSTR full = ExAllocatePool2(POOL_FLAG_PAGED, (full_chars + 1) * sizeof(WCHAR), 'cSiC');
                if (full) {
                    memcpy(full, CI_CATROOT_DIR, prefix_chars * sizeof(WCHAR));
                    full[prefix_chars] = L'\\';
                    memcpy(full + prefix_chars + 1, info->FileName, chars * sizeof(WCHAR));
                    full[full_chars] = 0;

                    UNICODE_STRING fpath = {(USHORT)(full_chars * sizeof(WCHAR)),
                                            (USHORT)((full_chars + 1) * sizeof(WCHAR)), full};
                    OBJECT_ATTRIBUTES foa;
                    InitializeObjectAttributes(&foa, &fpath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                                               nullptr);
                    HANDLE fh = nullptr;
                    IO_STATUS_BLOCK fio = {};
                    if (NT_SUCCESS(ZwCreateFile(&fh, FILE_READ_DATA | SYNCHRONIZE, &foa, &fio, nullptr, 0,
                                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                                FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0))) {
                        FILE_STANDARD_INFORMATION fsi = {};
                        if (NT_SUCCESS(ZwQueryInformationFile(fh, &fio, &fsi, sizeof(fsi), FileStandardInformation)) &&
                            fsi.EndOfFile.QuadPart >= 32 && fsi.EndOfFile.QuadPart <= MAX_SIGNATURE) {
                            ULONG fsz = (ULONG)fsi.EndOfFile.QuadPart;
                            if (fsz > file_cap) {
                                if (file_buf)
                                    ExFreePool(file_buf);
                                file_cap = fsz > 0x100000 ? fsz : 0x100000;
                                file_buf = ExAllocatePool2(POOL_FLAG_PAGED, file_cap, 'cSiC');
                            }
                            if (file_buf && NT_SUCCESS(read_at(fh, 0, file_buf, fsz))) {
                                ULONG cat_idx = g_cat_count++;
                                g_cat_names[cat_idx] = full;
                                full = nullptr;
                                index_catalog(file_buf, fsz, cat_idx);
                            }
                        }
                        ZwClose(fh);
                    }
                    if (full)
                        ExFreePool(full);
                }
            }
            if (!info->NextEntryOffset)
                break;
            info = (PFILE_DIRECTORY_INFORMATION)((PUCHAR)info + info->NextEntryOffset);
        }
    }
    if (g_cat_entry_count > 1)
        cat_sort(g_cat_entries, g_cat_entry_count);

cleanup:
    if (file_buf)
        ExFreePool(file_buf);
    if (dir_buf)
        ExFreePool(dir_buf);
    ZwClose(dir);
    g_cat_loaded = TRUE;
}

/* takes the lock of the index, which is up to date then. */
static void lock_catalogs(BOOLEAN reload)
{
    if (!__atomic_load_n(&g_cat_lock_init, __ATOMIC_ACQUIRE)) {
        ExInitializeFastMutex(&g_cat_lock);
        __atomic_store_n(&g_cat_lock_init, TRUE, __ATOMIC_RELEASE);
    }
    ExAcquireFastMutex(&g_cat_lock);
    if (!g_cat_loaded || reload || !g_cat_count) {
        LONGLONG stamp = 0;
        BOOLEAN have_dir = catroot_stamp(&stamp);
        if (!g_cat_loaded || have_dir != g_cat_has_dir || (have_dir && stamp != g_cat_stamp)) {
            build_cat_index_locked();
            g_cat_has_dir = have_dir;
            g_cat_stamp = stamp;
        }
    }
}

/*
 * files with neither a signature that holds nor a place in a catalog, by all
 * that took part in finding that out, which hashes the whole file twice. a
 * file with no signature depends on the catalogs only.
 */
#define UNVERIFIED_FILES 1024u

typedef struct UNVERIFIED_FILE {
  LARGE_INTEGER FileId, Created, Changed, LastWrite, Size;
  ULONG64 Stores;
  ULONG Generation, Roots;
  ULONG64 Level; /* as wide as this to leave no gap, they are compared whole. */
} UNVERIFIED_FILE;

static UNVERIFIED_FILE *g_unverified;

static UNVERIFIED_FILE *unverified_slot(const UNVERIFIED_FILE *file)
{
  ULONG64 hash = ((ULONG64)file->FileId.QuadPart ^
                  (ULONG64)file->Roots << 40 ^ file->Level << 56) *
                 0x9E3779B97F4A7C15ull;

  return &g_unverified[(ULONG)(hash >> 32) % UNVERIFIED_FILES];
}

/* fills in the generation of the catalogs, to note the file with. */
static BOOLEAN known_unverified(UNVERIFIED_FILE *file)
{
  lock_catalogs(FALSE);
  file->Generation = g_cat_generation;
  BOOLEAN known =
    g_unverified && !memcmp(unverified_slot(file), file, sizeof(*file));
  ExReleaseFastMutex(&g_cat_lock);

  return known;
}

static void note_unverified(const UNVERIFIED_FILE *file)
{
  ExAcquireFastMutex(&g_cat_lock);
  if (!g_unverified)
    g_unverified = ExAllocatePool2(
      POOL_FLAG_PAGED, UNVERIFIED_FILES * sizeof(*g_unverified), 'cSiC'
    );
  if (g_unverified)
    *unverified_slot(file) = *file;
  ExReleaseFastMutex(&g_cat_lock);
}

static NTSTATUS lookup_hash_in_catalogs_once(const UCHAR *hash, ULONG hash_size, BOOLEAN reload,
                                             UCHAR requested_level, ULONG roots, PVOID signer_policy_out,
                                             PUNICODE_STRING catalog_name_out, PLARGE_INTEGER signing_time,
                                             PVOID tsa_policy_out, UCHAR *out_level, UCHAR out_leaf_thumb[32])
{
    NTSTATUS NTAPI RtlDuplicateUnicodeString(ULONG flags, PCUNICODE_STRING source, PUNICODE_STRING target);
    if (!hash || (hash_size != 20 && hash_size != 32))
        return STATUS_NOT_FOUND;
    lock_catalogs(reload);

    NTSTATUS status = STATUS_NOT_FOUND;
    if (!g_cat_entries || !g_cat_entry_count) {
        ExReleaseFastMutex(&g_cat_lock);
        return STATUS_NOT_FOUND;
    }

    ULONG64 key;
    memcpy(&key, hash, sizeof(key));
    ULONG lo = 0, hi = g_cat_entry_count;
    while (lo < hi) {
        ULONG mid = lo + (hi - lo) / 2;
        if (g_cat_entries[mid].Key < key)
            lo = mid + 1;
        else
            hi = mid;
    }

    for (ULONG i = lo; i < g_cat_entry_count && g_cat_entries[i].Key == key; i++) {
        /* a catalog that cannot be read now is not the same as no catalog. */
        status = STATUS_INVALID_IMAGE_HASH_;
        ULONG idx = g_cat_entries[i].CatIndex;
        ULONG off = g_cat_entries[i].Offset;
        PWSTR path = g_cat_names[idx];
        UNICODE_STRING fpath;
        RtlInitUnicodeString(&fpath, path);
        OBJECT_ATTRIBUTES foa;
        InitializeObjectAttributes(&foa, &fpath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        HANDLE fh = nullptr;
        IO_STATUS_BLOCK fio = {};
        if (!NT_SUCCESS(ZwCreateFile(&fh, FILE_READ_DATA | SYNCHRONIZE, &foa, &fio, nullptr, 0,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                     FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0)))
            continue;
        FILE_STANDARD_INFORMATION fsi = {};
        if (NT_SUCCESS(ZwQueryInformationFile(fh, &fio, &fsi, sizeof(fsi), FileStandardInformation)) &&
            fsi.EndOfFile.QuadPart >= 32 && fsi.EndOfFile.QuadPart <= MAX_SIGNATURE) {
            ULONG fsz = (ULONG)fsi.EndOfFile.QuadPart;
            UCHAR *buf = ExAllocatePool2(POOL_FLAG_PAGED, fsz, 'cSiC');
            if (buf) {
                if (NT_SUCCESS(read_at(fh, 0, buf, fsz)) && off + 2 + hash_size <= fsz && buf[off] == 0x04 &&
                    buf[off + 1] == (UCHAR)hash_size && !memcmp(buf + off + 2, hash, hash_size)) {
                    status = verify_catalog_blob(buf, fsz, hash, hash_size, off, requested_level, roots,
                                                 signer_policy_out, tsa_policy_out, signing_time, out_level,
                                                 out_leaf_thumb);
                    if (NT_SUCCESS(status) && catalog_name_out)
                        RtlDuplicateUnicodeString(0, &fpath, catalog_name_out);
                }
                ExFreePool(buf);
            }
        }
        ZwClose(fh);
        if (NT_SUCCESS(status))
            break;
    }
    ExReleaseFastMutex(&g_cat_lock);
    return status;
}

static NTSTATUS lookup_hash_in_catalogs(const UCHAR *hash, ULONG hash_size, BOOLEAN reload, UCHAR requested_level,
                                        ULONG roots, PVOID signer_policy_out, PUNICODE_STRING catalog_name_out,
                                        PLARGE_INTEGER signing_time, PVOID tsa_policy_out, UCHAR *out_level,
                                        UCHAR out_leaf_thumb[32])
{
    return lookup_hash_in_catalogs_once(hash, hash_size, reload, requested_level, roots, signer_policy_out,
                                         catalog_name_out, signing_time, tsa_policy_out, out_level, out_leaf_thumb);
}

NTSTATUS NTAPI SeCiVerifyHashInCatalog(PVOID hash, SIZE_T hash_size, ULONG algorithm, BOOLEAN reload, ULONG flags,
                                       ULONG roots, PVOID signer_policy_out, PUNICODE_STRING catalog_name_out,
                                       PLARGE_INTEGER signing_time, PVOID tsa_policy_out)
{
    (void)algorithm;
    (void)flags;
    /* ci.dll finds files in catalogs by their sha-1 or sha-256 only. */
    if (!hash || (hash_size != 20 && hash_size != 32))
        return STATUS_INVALID_IMAGE_HASH_;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE old_mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    NTSTATUS status = lookup_hash_in_catalogs((const UCHAR *)hash, (ULONG)hash_size, reload, 0, roots,
                                              signer_policy_out, catalog_name_out, signing_time, tsa_policy_out,
                                              nullptr, nullptr);
    thread->PreviousMode = old_mode;
    return status == STATUS_NOT_FOUND ? STATUS_INVALID_IMAGE_HASH_ : status;
}

NTSTATUS NTAPI SeCiCheckSignedFile(PVOID hash, SIZE_T hash_size, ULONG algorithm, PVOID certificate, ULONG cert_size,
                                   PVOID signer_policy_out, PLARGE_INTEGER signing_time, PVOID tsa_policy_out)
{
    if (!hash || !hash_size || !certificate || cert_size < 8 || cert_size > MAX_SIGNATURE)
        return STATUS_INVALID_IMAGE_HASH_;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE old_mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    NTSTATUS status = verify_authenticode_blob((const UCHAR *)certificate, cert_size, (const UCHAR *)hash,
                                               (ULONG)hash_size, algorithm, nullptr, 0, ANY_ROOT,
                                               signer_policy_out, tsa_policy_out, signing_time, nullptr, nullptr,
                                               nullptr, nullptr, nullptr);
    thread->PreviousMode = old_mode;
    return status;
}

#define STATUS_MAPPED_ALIGNMENT_ ((NTSTATUS)0xC0000220L)

static USHORT hvci_rd16(const UCHAR *p)
{
  USHORT v;
  memcpy(&v, p, sizeof(v));
  return v;
}

static ULONG hvci_rd32(const UCHAR *p)
{
  ULONG v;
  memcpy(&v, p, sizeof(v));
  return v;
}

/* Matches ci.dll CiCheckNtHeaderForHvciCompliance and
 * CiCreateHvciComplianceStatusCode.
 */
NTSTATUS SeCiCheckHvciCompliance(const UCHAR *image, ULONG size)
{
  if (!image || size < 0x40u)
    return STATUS_INVALID_IMAGE_FORMAT;
  if (hvci_rd16(image) != IMAGE_DOS_SIGNATURE)
    return STATUS_INVALID_IMAGE_FORMAT;
  ULONG lfanew = hvci_rd32(image + 0x3Cu);
  if (lfanew < 0x40u || lfanew > size || size - lfanew < 0x1Au)
    return STATUS_INVALID_IMAGE_FORMAT;
  const UCHAR *nt = image + lfanew;
  ULONG nt_avail = size - lfanew;
  if (hvci_rd32(nt) != IMAGE_NT_SIGNATURE)
    return STATUS_INVALID_IMAGE_FORMAT;

  USHORT num_sections = hvci_rd16(nt + 6u);
  USHORT opt_size = hvci_rd16(nt + 20u);
  USHORT magic = hvci_rd16(nt + 24u);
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
    return STATUS_INVALID_IMAGE_FORMAT;
  }
  if (opt_size < min_opt || (ULONG64)24u + opt_size > nt_avail)
    return STATUS_INVALID_IMAGE_FORMAT;
  ULONG sec_off = 24u + opt_size;
  if ((ULONG64)sec_off + (ULONG64)num_sections * 40u > nt_avail)
    return STATUS_INVALID_IMAGE_FORMAT;

  ULONG sec_align = hvci_rd32(nt + 56u);
  ULONG size_of_headers = hvci_rd32(nt + 84u);
  if (sec_align == 0 || (sec_align & 0xFFFu) != 0)
    flags |= 0x002u;

  ULONG iat_va = 0;
  ULONG iat_end = 0;
  ULONG rva_count = hvci_rd32(nt + rva_count_off);
  if (rva_count > IMAGE_DIRECTORY_ENTRY_IAT &&
      (ULONG64)iat_off + 8u <= (ULONG64)24u + opt_size) {
    iat_va = hvci_rd32(nt + iat_off);
    if (iat_va != 0) {
      ULONG iat_sz = hvci_rd32(nt + iat_off + 4u);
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
    ULONG vsize = hvci_rd32(sec + 8u);
    ULONG va = hvci_rd32(sec + 12u);
    ULONG raw_sz = hvci_rd32(sec + 16u);
    ULONG raw_ptr = hvci_rd32(sec + 20u);
    ULONG ch = hvci_rd32(sec + 36u);

    if ((va & align_mask) != 0)
      flags |= 0x004u;
    ULONG sec_page = va >> 12;
    if (sec_page < prev_end_page)
      flags |= 0x200u;
    prev_end_page = sec_page + (vsize >> 12) + ((vsize & 0xFFFu) != 0);

    if ((ch & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)) ==
        (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)) {
      if (!(ch & IMAGE_SCN_MEM_DISCARDABLE))
        flags |= 0x008u;
      if (ch & IMAGE_SCN_MEM_SHARED)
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

    if (iat_end != 0 && (ch & IMAGE_SCN_MEM_EXECUTE) != 0) {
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
    return STATUS_SECTION_PROTECTION;
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI SeCiValidateFileObject(PFILE_OBJECT file, ULONG policy_flags, UCHAR requested_level,
                                      PVOID signer_policy_out, PVOID tsa_policy_out, PLARGE_INTEGER signing_time,
                                      PUCHAR thumbprint, PULONG thumbprint_size, PULONG thumbprint_algorithm)
{
    if (!file)
        return STATUS_INVALID_PARAMETER;
    HANDLE h = nullptr;
    NTSTATUS status = ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0, IoFileObjectTypeObject, KernelMode,
                                            &h);
    if (!NT_SUCCESS(status))
        return status;

    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE old_mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;

    SIGNING_ENTRY st = {};
    UCHAR *table = nullptr;
    status = file_state(h, &st);
    if (!NT_SUCCESS(status))
        goto done;

    DIGEST last = {};
    IMAGE m = {.File = h, .Size = st.Size.QuadPart, .Last = &last};
    if (!image_layout(&m)) {
        status = STATUS_INVALID_IMAGE_HASH_;
        goto done;
    }
    if (VslIsHvciEnabled() && (policy_flags & 1u)) {
      ULONG hdr_len = m.Size < 0x4000 ? (ULONG)m.Size : 0x4000u;
      UCHAR *hdr = ExAllocatePool2(POOL_FLAG_PAGED, hdr_len, 'cSiC');
      if (!hdr) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
      }
      status = read_at(m.File, 0, hdr, hdr_len);
      if (NT_SUCCESS(status))
        status = SeCiCheckHvciCompliance(hdr, hdr_len);
      ExFreePool(hdr);
      if (!NT_SUCCESS(status))
        goto done;
    }
    ULONG roots = accepted_roots(policy_flags, requested_level);
    UCHAR level = 0;
    UCHAR sig_type = 0;
    status = STATUS_INVALID_IMAGE_HASH_;
    UNVERIFIED_FILE unverified = {
      .FileId = st.FileId,
      .Created = st.Created,
      .Changed = st.Changed,
      .LastWrite = st.LastWrite,
      .Size = st.Size,
      .Stores = m.SignatureSize ? root_stores_stamp() : 0,
      .Roots = m.SignatureSize ? roots : 0,
      .Level = m.SignatureSize ? requested_level : 0,
    };
    if (known_unverified(&unverified))
      goto done;
    if (m.SignatureSize && m.SignatureSize <= MAX_SIGNATURE &&
        m.SignatureSize >= 8 &&
        (LONG64)m.SignatureAt + m.SignatureSize <= m.Size) {
      table = ExAllocatePool2(POOL_FLAG_PAGED, m.SignatureSize, 'cSiC');
      if (!table) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
      }
      if (NT_SUCCESS(read_at(m.File, m.SignatureAt, table, m.SignatureSize))) {
        status = verify_authenticode_blob(
            table, m.SignatureSize, nullptr, 0, 0, &m, requested_level, roots,
            signer_policy_out, tsa_policy_out, signing_time, thumbprint,
            thumbprint_size, thumbprint_algorithm, &level, st.Thumbprint);
        if (NT_SUCCESS(status))
          sig_type = 1; /* SeImageSignatureEmbedded */
      }
    }
    if (!NT_SUCCESS(status) && status != STATUS_BUFFER_TOO_SMALL) {
      BOOLEAN refused = status == STATUS_INVALID_IMAGE_HASH_;
      UCHAR img_hash[MIME_HASH_MAX_DIGEST];
      const MimeHashAlg *algs[2] = {&mime_sha256, &mime_sha1};
      ULONG unlisted = 0;
      status = STATUS_INVALID_IMAGE_HASH_;
      for (ULONG a = 0; a < 2; a++) {
        if (!image_hash(&m, algs[a], img_hash))
          continue;
        status = lookup_hash_in_catalogs(
            img_hash, (ULONG)algs[a]->digest_size, FALSE, requested_level,
            roots, signer_policy_out, nullptr, signing_time, tsa_policy_out,
            &level, st.Thumbprint);
        unlisted += status == STATUS_NOT_FOUND;
        if (NT_SUCCESS(status)) {
          sig_type = level >= LEVEL_WINDOWS ? 7 : 3;
          if (thumbprint_algorithm)
            *thumbprint_algorithm = calg_of(algs[a]);
          if (thumbprint_size) {
            ULONG needed = (ULONG)algs[a]->digest_size;
            if (*thumbprint_size < needed) {
              *thumbprint_size = needed;
              status = STATUS_BUFFER_TOO_SMALL;
              break;
            }
            *thumbprint_size = needed;
            if (thumbprint)
              memcpy(thumbprint, img_hash, needed);
          }
          break;
        }
      }
      if (refused && unlisted == RTL_NUMBER_OF(algs))
        note_unverified(&unverified);
      if (!NT_SUCCESS(status) && status != STATUS_BUFFER_TOO_SMALL)
        status = STATUS_INVALID_IMAGE_HASH_;
    }
    if (NT_SUCCESS(status)) {
      st.Level = level;
      st.SignatureType = sig_type;
      st.HasThumbprint = TRUE;
      cache_signing_entry(&st);
    }

done:
    if (table)
        ExFreePool(table);
    thread->PreviousMode = old_mode;
    ZwClose(h);
    if (!NT_SUCCESS(status) && status != STATUS_BUFFER_TOO_SMALL &&
        ((policy_flags & 1u) || requested_level != 0))
      SeNotifyImageVerificationBlockInfo(file, status);
    return status;
}

BOOLEAN SeCiComputePeHash(PFILE_OBJECT file, PUCHAR hash_out, PULONG hash_len,
                          PULONG hash_alg)
{
  if (!file || !hash_out || !hash_len || *hash_len < mime_sha256.digest_size)
    return FALSE;
  HANDLE h = nullptr;
  if (!NT_SUCCESS(ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0,
                                        IoFileObjectTypeObject, KernelMode,
                                        &h))) {
    return FALSE;
  }
  PKTHREAD thread = KiCurrentThread();
  KPROCESSOR_MODE old_mode = thread->PreviousMode;
  thread->PreviousMode = KernelMode;
  BOOLEAN ok = FALSE;
  SIGNING_ENTRY st = {};
  if (NT_SUCCESS(file_state(h, &st))) {
    IMAGE m = {h, st.Size.QuadPart};
    if (image_layout(&m) && image_hash(&m, &mime_sha256, hash_out)) {
      *hash_len = (ULONG)mime_sha256.digest_size;
      if (hash_alg)
        *hash_alg = calg_of(&mime_sha256);
      ok = TRUE;
    }
  }
  thread->PreviousMode = old_mode;
  ZwClose(h);
  return ok;
}

BOOLEAN SeGetFileSignatureInfo(PFILE_OBJECT file, PUCHAR level_out,
                               PUCHAR type_out, PBOOLEAN section_miss)
{
  if (level_out)
    *level_out = 0;
  if (type_out)
    *type_out = 0;
  if (!file)
    return FALSE;
  HANDLE h = nullptr;
  if (!NT_SUCCESS(ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0,
                                        IoFileObjectTypeObject, KernelMode,
                                        &h)))
    return FALSE;
  SIGNING_ENTRY found = {};
  NTSTATUS st = cached_level(h, &found);
  /* A shared image keeps the same bytes across opens. Remember a metadata
   * miss only for that section and still pick up new cached levels. */
  if (!NT_SUCCESS(st) && KeGetCurrentIrql() == PASSIVE_LEVEL &&
      !(section_miss && __atomic_load_n(section_miss, __ATOMIC_ACQUIRE))) {
    NTSTATUS result = SeCiValidateFileObject(
      file, 0, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
    );
    if (NT_SUCCESS(result))
      st = cached_level(h, &found);
    else if (section_miss && result == STATUS_INVALID_IMAGE_HASH_)
      __atomic_store_n(section_miss, TRUE, __ATOMIC_RELEASE);
  }
  ZwClose(h);
  if (!NT_SUCCESS(st))
    return FALSE;
  UCHAR lvl = found.Level;
  UCHAR typ = found.SignatureType;
  if (lvl == LEVEL_UNSIGNED_CACHED) {
    lvl = 1; /* SE_SIGNING_LEVEL_UNSIGNED */
    typ = 0;
  }
  else if (lvl >= LEVEL_AUTHENTICODE && typ == 0) {
    typ = lvl >= LEVEL_WINDOWS ? 7 : 1;
  }
  if (level_out)
    *level_out = lvl & 0x0Fu;
  if (type_out)
    *type_out = typ & 0x07u;
  return TRUE;
}

UCHAR SeGetFileSigningLevel(PFILE_OBJECT file)
{
  if (!file)
    return 0;
  UCHAR thumb[64] = {};
  ULONG thumb_size = sizeof(thumb), thumb_alg = 0;
  NTSTATUS st = SeCiValidateFileObject(file, 0, LEVEL_AUTHENTICODE, nullptr,
                                       nullptr, nullptr, thumb, &thumb_size,
                                       &thumb_alg);
  if (!NT_SUCCESS(st))
    return 0;
  HANDLE h = nullptr;
  if (!NT_SUCCESS(ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0,
                                        IoFileObjectTypeObject, KernelMode,
                                        &h)))
    return LEVEL_AUTHENTICODE;
  SIGNING_ENTRY found = {};
  UCHAR level = NT_SUCCESS(cached_level(h, &found)) ? found.Level
                                                    : LEVEL_AUTHENTICODE;
  ZwClose(h);
  return level;
}

static UCHAR verify_system_binary(PCWSTR path, UCHAR min_level)
{
  UNICODE_STRING u;
  RtlInitUnicodeString(&u, path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  HANDLE h = nullptr;
  IO_STATUS_BLOCK io = {};
  NTSTATUS st = ZwOpenFile(&h, FILE_READ_DATA_ | SYNCHRONIZE, &oa, &io,
                           FILE_SHARE_READ | FILE_SHARE_DELETE,
                           FILE_SYNCHRONOUS_IO_NONALERT);
  if (!NT_SUCCESS(st))
    return 0;
  PFILE_OBJECT file = nullptr;
  st = ObReferenceObjectByHandle(h, 0, IoFileObjectTypeObject, KernelMode,
                                 (PVOID *)&file, nullptr);
  UCHAR level = 0;
  if (NT_SUCCESS(st) && file) {
    UCHAR thumb[64] = {};
    ULONG thumb_size = sizeof(thumb), thumb_alg = 0;
    st = SeCiValidateFileObject(file, 0, min_level, nullptr, nullptr, nullptr,
                                thumb, &thumb_size, &thumb_alg);
    if (NT_SUCCESS(st)) {
      SIGNING_ENTRY found = {};
      if (NT_SUCCESS(cached_level(h, &found)))
        level = found.Level;
      else
        level = min_level;
    }
    ObDereferenceObject(file);
  }
  ZwClose(h);
  return level;
}

void SepVerifyKernelSignature(void)
{
  UCHAR level = verify_system_binary(L"\\SystemRoot\\System32\\ntoskrnl.exe",
                                     LEVEL_WINDOWS);
  PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
  PKLDR_DATA_TABLE_ENTRY bk = MiBackingKernelModule();
  if (level >= LEVEL_WINDOWS) {
    HalBootInfo->kernel_signed = 1;
    HalBootInfo->kernel_sig_level = level;
    HalBootInfo->kernel_sig_type = 1;
    USHORT sig_info = (USHORT)((1u << 4) | (level & 0xFu));
    if (km)
      km->SignatureInfo = sig_info;
    if (bk && bk != km)
      bk->SignatureInfo = sig_info;
  }
  else if (HalBootInfo->kernel_signed) {
    KiLogPrintf("kernel signature verification warning: ntoskrnl.exe failed crypto check");
  }

  UCHAR ci_level = verify_system_binary(L"\\SystemRoot\\System32\\ci.dll",
                                        LEVEL_WINDOWS);
  if (ci_level >= LEVEL_WINDOWS) {
    PKLDR_DATA_TABLE_ENTRY ci = MiFindLoadedImage("CI.DLL");
    if (ci)
      ci->SignatureInfo = (USHORT)((1u << 4) | (ci_level & 0xFu));
  }
}

typedef struct SI_POLICY_CACHED_ {
  PUCHAR Data;
  ULONG Size;
  ULONG InnerOffset;
  ULONG InnerSize;
  UCHAR PolicyId[16];
  ULONG64 SigningFlags;
  ULONG OptionFlags;
  ULONG HvciOptions;
} SI_POLICY_CACHED_;

typedef struct SI_POLICY_FULL_HEADER_ {
  ULONG HeaderSize;
  ULONG PolicyCount;
} SI_POLICY_FULL_HEADER_;
MIME_STATIC_ASSERT(sizeof(SI_POLICY_FULL_HEADER_) == 8,
                   "SI_POLICY_FULL_HEADER_");

typedef struct SI_POLICY_DESCRIPTOR_ {
  ULONG DescriptorSize;
  ULONG PayloadSize;
  ULONG64 SigningFlags;
  ULONG InnerOffset;
  ULONG InnerSize;
  UCHAR PolicyId[16];
} SI_POLICY_DESCRIPTOR_;
MIME_STATIC_ASSERT(sizeof(SI_POLICY_DESCRIPTOR_) == 40,
                   "SI_POLICY_DESCRIPTOR_");

static const UCHAR OID_PKCS7_SIGNED_DATA[] = {
    0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02};

static const UCHAR k_si_default_policy_id[16] = {
    0xf8, 0x87, 0xfd, 0x60, 0x93, 0x45, 0xa0, 0x44,
    0x91, 0xb0, 0x2e, 0x0d, 0xa0, 0x22, 0xf2, 0x48};

static const PCWSTR g_si_policy_paths[] = {
    L"\\SystemRoot\\System32\\CodeIntegrity\\CIPolicies\\Active\\"
    L"{60FD87F8-4593-44A0-91B0-2E0DA022F248}.cip",
    L"\\SystemRoot\\System32\\CodeIntegrity\\driversipolicy.p7b",
    L"\\SystemRoot\\System32\\CodeIntegrity\\CIPolicies\\Active\\"
    L"{784C4414-79F4-4C32-A6A5-F0FB42A51D0D}.cip",
    L"\\SystemRoot\\System32\\CodeIntegrity\\CIPolicies\\Active\\"
    L"{1283AC0F-FFF1-49AE-ADA1-8A933130CAD6}.cip",
    L"\\SystemRoot\\System32\\CodeIntegrity\\CIPolicies\\Active\\"
    L"{0283AC0F-FFF1-49AE-ADA1-8A933130CAD6}.cip",
    L"\\SystemRoot\\System32\\CodeIntegrity\\VbsSiPolicy.p7b",
};

static FAST_MUTEX g_si_policy_lock;
static volatile LONG g_si_policy_lock_state;
static volatile BOOLEAN g_si_policies_loaded;
static SI_POLICY_CACHED_ g_si_policies[RTL_NUMBER_OF(g_si_policy_paths)];
static ULONG g_si_policy_count;

typedef struct SI_POLICY_READER_ {
  const UCHAR *Data;
  ULONG Size;
  ULONG Offset;
} SI_POLICY_READER_;

static BOOLEAN si_read_u32(SI_POLICY_READER_ *r, ULONG *out)
{
  if (r->Size - r->Offset < sizeof(ULONG))
    return FALSE;
  memcpy(out, r->Data + r->Offset, sizeof(ULONG));
  r->Offset += sizeof(ULONG);
  return TRUE;
}

static BOOLEAN si_skip(SI_POLICY_READER_ *r, ULONG n)
{
  if (r->Size - r->Offset < n)
    return FALSE;
  r->Offset += n;
  return TRUE;
}

static BOOLEAN si_skip_bytes(SI_POLICY_READER_ *r)
{
  ULONG n = 0;
  if (!si_read_u32(r, &n))
    return FALSE;
  ULONG pad = (0u - n) & 3u;
  if (n > r->Size - r->Offset || pad > r->Size - r->Offset - n)
    return FALSE;
  r->Offset += n + pad;
  return TRUE;
}

static BOOLEAN si_skip_wstr(SI_POLICY_READER_ *r)
{
  ULONG n = 0;
  if (!si_read_u32(r, &n) || n > 0xfffeu)
    return FALSE;
  ULONG tail = ((0u - n) & 3u) + 4u;
  if (n > r->Size - r->Offset || tail > r->Size - r->Offset - n)
    return FALSE;
  r->Offset += n + tail;
  return TRUE;
}

static BOOLEAN si_skip_u32_array(SI_POLICY_READER_ *r)
{
  ULONG n = 0;
  if (!si_read_u32(r, &n) || n > (r->Size - r->Offset) / sizeof(ULONG))
    return FALSE;
  r->Offset += n * sizeof(ULONG);
  return TRUE;
}

static BOOLEAN si_skip_signer_group(SI_POLICY_READER_ *r)
{
  ULONG n = 0;
  if (!si_read_u32(r, &n))
    return FALSE;
  for (ULONG i = 0; i < n; i++) {
    ULONG idx = 0;
    if (!si_read_u32(r, &idx) || !si_skip_u32_array(r))
      return FALSE;
  }
  return TRUE;
}

static BOOLEAN parse_si_policy_fields(const UCHAR *buf, ULONG size,
                                      ULONG *out_opts, ULONG *out_hvci)
{
  SI_POLICY_READER_ r = {buf, size, 0};
  ULONG fmt = 0;
  ULONG opts = 0;
  ULONG eku_cnt = 0;
  ULONG rule_cnt = 0;
  ULONG signer_cnt = 0;
  ULONG scen_cnt = 0;
  ULONG hdr_len = 0;
  if (!si_read_u32(&r, &fmt) || !si_skip(&r, 32) || !si_read_u32(&r, &opts) ||
      !si_read_u32(&r, &eku_cnt) || !si_read_u32(&r, &rule_cnt) ||
      !si_read_u32(&r, &signer_cnt) || !si_read_u32(&r, &scen_cnt) ||
      !si_skip(&r, 8) || !si_read_u32(&r, &hdr_len) ||
      hdr_len != r.Offset - 4u)
    return FALSE;
  *out_opts = opts;
  for (ULONG i = 0; i < eku_cnt; i++) {
    if (!si_skip_bytes(&r))
      return FALSE;
  }
  for (ULONG i = 0; i < rule_cnt; i++) {
    ULONG rtype = 0;
    if (!si_read_u32(&r, &rtype) || !si_skip_wstr(&r) || !si_skip(&r, 8) ||
        !si_skip_bytes(&r))
      return FALSE;
  }
  for (ULONG i = 0; i < signer_cnt; i++) {
    ULONG ind = 0;
    if (!si_read_u32(&r, &ind))
      return FALSE;
    if (ind == 0) {
      if (!si_skip_bytes(&r))
        return FALSE;
    }
    else {
      ULONG root = 0;
      if (!si_read_u32(&r, &root))
        return FALSE;
    }
    if (!si_skip_u32_array(&r) || !si_skip_wstr(&r) || !si_skip_wstr(&r) ||
        !si_skip_wstr(&r) || !si_skip_u32_array(&r))
      return FALSE;
  }
  if (!si_skip_u32_array(&r) || !si_skip_u32_array(&r))
    return FALSE;
  for (ULONG i = 0; i < scen_cnt; i++) {
    ULONG val = 0;
    ULONG hash_alg = 0;
    if (!si_read_u32(&r, &val) || !si_skip_u32_array(&r) ||
        !si_read_u32(&r, &hash_alg))
      return FALSE;
    for (ULONG g = 0; g < 3; g++) {
      if (!si_skip_signer_group(&r) || !si_skip_signer_group(&r) ||
          !si_skip_u32_array(&r))
        return FALSE;
    }
  }
  return si_read_u32(&r, out_hvci);
}

static BOOLEAN unwrap_si_policy_pkcs7(const UCHAR *blob, ULONG size,
                                      ULONG *inner_off, ULONG *inner_size)
{
  DER d = {blob, size};
  TLV outer, oid, ctx0, sd, skip, encap, e_oid, e_ctx0, oct;
  if (!der_take(&d, 0x30, &outer))
    return FALSE;
  DER o = der_of(&outer);
  if (!der_take(&o, 0x06, &oid) ||
      !oid_is(&oid, OID_PKCS7_SIGNED_DATA, sizeof(OID_PKCS7_SIGNED_DATA)) ||
      !der_take(&o, 0xa0, &ctx0))
    return FALSE;
  DER c0 = der_of(&ctx0);
  if (!der_take(&c0, 0x30, &sd))
    return FALSE;
  DER s = der_of(&sd);
  if (!der_next(&s, &skip) || !der_next(&s, &skip) ||
      !der_take(&s, 0x30, &encap))
    return FALSE;
  DER e = der_of(&encap);
  if (!der_take(&e, 0x06, &e_oid) || !der_take(&e, 0xa0, &e_ctx0))
    return FALSE;
  DER ec = der_of(&e_ctx0);
  if (!der_take(&ec, 0x04, &oct) || oct.Length < 44)
    return FALSE;
  *inner_off = (ULONG)(oct.Content - blob);
  *inner_size = (ULONG)oct.Length;
  return TRUE;
}

static BOOLEAN load_si_policy_file(PCWSTR path, SI_POLICY_CACHED_ *out)
{
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &name,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  IO_STATUS_BLOCK io = {};
  HANDLE fh = nullptr;
  NTSTATUS st = ZwCreateFile(&fh, FILE_READ_DATA | SYNCHRONIZE, &oa, &io,
                             nullptr, 0,
                             FILE_SHARE_READ | FILE_SHARE_WRITE |
                                 FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_NON_DIRECTORY_FILE |
                                 FILE_SYNCHRONOUS_IO_NONALERT,
                             nullptr, 0);
  if (!NT_SUCCESS(st))
    return FALSE;
  FILE_STANDARD_INFORMATION fsi = {};
  st = ZwQueryInformationFile(fh, &io, &fsi, sizeof(fsi),
                              FileStandardInformation);
  if (!NT_SUCCESS(st) || fsi.EndOfFile.QuadPart < 44 ||
      fsi.EndOfFile.QuadPart > (4ll << 20)) {
    ZwClose(fh);
    return FALSE;
  }
  ULONG fsz = (ULONG)fsi.EndOfFile.QuadPart;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_PAGED, fsz,
                               KI_TAG('S', 'i', 'P', 'o'));
  if (!buf) {
    ZwClose(fh);
    return FALSE;
  }
  st = read_at(fh, 0, buf, fsz);
  ZwClose(fh);
  if (!NT_SUCCESS(st)) {
    ExFreePool(buf);
    return FALSE;
  }
  memset(out, 0, sizeof(*out));
  out->Data = buf;
  out->Size = fsz;
  ULONG ioff = 0;
  ULONG isz = 0;
  if (unwrap_si_policy_pkcs7(buf, fsz, &ioff, &isz)) {
    out->InnerOffset = ioff;
    out->InnerSize = isz;
    out->SigningFlags = 0x0000000500000001ull;
    memcpy(out->PolicyId, buf + ioff + 4, sizeof(out->PolicyId));
    parse_si_policy_fields(buf + ioff, isz, &out->OptionFlags,
                           &out->HvciOptions);
  }
  else {
    out->InnerOffset = 0;
    out->InnerSize = fsz;
    out->SigningFlags = 0ull;
    memcpy(out->PolicyId, buf + 4, sizeof(out->PolicyId));
    parse_si_policy_fields(buf, fsz, &out->OptionFlags, &out->HvciOptions);
  }
  return TRUE;
}

static void ensure_si_policies_loaded(void)
{
  if (__atomic_load_n(&g_si_policies_loaded, __ATOMIC_ACQUIRE))
    return;
  if (__atomic_load_n(&g_si_policy_lock_state, __ATOMIC_ACQUIRE) != 2) {
    LONG expected = 0;
    if (__atomic_compare_exchange_n(&g_si_policy_lock_state, &expected, 1,
                                    FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      ExInitializeFastMutex(&g_si_policy_lock);
      __atomic_store_n(&g_si_policy_lock_state, 2, __ATOMIC_RELEASE);
    }
    else {
      while (__atomic_load_n(&g_si_policy_lock_state, __ATOMIC_ACQUIRE) != 2)
        KiPause();
    }
  }
  ExAcquireFastMutex(&g_si_policy_lock);
  if (!__atomic_load_n(&g_si_policies_loaded, __ATOMIC_RELAXED)) {
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE old_mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    ULONG limit = RTL_NUMBER_OF(g_si_policy_paths);
    if (!VslIsVsmEnabled() && limit > 0)
      limit--;
    ULONG loaded = 0;
    for (ULONG i = 0; i < limit; i++) {
      if (load_si_policy_file(g_si_policy_paths[i], &g_si_policies[loaded]))
        loaded++;
    }
    thread->PreviousMode = old_mode;
    g_si_policy_count = loaded;
    if (loaded > 0)
      __atomic_store_n(&g_si_policies_loaded, TRUE, __ATOMIC_RELEASE);
  }
  ExReleaseFastMutex(&g_si_policy_lock);
}

NTSTATUS SeCiQueryPoliciesFull(BOOLEAN signed_only, PVOID buffer, ULONG length,
                               PULONG returned)
{
  ensure_si_policies_loaded();
  ULONG count = g_si_policy_count;
  if (!count) {
    ULONG zero = 0;
    if (returned) {
      NTSTATUS st = KiCopyToUser(returned, &zero, sizeof(zero));
      if (!NT_SUCCESS(st))
        return st;
    }
    return STATUS_SUCCESS;
  }

  ULONG total = sizeof(SI_POLICY_FULL_HEADER_);
  for (ULONG i = 0; i < count; i++) {
    const SI_POLICY_CACHED_ *p = &g_si_policies[i];
    ULONG payload = (signed_only && p->SigningFlags) ? p->Size : p->InnerSize;
    total += sizeof(SI_POLICY_DESCRIPTOR_) + payload;
  }

  if (length < total) {
    if (returned)
      KiCopyToUser(returned, &total, sizeof(total));
    return STATUS_INFO_LENGTH_MISMATCH;
  }

  SI_POLICY_FULL_HEADER_ hdr = {sizeof(SI_POLICY_FULL_HEADER_), count};
  NTSTATUS st = KiCopyToUser(buffer, &hdr, sizeof(hdr));
  if (!NT_SUCCESS(st))
    return st;

  ULONG pos = sizeof(hdr);
  for (ULONG i = 0; i < count; i++) {
    const SI_POLICY_CACHED_ *p = &g_si_policies[i];
    BOOLEAN use_signed = signed_only && p->SigningFlags != 0;
    ULONG payload = use_signed ? p->Size : p->InnerSize;
    const UCHAR *src = use_signed ? p->Data : (p->Data + p->InnerOffset);
    SI_POLICY_DESCRIPTOR_ desc = {};
    desc.DescriptorSize = sizeof(SI_POLICY_DESCRIPTOR_);
    desc.PayloadSize = payload;
    desc.SigningFlags = p->SigningFlags;
    if (use_signed && p->InnerOffset) {
      desc.InnerOffset = p->InnerOffset;
      desc.InnerSize = p->InnerSize;
    }
    memcpy(desc.PolicyId, p->PolicyId, sizeof(desc.PolicyId));
    st = KiCopyToUser((PUCHAR)buffer + pos, &desc, sizeof(desc));
    if (!NT_SUCCESS(st))
      return st;
    pos += sizeof(desc);
    st = KiCopyToUser((PUCHAR)buffer + pos, src, payload);
    if (!NT_SUCCESS(st))
      return st;
    pos += payload;
  }

  if (returned) {
    st = KiCopyToUser(returned, &total, sizeof(total));
    if (!NT_SUCCESS(st))
      return st;
  }
  return STATUS_SUCCESS;
}

ULONG SeCiQueryHvciPolicyOptions(void)
{
  ensure_si_policies_loaded();
  ULONG result = 0;
  ULONG count = g_si_policy_count;
  for (ULONG i = 0; i < count; i++) {
    const SI_POLICY_CACHED_ *p = &g_si_policies[i];
    if (memcmp(p->PolicyId, k_si_default_policy_id, sizeof(p->PolicyId)) == 0)
      continue;
    if (p->OptionFlags & 0x40000000u)
      continue;
    ULONG hvci = p->HvciOptions;
    ULONG mode = hvci & 3u;
    if (!mode)
      continue;
    if (!(result & 3u))
      result = hvci;
    if (!(hvci & 4u))
      result &= ~4u;
    if (!(hvci & 8u))
      result &= ~8u;
    result |= mode;
  }
  return result;
}
