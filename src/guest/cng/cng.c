#include <mime/ddk.h>
#include "rtl.h"
#include <crypto/crypto.h>

#define STATUS_INVALID_SIGNATURE_ ((NTSTATUS)0xC000A000L)
#define STATUS_AUTH_TAG_MISMATCH_ ((NTSTATUS)0xC000A002L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_BUFFER_SIZE_ ((NTSTATUS)0xC0000206L)

#define BCRYPT_ALG_HANDLE_HMAC_FLAG 0x8
#define BCRYPT_HASH_REUSABLE_FLAG 0x20
#define BCRYPT_MULTI_FLAG 0x40
#define BCRYPT_PROV_DISPATCH 0x1
#define BCRYPT_BLOCK_PADDING 0x1
#define BCRYPT_PAD_PKCS1 0x2
#define BCRYPT_PAD_OAEP 0x4
#define BCRYPT_PAD_PSS 0x8
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x2
#define BCRYPT_AUTH_MODE_CHAIN_CALLS_FLAG 0x1
#define BCRYPT_AUTH_MODE_IN_PROGRESS_FLAG 0x2
#define BCRYPT_RSAPUBLIC_MAGIC 0x31415352
#define BCRYPT_KEY_DATA_BLOB_MAGIC 0x4D42444Bu
#define BCRYPT_KEY_DATA_BLOB_VERSION1 1u
#define BCRYPT_OPERATION_TYPE_HASH 1u
#define BCRYPT_HASH_OPERATION_HASH_DATA 1u
#define BCRYPT_HASH_OPERATION_FINISH_HASH 2u

#define KDF_HASH_ALGORITHM 0x0u
#define KDF_SECRET_PREPEND 0x1u
#define KDF_SECRET_APPEND 0x2u
#define KDF_HMAC_KEY 0x3u
#define KDF_TLS_PRF_LABEL 0x4u
#define KDF_TLS_PRF_SEED 0x5u
#define KDF_LABEL 0xDu
#define KDF_CONTEXT 0xEu
#define KDF_SALT 0xFu
#define KDF_ITERATION_COUNT 0x10u
#define KDF_HKDF_SALT 0x13u
#define KDF_HKDF_INFO 0x14u
#define KDF_USE_SECRET_AS_HMAC_KEY_FLAG 0x1u

typedef enum {
  ALG_HASH,
  ALG_RSA,
  ALG_ECDSA,
  ALG_RNG,
  ALG_CIPHER,
  ALG_KDF,
} ALG_KIND;

typedef enum {
  CHAIN_NA = 0,
  CHAIN_CBC,
  CHAIN_ECB,
  CHAIN_CFB,
  CHAIN_GCM,
  CHAIN_CCM,
} CHAIN_MODE;

typedef enum {
  CIPHER_NONE = 0,
  CIPHER_AES,
  CIPHER_DES,
  CIPHER_3DES,
  CIPHER_3DES_112,
  CIPHER_DESX,
  CIPHER_RC4,
} CIPHER_KIND;

typedef enum {
  KDF_NONE = 0,
  KDF_PBKDF2,
  KDF_HKDF,
  KDF_SP800108,
  KDF_SP80056A,
  KDF_CAPI,
  KDF_TLS11,
  KDF_TLS12,
} KDF_KIND;

typedef struct ALG_INFO {
  const WCHAR *Name;
  ALG_KIND Kind;
  const MimeHashAlg *Hash;
  const MimeEcCurve *const *Curve;
  ULONG ObjectLength, HmacObjectLength;
  CIPHER_KIND Cipher;
  KDF_KIND Kdf;
  ULONG BlockSize;
} ALG_INFO;

static const MimeEcCurve *const g_p256 = &mime_p256, *const g_p384 = &mime_p384, *const g_p521 = &mime_p521;

static const ALG_INFO g_algorithms[] = {
  {L"MD4", ALG_HASH, &mime_md4, nullptr, 240, 304, CIPHER_NONE, KDF_NONE, 0},
  {L"MD5", ALG_HASH, &mime_md5, nullptr, 240, 304, CIPHER_NONE, KDF_NONE, 0},
  {L"SHA1", ALG_HASH, &mime_sha1, nullptr, 256, 352, CIPHER_NONE, KDF_NONE, 0},
  {L"SHA256", ALG_HASH, &mime_sha256, nullptr, 256, 352, CIPHER_NONE, KDF_NONE,
   0},
  {L"SHA384", ALG_HASH, &mime_sha384, nullptr, 352, 512, CIPHER_NONE, KDF_NONE,
   0},
  {L"SHA512", ALG_HASH, &mime_sha512, nullptr, 352, 512, CIPHER_NONE, KDF_NONE,
   0},
  {L"RSA", ALG_RSA, nullptr, nullptr, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"RSA_SIGN", ALG_RSA, nullptr, nullptr, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"ECDSA_P256", ALG_ECDSA, nullptr, &g_p256, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"ECDSA_P384", ALG_ECDSA, nullptr, &g_p384, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"ECDSA_P521", ALG_ECDSA, nullptr, &g_p521, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"ECDSA", ALG_ECDSA, nullptr, nullptr, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"RNG", ALG_RNG, nullptr, nullptr, 0, 0, CIPHER_NONE, KDF_NONE, 0},
  {L"AES", ALG_CIPHER, nullptr, nullptr, 640, 0, CIPHER_AES, KDF_NONE, 16},
  {L"DES", ALG_CIPHER, nullptr, nullptr, 256, 0, CIPHER_DES, KDF_NONE, 8},
  {L"3DES", ALG_CIPHER, nullptr, nullptr, 384, 0, CIPHER_3DES, KDF_NONE, 8},
  {L"3DES_112", ALG_CIPHER, nullptr, nullptr, 384, 0, CIPHER_3DES_112,
   KDF_NONE, 8},
  {L"DESX", ALG_CIPHER, nullptr, nullptr, 256, 0, CIPHER_DESX, KDF_NONE, 8},
  {L"RC4", ALG_CIPHER, nullptr, nullptr, 384, 0, CIPHER_RC4, KDF_NONE, 1},
  {L"PBKDF2", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE, KDF_PBKDF2, 0},
  {L"HKDF", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE, KDF_HKDF, 0},
  {L"SP800_108_CTR_HMAC", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE,
   KDF_SP800108, 0},
  {L"SP800_56A_CONCAT", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE,
   KDF_SP80056A, 0},
  {L"CAPI_KDF", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE, KDF_CAPI, 0},
  {L"TLS1_1_KDF", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE, KDF_TLS11, 0},
  {L"TLS1_2_KDF", ALG_KDF, nullptr, nullptr, 256, 0, CIPHER_NONE, KDF_TLS12, 0},
};

#define ALG_MAGIC 0x484C4741
#define HASH_MAGIC 0x48534148
#define MULTI_HASH_MAGIC 0x4853484Du
#define KEY_MAGIC 0x5059454B
#define SECRET_MAGIC 0x54524353u

typedef struct ALG {
  ULONG Magic;
  const ALG_INFO *Info;
  BOOLEAN Hmac, Reusable;
  CHAIN_MODE Chain;
} ALG;

typedef struct HASH {
  ULONG Magic;
  const ALG *Alg;
  BOOLEAN Reusable;
  MimeHashCtx Ctx;
  MimeHmac *Hmac;
} HASH;

typedef struct MULTI_HASH {
  ULONG Magic;
  const ALG *Alg;
  ULONG Count;
  HASH *Slots;
} MULTI_HASH;

typedef struct KEY {
  ULONG Magic;
  const ALG *Alg;
  MimeRsa *Rsa;
  MimeEcKey Ec;
  CHAIN_MODE Chain;
  ULONG MsgBlockLen;
  PUCHAR Secret;
  ULONG SecretLen;
  const MimeHashAlg *HkdfHash;
  UCHAR HkdfPrk[MIME_HASH_MAX_DIGEST];
  ULONG HkdfPrkLen;
  BOOLEAN HkdfFinalized;
  MimeGcm Gcm;
  union {
    MimeAes Aes;
    MimeDes Des;
    MimeDes3 Des3;
    MimeDesx Desx;
    MimeRc4 Rc4;
  } Sym;
} KEY;

typedef struct SECRET {
  ULONG Magic;
  PUCHAR Data;
  ULONG Size;
} SECRET;

void *mime_crypto_alloc(size_t size)
{
    void *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, 'gnCM');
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
    MimeRandomBytes(out, (ULONG)size);
    return true;
}

/*
 * the pseudo handles of windows 10, which name an algorithm without opening it: the hashes from 0x21 by 0x10, their
 * hmacs from 0x91, the generator 0x81.
 */
static ALG g_pseudo[40];

static const ALG *pseudo_handle(ULONG_PTR value)
{
  if (value >= 0x1000 || (value & 0xF) != 1)
    return nullptr;
  static const struct {
    ULONG_PTR Value;
    const WCHAR *Name;
    BOOLEAN Hmac;
    CHAIN_MODE Chain;
  } table[] = {
    {0x011, L"MD4", FALSE, CHAIN_NA},
    {0x021, L"MD5", FALSE, CHAIN_NA},
    {0x031, L"SHA1", FALSE, CHAIN_NA},
    {0x041, L"SHA256", FALSE, CHAIN_NA},
    {0x051, L"SHA384", FALSE, CHAIN_NA},
    {0x061, L"SHA512", FALSE, CHAIN_NA},
    {0x071, L"RC4", FALSE, CHAIN_NA},
    {0x081, L"RNG", FALSE, CHAIN_NA},
    {0x091, L"MD5", TRUE, CHAIN_NA},
    {0x0A1, L"SHA1", TRUE, CHAIN_NA},
    {0x0B1, L"SHA256", TRUE, CHAIN_NA},
    {0x0C1, L"SHA384", TRUE, CHAIN_NA},
    {0x0D1, L"SHA512", TRUE, CHAIN_NA},
    {0x0E1, L"RSA", FALSE, CHAIN_NA},
    {0x0F1, L"ECDSA", FALSE, CHAIN_NA},
    {0x131, L"MD4", TRUE, CHAIN_NA},
    {0x141, L"3DES", FALSE, CHAIN_CBC},
    {0x151, L"3DES", FALSE, CHAIN_ECB},
    {0x161, L"3DES", FALSE, CHAIN_CFB},
    {0x171, L"3DES_112", FALSE, CHAIN_CBC},
    {0x181, L"3DES_112", FALSE, CHAIN_ECB},
    {0x191, L"3DES_112", FALSE, CHAIN_CFB},
    {0x1A1, L"AES", FALSE, CHAIN_CBC},
    {0x1B1, L"AES", FALSE, CHAIN_ECB},
    {0x1C1, L"AES", FALSE, CHAIN_CFB},
    {0x1D1, L"AES", FALSE, CHAIN_CCM},
    {0x1E1, L"AES", FALSE, CHAIN_GCM},
    {0x1F1, L"DES", FALSE, CHAIN_CBC},
    {0x201, L"DES", FALSE, CHAIN_ECB},
    {0x211, L"DES", FALSE, CHAIN_CFB},
    {0x221, L"DESX", FALSE, CHAIN_CBC},
    {0x231, L"DESX", FALSE, CHAIN_ECB},
    {0x241, L"DESX", FALSE, CHAIN_CFB},
    {0x321, L"CAPI_KDF", FALSE, CHAIN_NA},
    {0x331, L"PBKDF2", FALSE, CHAIN_NA},
    {0x341, L"SP800_108_CTR_HMAC", FALSE, CHAIN_NA},
    {0x351, L"SP800_56A_CONCAT", FALSE, CHAIN_NA},
    {0x361, L"TLS1_1_KDF", FALSE, CHAIN_NA},
    {0x371, L"TLS1_2_KDF", FALSE, CHAIN_NA},
    {0x391, L"HKDF", FALSE, CHAIN_NA},
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(table); i++) {
    if (table[i].Value != value)
      continue;
    ALG *a = &g_pseudo[i];
    if (!a->Info) {
      for (ULONG j = 0; j < RTL_NUMBER_OF(g_algorithms); j++) {
        if (!wcscmp(g_algorithms[j].Name, table[i].Name))
          a->Info = &g_algorithms[j];
      }
      a->Hmac = table[i].Hmac;
      a->Chain = table[i].Chain;
      a->Magic = ALG_MAGIC;
    }
    return a;
  }
  return nullptr;
}

static const ALG *alg_of(PVOID handle)
{
    const ALG *pseudo = pseudo_handle((ULONG_PTR)handle);
    if (pseudo)
        return pseudo;
    const ALG *a = handle;
    return a && (ULONG_PTR)handle >= 0x1000 && a->Magic == ALG_MAGIC ? a : nullptr;
}

static HASH *hash_of(PVOID handle)
{
    HASH *h = handle;
    return h && h->Magic == HASH_MAGIC ? h : nullptr;
}

static MULTI_HASH *multi_hash_of(PVOID handle)
{
  MULTI_HASH *mh = handle;
  return mh && (ULONG_PTR)handle >= 0x1000 && mh->Magic == MULTI_HASH_MAGIC
             ? mh
             : nullptr;
}

static KEY *key_of(PVOID handle)
{
  KEY *k = handle;
  return k && (ULONG_PTR)handle >= 0x1000 && k->Magic == KEY_MAGIC ? k
                                                                   : nullptr;
}

static SECRET *secret_of(PVOID handle)
{
  SECRET *s = handle;
  return s && (ULONG_PTR)handle >= 0x1000 && s->Magic == SECRET_MAGIC
             ? s
             : nullptr;
}

NTSTATUS NTAPI BCryptOpenAlgorithmProvider(PVOID *handle, PCWSTR id,
                                           PCWSTR implementation, ULONG flags)
{
  ULONG allow = BCRYPT_ALG_HANDLE_HMAC_FLAG | BCRYPT_HASH_REUSABLE_FLAG |
                BCRYPT_MULTI_FLAG | BCRYPT_PROV_DISPATCH;
  if (!handle || !id || (flags & ~allow))
    return STATUS_INVALID_PARAMETER;
  if (implementation &&
      _wcsicmp(implementation, L"Microsoft Primitive Provider"))
    return STATUS_NOT_FOUND_;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_algorithms); i++) {
    const ALG_INFO *info = &g_algorithms[i];
    if (_wcsicmp(info->Name, id))
      continue;
    if ((flags & BCRYPT_ALG_HANDLE_HMAC_FLAG) && info->Kind != ALG_HASH)
      return STATUS_NOT_FOUND_;
    ALG *a = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*a), 'lAgC');
    if (!a)
      return STATUS_NO_MEMORY;
    a->Magic = ALG_MAGIC;
    a->Info = info;
    a->Hmac = (flags & BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0;
    a->Reusable = (flags & BCRYPT_HASH_REUSABLE_FLAG) != 0;
    if (info->Kind == ALG_CIPHER)
      a->Chain = info->Cipher == CIPHER_RC4 ? CHAIN_NA : CHAIN_CBC;
    else
      a->Chain = CHAIN_NA;
    *handle = a;
    return STATUS_SUCCESS;
  }
  return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI BCryptCloseAlgorithmProvider(PVOID handle, ULONG flags)
{
    (void)flags;
    if (pseudo_handle((ULONG_PTR)handle))
        return STATUS_INVALID_HANDLE;
    ALG *a = (ALG *)alg_of(handle);
    if (!a)
        return STATUS_INVALID_HANDLE;
    a->Magic = 0;
    ExFreePool(a);
    return STATUS_SUCCESS;
}

static NTSTATUS put_ulong(ULONG value, PUCHAR out, ULONG size, PULONG result)
{
    *result = sizeof(ULONG);
    if (!out)
        return STATUS_SUCCESS;
    if (size < sizeof(ULONG))
        return STATUS_BUFFER_TOO_SMALL;
    memcpy(out, &value, sizeof(value));
    return STATUS_SUCCESS;
}

static NTSTATUS put_string(const WCHAR *text, PUCHAR out, ULONG size, PULONG result)
{
    ULONG bytes = (ULONG)(wcslen(text) + 1) * sizeof(WCHAR);
    *result = bytes;
    if (!out)
        return STATUS_SUCCESS;
    if (size < bytes)
        return STATUS_BUFFER_TOO_SMALL;
    memcpy(out, text, bytes);
    return STATUS_SUCCESS;
}

static const WCHAR *chain_name(CHAIN_MODE mode)
{
  switch (mode) {
  case CHAIN_CBC:
    return L"ChainingModeCBC";
  case CHAIN_ECB:
    return L"ChainingModeECB";
  case CHAIN_CFB:
    return L"ChainingModeCFB";
  case CHAIN_GCM:
    return L"ChainingModeGCM";
  case CHAIN_CCM:
    return L"ChainingModeCCM";
  default:
    return L"ChainingModeN/A";
  }
}

static BOOLEAN parse_chain_mode(const WCHAR *name, CIPHER_KIND cipher,
                                CHAIN_MODE *out)
{
  if (!_wcsicmp(name, L"ChainingModeN/A")) {
    if (cipher != CIPHER_RC4)
      return FALSE;
    *out = CHAIN_NA;
    return TRUE;
  }
  if (cipher == CIPHER_RC4)
    return FALSE;
  if (!_wcsicmp(name, L"ChainingModeCBC")) {
    *out = CHAIN_CBC;
    return TRUE;
  }
  if (!_wcsicmp(name, L"ChainingModeECB")) {
    *out = CHAIN_ECB;
    return TRUE;
  }
  if (!_wcsicmp(name, L"ChainingModeCFB")) {
    *out = CHAIN_CFB;
    return TRUE;
  }
  if (cipher == CIPHER_AES && !_wcsicmp(name, L"ChainingModeGCM")) {
    *out = CHAIN_GCM;
    return TRUE;
  }
  if (cipher == CIPHER_AES && !_wcsicmp(name, L"ChainingModeCCM")) {
    *out = CHAIN_CCM;
    return TRUE;
  }
  return FALSE;
}

static NTSTATUS put_bytes(const void *src, ULONG len, PUCHAR out, ULONG size,
                          PULONG result)
{
  *result = len;
  if (!out)
    return STATUS_SUCCESS;
  if (size < len)
    return STATUS_BUFFER_TOO_SMALL;
  memcpy(out, src, len);
  return STATUS_SUCCESS;
}

static const MimeHashAlg *hash_named(PCWSTR name);

static ULONG key_bits(const KEY *k)
{
  if (k->Rsa)
    return k->Rsa->bits;
  if (k->Ec.curve)
    return mime_ec_bits(k->Ec.curve);
  return k->SecretLen * 8u;
}

NTSTATUS NTAPI BCryptGetProperty(PVOID object, PCWSTR property, PUCHAR out,
                                 ULONG size, PULONG result, ULONG flags)
{
  (void)flags;
  if (!property || !result)
    return STATUS_INVALID_PARAMETER;
  const ALG *a = alg_of(object);
  HASH *h = a ? nullptr : hash_of(object);
  MULTI_HASH *mh = a || h ? nullptr : multi_hash_of(object);
  KEY *k = a || h || mh ? nullptr : key_of(object);
  if (h)
    a = h->Alg;
  if (mh)
    a = mh->Alg;
  if (k) {
    if (!_wcsicmp(property, L"KeyLength") ||
        !_wcsicmp(property, L"KeyStrength"))
      return put_ulong(key_bits(k), out, size, result);
    if (!_wcsicmp(property, L"ChainingMode") &&
        k->Alg->Info->Kind == ALG_CIPHER)
      return put_string(chain_name(k->Chain), out, size, result);
    if (!_wcsicmp(property, L"BlockLength") &&
        k->Alg->Info->Kind == ALG_CIPHER)
      return put_ulong(k->Alg->Info->BlockSize, out, size, result);
    if (!_wcsicmp(property, L"MessageBlockLength") &&
        k->Alg->Info->Kind == ALG_CIPHER)
      return put_ulong(k->MsgBlockLen ? k->MsgBlockLen : 1u, out, size, result);
    a = k->Alg;
  }
  if (!a)
    return STATUS_INVALID_HANDLE;
  const ALG_INFO *info = a->Info;
  if (!_wcsicmp(property, L"AlgorithmName"))
    return put_string(info->Name, out, size, result);
  if (info->Kind == ALG_HASH) {
    if (!_wcsicmp(property, L"HashDigestLength"))
      return put_ulong(info->Hash->digest_size, out, size, result);
    if (!_wcsicmp(property, L"HashBlockLength"))
      return put_ulong(info->Hash->block_size, out, size, result);
    if (!_wcsicmp(property, L"ObjectLength"))
      return put_ulong(a->Hmac ? info->HmacObjectLength : info->ObjectLength,
                       out, size, result);
    if (!_wcsicmp(property, L"MultiObjectLength")) {
      ULONG pair[2] = {
        (ULONG)sizeof(MULTI_HASH),
        a->Hmac ? info->HmacObjectLength : info->ObjectLength,
      };
      return put_bytes(pair, sizeof(pair), out, size, result);
    }
  }
  if (info->Kind == ALG_CIPHER) {
    CHAIN_MODE cm = k ? k->Chain : a->Chain;
    if (!_wcsicmp(property, L"BlockLength"))
      return put_ulong(info->BlockSize, out, size, result);
    if (!_wcsicmp(property, L"ObjectLength"))
      return put_ulong(info->ObjectLength, out, size, result);
    if (!_wcsicmp(property, L"ChainingMode"))
      return put_string(chain_name(cm), out, size, result);
    if (!_wcsicmp(property, L"KeyLengths")) {
      ULONG kl[3] = {128u, 256u, 64u};
      if (info->Cipher == CIPHER_DES) {
        kl[0] = 64u;
        kl[1] = 64u;
        kl[2] = 0u;
      }
      else if (info->Cipher == CIPHER_3DES_112) {
        kl[0] = 128u;
        kl[1] = 128u;
        kl[2] = 0u;
      }
      else if (info->Cipher == CIPHER_3DES || info->Cipher == CIPHER_DESX) {
        kl[0] = 192u;
        kl[1] = 192u;
        kl[2] = 0u;
      }
      else if (info->Cipher == CIPHER_RC4) {
        kl[0] = 8u;
        kl[1] = 2048u;
        kl[2] = 8u;
      }
      return put_bytes(kl, sizeof(kl), out, size, result);
    }
    if (!_wcsicmp(property, L"AuthTagLength") && info->Cipher == CIPHER_AES &&
        (cm == CHAIN_GCM || cm == CHAIN_CCM)) {
      ULONG tl[3] = {cm == CHAIN_GCM ? 12u : 4u, 16u,
                     cm == CHAIN_GCM ? 1u : 2u};
      return put_bytes(tl, sizeof(tl), out, size, result);
    }
  }
  if (info->Kind == ALG_KDF && !_wcsicmp(property, L"ObjectLength"))
    return put_ulong(info->ObjectLength, out, size, result);
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI BCryptSetProperty(PVOID object, PCWSTR property, PUCHAR in,
                                 ULONG size, ULONG flags)
{
  (void)flags;
  if (!property)
    return STATUS_INVALID_PARAMETER;
  ALG *a = pseudo_handle((ULONG_PTR)object) ? nullptr : (ALG *)alg_of(object);
  KEY *k = a ? nullptr : key_of(object);
  if (a && a->Info->Kind == ALG_CIPHER &&
      !_wcsicmp(property, L"ChainingMode")) {
    if (!in || size < sizeof(WCHAR))
      return STATUS_INVALID_PARAMETER;
    CHAIN_MODE cm = CHAIN_NA;
    if (!parse_chain_mode((const WCHAR *)in, a->Info->Cipher, &cm))
      return STATUS_NOT_SUPPORTED;
    a->Chain = cm;
    return STATUS_SUCCESS;
  }
  if (k && k->Alg->Info->Kind == ALG_CIPHER) {
    if (!_wcsicmp(property, L"ChainingMode")) {
      if (!in || size < sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;
      CHAIN_MODE cm = CHAIN_NA;
      if (!parse_chain_mode((const WCHAR *)in, k->Alg->Info->Cipher, &cm))
        return STATUS_NOT_SUPPORTED;
      k->Chain = cm;
      return STATUS_SUCCESS;
    }
    if (!_wcsicmp(property, L"MessageBlockLength")) {
      if (!in || size < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;
      ULONG v = 0;
      memcpy(&v, in, sizeof(v));
      if (v != 1u && v != k->Alg->Info->BlockSize)
        return STATUS_INVALID_PARAMETER;
      k->MsgBlockLen = v;
      return STATUS_SUCCESS;
    }
  }
  if (k && k->Alg->Info->Kind == ALG_KDF && k->Alg->Info->Kdf == KDF_HKDF) {
    if (!_wcsicmp(property, L"HkdfHashAlgorithm")) {
      if (!in || size < sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;
      const MimeHashAlg *ha = hash_named((const WCHAR *)in);
      if (!ha)
        return STATUS_NOT_SUPPORTED;
      k->HkdfHash = ha;
      return STATUS_SUCCESS;
    }
    if (!_wcsicmp(property, L"HkdfSaltAndFinalize")) {
      const MimeHashAlg *ha = k->HkdfHash ? k->HkdfHash : &mime_sha256;
      mime_hkdf_extract(ha, in, size, k->Secret, k->SecretLen, k->HkdfPrk);
      k->HkdfPrkLen = ha->digest_size;
      k->HkdfFinalized = TRUE;
      return STATUS_SUCCESS;
    }
    if (!_wcsicmp(property, L"HkdfPrkAndFinalize")) {
      const MimeHashAlg *ha = k->HkdfHash ? k->HkdfHash : &mime_sha256;
      if (k->SecretLen > sizeof(k->HkdfPrk))
        return STATUS_INVALID_PARAMETER;
      memcpy(k->HkdfPrk, k->Secret, k->SecretLen);
      k->HkdfPrkLen = k->SecretLen ? k->SecretLen : ha->digest_size;
      k->HkdfFinalized = TRUE;
      return STATUS_SUCCESS;
    }
  }
  return alg_of(object) || hash_of(object) || multi_hash_of(object) ||
                 key_of(object)
             ? STATUS_NOT_SUPPORTED
             : STATUS_INVALID_HANDLE;
}

/* the object a caller passes is not used: the state lives in pool of its own, as windows allows since 7. */
NTSTATUS NTAPI BCryptCreateHash(PVOID algorithm, PVOID *handle, PUCHAR object, ULONG object_size, PUCHAR secret,
                                ULONG secret_size, ULONG flags)
{
    (void)object;
    (void)object_size;
    const ALG *a = alg_of(algorithm);
    if (!a || a->Info->Kind != ALG_HASH)
        return STATUS_INVALID_HANDLE;
    if (!handle || (flags & ~BCRYPT_HASH_REUSABLE_FLAG) || (secret_size && !secret))
        return STATUS_INVALID_PARAMETER;
    HASH *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h), 'hHgC');
    if (!h)
        return STATUS_NO_MEMORY;
    h->Alg = a;
    h->Reusable = a->Reusable || (flags & BCRYPT_HASH_REUSABLE_FLAG);
    if (a->Hmac) {
        h->Hmac = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h->Hmac), 'mHgC');
        if (!h->Hmac) {
            ExFreePool(h);
            return STATUS_NO_MEMORY;
        }
        mime_hmac_init(h->Hmac, a->Info->Hash, secret, secret_size);
    } else {
        a->Info->Hash->init(&h->Ctx);
    }
    h->Magic = HASH_MAGIC;
    *handle = h;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptHashData(PVOID handle, PUCHAR input, ULONG size, ULONG flags)
{
    (void)flags;
    HASH *h = hash_of(handle);
    if (!h)
        return STATUS_INVALID_HANDLE;
    if (size && !input)
        return STATUS_INVALID_PARAMETER;
    if (h->Hmac)
        mime_hmac_update(h->Hmac, input, size);
    else
        h->Alg->Info->Hash->update(&h->Ctx, input, size);
    return STATUS_SUCCESS;
}

/* the digest must be asked at its exact size; a reusable hash starts over, another can only be destroyed. */
NTSTATUS NTAPI BCryptFinishHash(PVOID handle, PUCHAR output, ULONG size, ULONG flags)
{
    (void)flags;
    HASH *h = hash_of(handle);
    if (!h)
        return STATUS_INVALID_HANDLE;
    const MimeHashAlg *alg = h->Alg->Info->Hash;
    if (!output || size != alg->digest_size)
        return STATUS_INVALID_PARAMETER;
    if (h->Hmac) {
        mime_hmac_final(h->Hmac, output);
    } else {
        alg->final(&h->Ctx, output);
        alg->init(&h->Ctx);
    }
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptDuplicateHash(PVOID handle, PVOID *duplicate, PUCHAR object, ULONG object_size, ULONG flags)
{
    (void)object;
    (void)object_size;
    (void)flags;
    HASH *h = hash_of(handle);
    if (!h)
        return STATUS_INVALID_HANDLE;
    if (!duplicate)
        return STATUS_INVALID_PARAMETER;
    HASH *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy), 'hHgC');
    if (!copy)
        return STATUS_NO_MEMORY;
    *copy = *h;
    if (h->Hmac) {
        copy->Hmac = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy->Hmac), 'mHgC');
        if (!copy->Hmac) {
            ExFreePool(copy);
            return STATUS_NO_MEMORY;
        }
        *copy->Hmac = *h->Hmac;
    }
    *duplicate = copy;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptDestroyHash(PVOID handle)
{
  MULTI_HASH *mh = multi_hash_of(handle);
  if (mh) {
    mh->Magic = 0;
    for (ULONG i = 0; i < mh->Count; i++) {
      if (mh->Slots[i].Hmac) {
        mime_wipe(mh->Slots[i].Hmac, sizeof(*mh->Slots[i].Hmac));
        ExFreePool(mh->Slots[i].Hmac);
      }
    }
    if (mh->Slots) {
      mime_wipe(mh->Slots, mh->Count * sizeof(*mh->Slots));
      ExFreePool(mh->Slots);
    }
    ExFreePool(mh);
    return STATUS_SUCCESS;
  }
  HASH *h = hash_of(handle);
  if (!h)
    return STATUS_INVALID_HANDLE;
  h->Magic = 0;
  if (h->Hmac) {
    mime_wipe(h->Hmac, sizeof(*h->Hmac));
    ExFreePool(h->Hmac);
  }
  mime_wipe(h, sizeof(*h));
  ExFreePool(h);
  return STATUS_SUCCESS;
}

typedef struct CNG_MULTI_HASH_OP {
  ULONG iHash;
  ULONG hashOperation;
  PUCHAR pbBuffer;
  ULONG cbBuffer;
} CNG_MULTI_HASH_OP;

NTSTATUS NTAPI BCryptCreateMultiHash(PVOID algorithm, PVOID *handle,
                                     ULONG count, PUCHAR object,
                                     ULONG object_size, PUCHAR secret,
                                     ULONG secret_size, ULONG flags)
{
  (void)object;
  (void)object_size;
  const ALG *a = alg_of(algorithm);
  if (!a || a->Info->Kind != ALG_HASH)
    return STATUS_INVALID_HANDLE;
  if (!handle || !count || (flags & ~BCRYPT_HASH_REUSABLE_FLAG) ||
      (secret_size && !secret))
    return STATUS_INVALID_PARAMETER;
  MULTI_HASH *mh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*mh), 'mHgC');
  if (!mh)
    return STATUS_NO_MEMORY;
  mh->Slots = ExAllocatePool2(POOL_FLAG_NON_PAGED, count * sizeof(HASH),
                              'sHgC');
  if (!mh->Slots) {
    ExFreePool(mh);
    return STATUS_NO_MEMORY;
  }
  memset(mh->Slots, 0, count * sizeof(HASH));
  mh->Alg = a;
  mh->Count = count;
  for (ULONG i = 0; i < count; i++) {
    HASH *slot = &mh->Slots[i];
    slot->Alg = a;
    slot->Reusable = a->Reusable || (flags & BCRYPT_HASH_REUSABLE_FLAG);
    if (a->Hmac) {
      slot->Hmac =
          ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*slot->Hmac), 'mHgC');
      if (!slot->Hmac) {
        mh->Magic = MULTI_HASH_MAGIC;
        BCryptDestroyHash(mh);
        return STATUS_NO_MEMORY;
      }
      mime_hmac_init(slot->Hmac, a->Info->Hash, secret, secret_size);
    }
    else {
      a->Info->Hash->init(&slot->Ctx);
    }
    slot->Magic = HASH_MAGIC;
  }
  mh->Magic = MULTI_HASH_MAGIC;
  *handle = mh;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptProcessMultiOperations(PVOID object, ULONG op_type,
                                            PVOID operations, ULONG cb_ops,
                                            ULONG flags)
{
  if (flags || op_type != BCRYPT_OPERATION_TYPE_HASH || !operations ||
      (cb_ops % sizeof(CNG_MULTI_HASH_OP)) != 0)
    return STATUS_INVALID_PARAMETER;
  MULTI_HASH *mh = multi_hash_of(object);
  if (!mh)
    return STATUS_INVALID_HANDLE;
  ULONG count = cb_ops / (ULONG)sizeof(CNG_MULTI_HASH_OP);
  const CNG_MULTI_HASH_OP *ops = operations;
  for (ULONG i = 0; i < count; i++) {
    if (ops[i].iHash >= mh->Count)
      return STATUS_INVALID_PARAMETER;
    HASH *slot = &mh->Slots[ops[i].iHash];
    NTSTATUS status;
    if (ops[i].hashOperation == BCRYPT_HASH_OPERATION_HASH_DATA)
      status = BCryptHashData(slot, ops[i].pbBuffer, ops[i].cbBuffer, 0);
    else if (ops[i].hashOperation == BCRYPT_HASH_OPERATION_FINISH_HASH)
      status = BCryptFinishHash(slot, ops[i].pbBuffer, ops[i].cbBuffer, 0);
    else
      return STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(status))
      return status;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptHash(PVOID algorithm, PUCHAR secret, ULONG secret_size, PUCHAR input, ULONG input_size,
                          PUCHAR output, ULONG output_size)
{
    PVOID h;
    NTSTATUS status = BCryptCreateHash(algorithm, &h, nullptr, 0, secret, secret_size, 0);
    if (!NT_SUCCESS(status))
        return status;
    status = BCryptHashData(h, input, input_size, 0);
    if (NT_SUCCESS(status))
        status = BCryptFinishHash(h, output, output_size, 0);
    BCryptDestroyHash(h);
    return status;
}

NTSTATUS NTAPI BCryptGenRandom(PVOID algorithm, PUCHAR buffer, ULONG size, ULONG flags)
{
    if (flags & ~(BCRYPT_USE_SYSTEM_PREFERRED_RNG | 1u))
        return STATUS_INVALID_PARAMETER;
    if (flags & BCRYPT_USE_SYSTEM_PREFERRED_RNG ? algorithm != nullptr : !alg_of(algorithm) ||
                                                                             alg_of(algorithm)->Info->Kind != ALG_RNG)
        return STATUS_INVALID_HANDLE;
    if (size && !buffer)
        return STATUS_INVALID_PARAMETER;
    MimeRandomBytes(buffer, size);
    return STATUS_SUCCESS;
}

/* SystemPrng of the kernel's cng, what ksecdd's callers draw from. */
NTSTATUS NTAPI SystemPrng(PUCHAR buffer, SIZE_T size)
{
    MimeRandomBytes(buffer, (ULONG)size);
    return STATUS_SUCCESS;
}

typedef struct RSAKEY_BLOB {
    ULONG Magic, BitLength, cbPublicExp, cbModulus, cbPrime1, cbPrime2;
} RSAKEY_BLOB;

typedef struct ECCKEY_BLOB {
    ULONG Magic, cbKey;
} ECCKEY_BLOB;

static NTSTATUS import_rsa(KEY *k, PCWSTR type, const UCHAR *in, ULONG size)
{
    const RSAKEY_BLOB *b = (const RSAKEY_BLOB *)in;
    BOOLEAN public_blob = !_wcsicmp(type, L"RSAPUBLICBLOB") || !_wcsicmp(type, L"PUBLICBLOB");
    if (!public_blob)
        return STATUS_NOT_SUPPORTED;
    if (size < sizeof(*b) || b->Magic != BCRYPT_RSAPUBLIC_MAGIC || !b->cbPublicExp || !b->cbModulus ||
        (ULONG64)sizeof(*b) + b->cbPublicExp + b->cbModulus > size || b->cbModulus * 8ull < b->BitLength)
        return STATUS_INVALID_PARAMETER;
    k->Rsa = mime_rsa_new();
    if (!k->Rsa)
        return STATUS_NO_MEMORY;
    const UCHAR *at = in + sizeof(*b);
    if (!mime_bn_from_bytes(&k->Rsa->e, at, b->cbPublicExp) ||
        !mime_bn_from_bytes(&k->Rsa->n, at + b->cbPublicExp, b->cbModulus))
        return STATUS_INVALID_PARAMETER;
    k->Rsa->bits = mime_bn_bits(&k->Rsa->n);
    return mime_rsa_check(k->Rsa) == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

/* ECS1, ECS3 and ECS5 are the public keys of p-256, p-384 and p-521, ECDP the generic one of a named curve. */
static NTSTATUS import_ecc(KEY *k, PCWSTR type, const UCHAR *in, ULONG size)
{
    const ECCKEY_BLOB *b = (const ECCKEY_BLOB *)in;
    if (_wcsicmp(type, L"ECCPUBLICBLOB") && _wcsicmp(type, L"PUBLICBLOB"))
        return STATUS_NOT_SUPPORTED;
    if (size < sizeof(*b))
        return STATUS_INVALID_PARAMETER;
    const MimeEcCurve *curve = nullptr;
    switch (b->Magic) {
    case 0x31534345:
        curve = &mime_p256;
        break;
    case 0x33534345:
        curve = &mime_p384;
        break;
    case 0x35534345:
        curve = &mime_p521;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    const ALG_INFO *info = k->Alg->Info;
    if ((info->Curve && *info->Curve != curve) || b->cbKey != mime_ec_size(curve) ||
        (ULONG64)sizeof(*b) + 2ull * b->cbKey > size)
        return STATUS_INVALID_PARAMETER;
    k->Ec.curve = curve;
    memcpy(k->Ec.x, in + sizeof(*b), b->cbKey);
    memcpy(k->Ec.y, in + sizeof(*b) + b->cbKey, b->cbKey);
    return mime_ec_check_public(&k->Ec) == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI BCryptDestroyKey(PVOID handle)
{
  KEY *k = key_of(handle);
  if (!k)
    return STATUS_INVALID_HANDLE;
  k->Magic = 0;
  if (k->Rsa)
    mime_rsa_free(k->Rsa);
  if (k->Secret) {
    mime_wipe(k->Secret, k->SecretLen);
    ExFreePool(k->Secret);
  }
  mime_wipe(k, sizeof(*k));
  ExFreePool(k);
  return STATUS_SUCCESS;
}

static NTSTATUS init_sym_key(KEY *k, const UCHAR *secret, ULONG secret_len)
{
  const ALG_INFO *info = k->Alg->Info;
  k->Chain = k->Alg->Chain;
  k->MsgBlockLen = 1u;
  if (secret_len) {
    k->Secret = ExAllocatePool2(POOL_FLAG_NON_PAGED, secret_len, 'sKgC');
    if (!k->Secret)
      return STATUS_NO_MEMORY;
    memcpy(k->Secret, secret, secret_len);
    k->SecretLen = secret_len;
  }
  if (info->Kind == ALG_KDF)
    return STATUS_SUCCESS;
  switch (info->Cipher) {
  case CIPHER_AES:
    return mime_aes_init(&k->Sym.Aes, secret, secret_len) == MIME_CRYPTO_OK
               ? STATUS_SUCCESS
               : STATUS_INVALID_PARAMETER;
  case CIPHER_DES:
    if (secret_len != 8u)
      return STATUS_INVALID_PARAMETER;
    mime_des_init(&k->Sym.Des, secret);
    return STATUS_SUCCESS;
  case CIPHER_3DES:
    if (secret_len != 24u)
      return STATUS_INVALID_PARAMETER;
    return mime_des3_init(&k->Sym.Des3, secret, secret_len) == MIME_CRYPTO_OK
               ? STATUS_SUCCESS
               : STATUS_INVALID_PARAMETER;
  case CIPHER_3DES_112:
    if (secret_len != 16u)
      return STATUS_INVALID_PARAMETER;
    return mime_des3_init(&k->Sym.Des3, secret, secret_len) == MIME_CRYPTO_OK
               ? STATUS_SUCCESS
               : STATUS_INVALID_PARAMETER;
  case CIPHER_DESX:
    if (secret_len != 24u)
      return STATUS_INVALID_PARAMETER;
    mime_desx_init(&k->Sym.Desx, secret);
    return STATUS_SUCCESS;
  case CIPHER_RC4:
    if (!secret_len || secret_len > 256u)
      return STATUS_INVALID_PARAMETER;
    mime_rc4_init(&k->Sym.Rc4, secret, secret_len);
    return STATUS_SUCCESS;
  default:
    return STATUS_NOT_SUPPORTED;
  }
}

NTSTATUS NTAPI BCryptGenerateSymmetricKey(PVOID algorithm, PVOID *handle,
                                          PUCHAR key_object,
                                          ULONG key_object_size, PUCHAR secret,
                                          ULONG secret_size, ULONG flags)
{
  (void)key_object;
  (void)key_object_size;
  if (flags || !handle || (secret_size && !secret))
    return STATUS_INVALID_PARAMETER;
  const ALG *a = alg_of(algorithm);
  if (!a || (a->Info->Kind != ALG_CIPHER && a->Info->Kind != ALG_KDF))
    return STATUS_INVALID_HANDLE;
  KEY *k = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*k), 'yKgC');
  if (!k)
    return STATUS_NO_MEMORY;
  memset(k, 0, sizeof(*k));
  k->Magic = KEY_MAGIC;
  k->Alg = a;
  NTSTATUS status = init_sym_key(k, secret, secret_size);
  if (!NT_SUCCESS(status)) {
    BCryptDestroyKey(k);
    return status;
  }
  *handle = k;
  return STATUS_SUCCESS;
}

typedef struct CNG_KEY_DATA_BLOB {
  ULONG Magic;
  ULONG Version;
  ULONG KeyDataLen;
} CNG_KEY_DATA_BLOB;

NTSTATUS NTAPI BCryptImportKey(PVOID algorithm, PVOID import_key, PCWSTR type,
                               PVOID *handle, PUCHAR key_object,
                               ULONG key_object_size, PUCHAR input,
                               ULONG input_size, ULONG flags)
{
  if (flags || !type || !handle || !input)
    return STATUS_INVALID_PARAMETER;
  const ALG *a = alg_of(algorithm);
  if (!a || (a->Info->Kind != ALG_CIPHER && a->Info->Kind != ALG_KDF))
    return STATUS_INVALID_HANDLE;
  if (!_wcsicmp(type, L"KeyDataBlob")) {
    if (import_key || input_size < sizeof(CNG_KEY_DATA_BLOB))
      return STATUS_INVALID_PARAMETER;
    CNG_KEY_DATA_BLOB hdr;
    memcpy(&hdr, input, sizeof(hdr));
    if (hdr.Magic != BCRYPT_KEY_DATA_BLOB_MAGIC ||
        hdr.Version != BCRYPT_KEY_DATA_BLOB_VERSION1 ||
        hdr.KeyDataLen > input_size - sizeof(hdr))
      return STATUS_INVALID_PARAMETER;
    return BCryptGenerateSymmetricKey(
        algorithm, handle, key_object, key_object_size, input + sizeof(hdr),
        hdr.KeyDataLen, 0);
  }
  if (!_wcsicmp(type, L"OpaqueKeyBlob")) {
    if (import_key || !input_size)
      return STATUS_INVALID_PARAMETER;
    return BCryptGenerateSymmetricKey(algorithm, handle, key_object,
                                      key_object_size, input, input_size, 0);
  }
  if (!_wcsicmp(type, L"Rfc3565KeyWrapBlob")) {
    KEY *kek = key_of(import_key);
    if (!kek || kek->Alg->Info->Cipher != CIPHER_AES)
      return STATUS_INVALID_HANDLE;
    if (input_size < 24u || (input_size & 7u) || input_size > 264u)
      return STATUS_INVALID_PARAMETER;
    UCHAR unwrapped[256];
    ULONG ulen = input_size - 8u;
    if (mime_aes_unwrap(&kek->Sym.Aes, input, input_size, unwrapped) !=
        MIME_CRYPTO_OK) {
      mime_wipe(unwrapped, sizeof(unwrapped));
      return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS status = BCryptGenerateSymmetricKey(
        algorithm, handle, key_object, key_object_size, unwrapped, ulen, 0);
    mime_wipe(unwrapped, sizeof(unwrapped));
    return status;
  }
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI BCryptDuplicateKey(PVOID handle, PVOID *new_handle,
                                  PUCHAR key_object, ULONG key_object_size,
                                  ULONG flags)
{
  (void)key_object;
  (void)key_object_size;
  if (flags || !new_handle)
    return STATUS_INVALID_PARAMETER;
  KEY *k = key_of(handle);
  if (!k)
    return STATUS_INVALID_HANDLE;
  if (k->Alg->Info->Kind != ALG_CIPHER && k->Alg->Info->Kind != ALG_KDF)
    return STATUS_NOT_SUPPORTED;
  KEY *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy), 'yKgC');
  if (!copy)
    return STATUS_NO_MEMORY;
  *copy = *k;
  copy->Secret = nullptr;
  if (k->Secret && k->SecretLen) {
    copy->Secret =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, k->SecretLen, 'sKgC');
    if (!copy->Secret) {
      ExFreePool(copy);
      return STATUS_NO_MEMORY;
    }
    memcpy(copy->Secret, k->Secret, k->SecretLen);
  }
  *new_handle = copy;
  return STATUS_SUCCESS;
}

typedef struct CNG_AUTH_INFO {
  ULONG cbSize;
  ULONG dwInfoVersion;
  PUCHAR pbNonce;
  ULONG cbNonce;
  PUCHAR pbAuthData;
  ULONG cbAuthData;
  PUCHAR pbTag;
  ULONG cbTag;
  PUCHAR pbMacContext;
  ULONG cbMacContext;
  ULONG cbAAD;
  ULONG64 cbData;
  ULONG dwFlags;
} CNG_AUTH_INFO;

typedef struct CNG_OAEP_INFO {
  PCWSTR AlgId;
  PUCHAR Label;
  ULONG LabelLen;
} CNG_OAEP_INFO;

static const MimeCipher *cipher_vtable(const KEY *k, const void **ctx_out)
{
  switch (k->Alg->Info->Cipher) {
  case CIPHER_AES:
    *ctx_out = &k->Sym.Aes;
    return &mime_cipher_aes;
  case CIPHER_DES:
    *ctx_out = &k->Sym.Des;
    return &mime_cipher_des;
  case CIPHER_3DES:
  case CIPHER_3DES_112:
    *ctx_out = &k->Sym.Des3;
    return &mime_cipher_des3;
  case CIPHER_DESX:
    *ctx_out = &k->Sym.Desx;
    return &mime_cipher_desx;
  default:
    return nullptr;
  }
}

static NTSTATUS aead_crypt(KEY *k, BOOLEAN encrypt, PUCHAR input, ULONG in_len,
                           CNG_AUTH_INFO *info, PUCHAR output, ULONG out_len,
                           PULONG result)
{
  if (!info || info->cbSize < sizeof(*info) || info->dwInfoVersion != 1u ||
      !info->pbNonce || !info->cbNonce)
    return STATUS_INVALID_PARAMETER;
  *result = in_len;
  if (!output)
    return STATUS_SUCCESS;
  if (out_len < in_len)
    return STATUS_BUFFER_TOO_SMALL;
  if (k->Chain == CHAIN_CCM) {
    if (!info->pbTag || !mime_ccm_valid(info->cbNonce, info->cbTag))
      return STATUS_INVALID_PARAMETER;
    int rc = encrypt ? mime_ccm_encrypt(&k->Sym.Aes, info->pbNonce,
                                        info->cbNonce, info->pbAuthData,
                                        info->cbAuthData, input, output, in_len,
                                        info->pbTag, info->cbTag)
                     : mime_ccm_decrypt(&k->Sym.Aes, info->pbNonce,
                                        info->cbNonce, info->pbAuthData,
                                        info->cbAuthData, input, output, in_len,
                                        info->pbTag, info->cbTag);
    if (rc == MIME_CRYPTO_OK)
      return STATUS_SUCCESS;
    return rc == MIME_CRYPTO_ERR_SIGNATURE ? STATUS_AUTH_TAG_MISMATCH_
                                           : STATUS_INVALID_PARAMETER;
  }
  if (!(info->dwFlags & BCRYPT_AUTH_MODE_IN_PROGRESS_FLAG))
    mime_gcm_init(&k->Gcm, &k->Sym.Aes, info->pbNonce, info->cbNonce);
  if (info->pbAuthData && info->cbAuthData)
    mime_gcm_aad(&k->Gcm, info->pbAuthData, info->cbAuthData);
  if (in_len) {
    if (encrypt)
      mime_gcm_encrypt(&k->Gcm, &k->Sym.Aes, input, output, in_len);
    else
      mime_gcm_decrypt(&k->Gcm, &k->Sym.Aes, input, output, in_len);
  }
  if (info->dwFlags & BCRYPT_AUTH_MODE_CHAIN_CALLS_FLAG) {
    info->dwFlags |= BCRYPT_AUTH_MODE_IN_PROGRESS_FLAG;
    return STATUS_SUCCESS;
  }
  info->dwFlags &= ~BCRYPT_AUTH_MODE_IN_PROGRESS_FLAG;
  if (!info->pbTag || info->cbTag < 12u || info->cbTag > 16u)
    return STATUS_INVALID_PARAMETER;
  if (encrypt) {
    mime_gcm_tag(&k->Gcm, &k->Sym.Aes, info->pbTag, info->cbTag);
    return STATUS_SUCCESS;
  }
  UCHAR calc[16];
  mime_gcm_tag(&k->Gcm, &k->Sym.Aes, calc, info->cbTag);
  if (!mime_ct_equal(calc, info->pbTag, info->cbTag)) {
    mime_wipe(output, in_len);
    return STATUS_AUTH_TAG_MISMATCH_;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptEncrypt(PVOID handle, PUCHAR input, ULONG in_len,
                             PVOID padding, PUCHAR iv, ULONG iv_len,
                             PUCHAR output, ULONG out_len, PULONG result,
                             ULONG flags)
{
  KEY *k = key_of(handle);
  if (!k)
    return STATUS_INVALID_HANDLE;
  if (!result || (in_len && !input))
    return STATUS_INVALID_PARAMETER;
  if (k->Rsa) {
    ULONG mod = (k->Rsa->bits + 7u) / 8u;
    *result = mod;
    if (!output)
      return STATUS_SUCCESS;
    if (out_len < mod)
      return STATUS_BUFFER_TOO_SMALL;
    int rc;
    if (flags & BCRYPT_PAD_OAEP) {
      const CNG_OAEP_INFO *oaep = padding;
      const MimeHashAlg *ha = oaep ? hash_named(oaep->AlgId) : &mime_sha1;
      if (!ha)
        return STATUS_NOT_SUPPORTED;
      rc = mime_rsa_oaep_encrypt(k->Rsa, ha, oaep ? oaep->Label : nullptr,
                                 oaep ? oaep->LabelLen : 0, input, in_len,
                                 output);
    }
    else if (flags & BCRYPT_PAD_PKCS1) {
      rc = mime_rsa_pkcs1_encrypt(k->Rsa, input, in_len, output);
    }
    else {
      return STATUS_INVALID_PARAMETER;
    }
    return rc == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  }
  if (k->Alg->Info->Kind != ALG_CIPHER)
    return STATUS_NOT_SUPPORTED;
  if (k->Alg->Info->Cipher == CIPHER_RC4) {
    *result = in_len;
    if (!output)
      return STATUS_SUCCESS;
    if (out_len < in_len)
      return STATUS_BUFFER_TOO_SMALL;
    mime_rc4_crypt(&k->Sym.Rc4, input, output, in_len);
    return STATUS_SUCCESS;
  }
  if (k->Chain == CHAIN_GCM || k->Chain == CHAIN_CCM)
    return aead_crypt(k, TRUE, input, in_len, padding, output, out_len, result);
  const void *ctx = nullptr;
  const MimeCipher *c = cipher_vtable(k, &ctx);
  if (!c)
    return STATUS_NOT_SUPPORTED;
  ULONG bs = c->block_size;
  BOOLEAN pad = (flags & BCRYPT_BLOCK_PADDING) != 0;
  if (k->Chain == CHAIN_CFB && pad)
    return STATUS_INVALID_PARAMETER;
  if (!pad && k->Chain != CHAIN_CFB && (in_len % bs) != 0)
    return STATUS_INVALID_BUFFER_SIZE_;
  ULONG pad_bytes = pad ? bs - (in_len % bs) : 0u;
  ULONG need = in_len + pad_bytes;
  *result = need;
  if (!output)
    return STATUS_SUCCESS;
  if (out_len < need)
    return STATUS_BUFFER_TOO_SMALL;
  UCHAR iv_buf[16] = {};
  if (k->Chain != CHAIN_ECB) {
    if (iv) {
      if (iv_len < bs)
        return STATUS_INVALID_PARAMETER;
      memcpy(iv_buf, iv, bs);
    }
  }
  ULONG full = in_len - (in_len % bs);
  if (k->Chain == CHAIN_ECB) {
    if (full)
      mime_ecb_encrypt(c, ctx, input, output, full);
    if (pad) {
      UCHAR blk[16];
      ULONG rem = in_len - full;
      if (rem)
        memcpy(blk, input + full, rem);
      memset(blk + rem, (int)pad_bytes, pad_bytes);
      mime_ecb_encrypt(c, ctx, blk, output + full, bs);
      mime_wipe(blk, sizeof(blk));
    }
  }
  else if (k->Chain == CHAIN_CBC) {
    if (full)
      mime_cbc_encrypt(c, ctx, iv_buf, input, output, full);
    if (pad) {
      UCHAR blk[16];
      ULONG rem = in_len - full;
      if (rem)
        memcpy(blk, input + full, rem);
      memset(blk + rem, (int)pad_bytes, pad_bytes);
      mime_cbc_encrypt(c, ctx, iv_buf, blk, output + full, bs);
      mime_wipe(blk, sizeof(blk));
    }
  }
  else if (k->Chain == CHAIN_CFB) {
    size_t seg = (k->MsgBlockLen == bs && (in_len % bs) == 0) ? bs : 1u;
    mime_cfb_encrypt(c, ctx, iv_buf, seg, input, output, in_len);
  }
  if (iv && k->Chain != CHAIN_ECB)
    memcpy(iv, iv_buf, bs);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptDecrypt(PVOID handle, PUCHAR input, ULONG in_len,
                             PVOID padding, PUCHAR iv, ULONG iv_len,
                             PUCHAR output, ULONG out_len, PULONG result,
                             ULONG flags)
{
  KEY *k = key_of(handle);
  if (!k)
    return STATUS_INVALID_HANDLE;
  if (!result || (in_len && !input))
    return STATUS_INVALID_PARAMETER;
  if (k->Alg->Info->Kind != ALG_CIPHER)
    return STATUS_NOT_SUPPORTED;
  if (k->Alg->Info->Cipher == CIPHER_RC4) {
    *result = in_len;
    if (!output)
      return STATUS_SUCCESS;
    if (out_len < in_len)
      return STATUS_BUFFER_TOO_SMALL;
    mime_rc4_crypt(&k->Sym.Rc4, input, output, in_len);
    return STATUS_SUCCESS;
  }
  if (k->Chain == CHAIN_GCM || k->Chain == CHAIN_CCM)
    return aead_crypt(k, FALSE, input, in_len, padding, output, out_len,
                      result);
  const void *ctx = nullptr;
  const MimeCipher *c = cipher_vtable(k, &ctx);
  if (!c)
    return STATUS_NOT_SUPPORTED;
  ULONG bs = c->block_size;
  BOOLEAN pad = (flags & BCRYPT_BLOCK_PADDING) != 0;
  if (k->Chain == CHAIN_CFB && pad)
    return STATUS_INVALID_PARAMETER;
  if (k->Chain != CHAIN_CFB && ((in_len % bs) != 0 || (pad && !in_len)))
    return STATUS_INVALID_BUFFER_SIZE_;
  if (!output) {
    *result = in_len;
    return STATUS_SUCCESS;
  }
  UCHAR iv_buf[16] = {};
  if (k->Chain != CHAIN_ECB && iv) {
    if (iv_len < bs)
      return STATUS_INVALID_PARAMETER;
    memcpy(iv_buf, iv, bs);
  }
  if (!pad) {
    *result = in_len;
    if (out_len < in_len)
      return STATUS_BUFFER_TOO_SMALL;
    if (k->Chain == CHAIN_ECB) {
      mime_ecb_decrypt(c, ctx, input, output, in_len);
    }
    else if (k->Chain == CHAIN_CBC) {
      mime_cbc_decrypt(c, ctx, iv_buf, input, output, in_len);
    }
    else {
      size_t seg = (k->MsgBlockLen == bs && (in_len % bs) == 0) ? bs : 1u;
      mime_cfb_decrypt(c, ctx, iv_buf, seg, input, output, in_len);
    }
    if (iv && k->Chain != CHAIN_ECB)
      memcpy(iv, iv_buf, bs);
    return STATUS_SUCCESS;
  }
  PUCHAR tmp = ExAllocatePool2(POOL_FLAG_NON_PAGED, in_len, 'dKgC');
  if (!tmp)
    return STATUS_NO_MEMORY;
  if (k->Chain == CHAIN_ECB)
    mime_ecb_decrypt(c, ctx, input, tmp, in_len);
  else
    mime_cbc_decrypt(c, ctx, iv_buf, input, tmp, in_len);
  UCHAR pad_val = tmp[in_len - 1u];
  BOOLEAN bad = !pad_val || pad_val > bs;
  if (!bad) {
    for (ULONG i = 0; i < pad_val; i++) {
      if (tmp[in_len - 1u - i] != pad_val)
        bad = TRUE;
    }
  }
  if (bad) {
    mime_wipe(tmp, in_len);
    ExFreePool(tmp);
    return STATUS_INVALID_PARAMETER;
  }
  ULONG plain_len = in_len - pad_val;
  *result = plain_len;
  if (out_len < plain_len) {
    mime_wipe(tmp, in_len);
    ExFreePool(tmp);
    return STATUS_BUFFER_TOO_SMALL;
  }
  if (plain_len)
    memcpy(output, tmp, plain_len);
  mime_wipe(tmp, in_len);
  ExFreePool(tmp);
  if (iv && k->Chain != CHAIN_ECB)
    memcpy(iv, iv_buf, bs);
  return STATUS_SUCCESS;
}

typedef struct CNG_BUFFER {
  ULONG cbBuffer;
  ULONG BufferType;
  PVOID pvBuffer;
} CNG_BUFFER;

typedef struct CNG_BUFFER_DESC {
  ULONG ulVersion;
  ULONG cBuffers;
  CNG_BUFFER *pBuffers;
} CNG_BUFFER_DESC;

static const CNG_BUFFER *find_kdf_buf(const CNG_BUFFER_DESC *desc, ULONG type)
{
  if (!desc || !desc->pBuffers)
    return nullptr;
  for (ULONG i = 0; i < desc->cBuffers; i++) {
    if (desc->pBuffers[i].BufferType == type)
      return &desc->pBuffers[i];
  }
  return nullptr;
}

static const MimeHashAlg *kdf_hash_alg(const CNG_BUFFER_DESC *desc)
{
  const CNG_BUFFER *b = find_kdf_buf(desc, KDF_HASH_ALGORITHM);
  if (!b || !b->pvBuffer || !b->cbBuffer)
    return &mime_sha256;
  return hash_named((PCWSTR)b->pvBuffer);
}

NTSTATUS NTAPI BCryptDeriveKeyPBKDF2(PVOID prf, PUCHAR password,
                                     ULONG password_len, PUCHAR salt,
                                     ULONG salt_len, ULONG64 iterations,
                                     PUCHAR out, ULONG out_len, ULONG flags)
{
  const ALG *a = alg_of(prf);
  if (!a || a->Info->Kind != ALG_HASH)
    return STATUS_INVALID_HANDLE;
  if (flags || !iterations || !out || !out_len || (password_len && !password) ||
      (salt_len && !salt))
    return STATUS_INVALID_PARAMETER;
  mime_pbkdf2(a->Info->Hash, password, password_len, salt, salt_len, iterations,
              out, out_len);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptDeriveKeyCapi(PVOID hash_handle, PVOID target_alg,
                                   PUCHAR out, ULONG out_len, ULONG flags)
{
  (void)target_alg;
  if (flags || !out || !out_len)
    return STATUS_INVALID_PARAMETER;
  HASH *h = hash_of(hash_handle);
  if (!h)
    return STATUS_INVALID_HANDLE;
  const MimeHashAlg *alg = h->Alg->Info->Hash;
  if (out_len > 2u * alg->digest_size)
    return STATUS_INVALID_PARAMETER;
  UCHAR digest[MIME_HASH_MAX_DIGEST];
  NTSTATUS status = BCryptFinishHash(h, digest, alg->digest_size, 0);
  if (!NT_SUCCESS(status))
    return status;
  mime_capi_expand(alg, digest, out, out_len);
  mime_wipe(digest, sizeof(digest));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptSecretAgreement(PVOID priv_key, PVOID pub_key,
                                     PVOID *secret_out, ULONG flags)
{
  if (flags || !secret_out)
    return STATUS_INVALID_PARAMETER;
  KEY *priv = key_of(priv_key);
  KEY *pub = key_of(pub_key);
  if (!priv || !pub)
    return STATUS_INVALID_HANDLE;
  if (!priv->Ec.curve || !priv->Ec.private_key ||
      pub->Ec.curve != priv->Ec.curve)
    return STATUS_INVALID_PARAMETER;
  ULONG sz = mime_ec_size(priv->Ec.curve);
  SECRET *s = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), 'sSgC');
  if (!s)
    return STATUS_NO_MEMORY;
  s->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, 'dSgC');
  if (!s->Data) {
    ExFreePool(s);
    return STATUS_NO_MEMORY;
  }
  if (mime_ecdh(&priv->Ec, &pub->Ec, s->Data) != MIME_CRYPTO_OK) {
    mime_wipe(s->Data, sz);
    ExFreePool(s->Data);
    ExFreePool(s);
    return STATUS_INVALID_PARAMETER;
  }
  s->Size = sz;
  s->Magic = SECRET_MAGIC;
  *secret_out = s;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptDestroySecret(PVOID handle)
{
  SECRET *s = secret_of(handle);
  if (!s)
    return STATUS_INVALID_HANDLE;
  s->Magic = 0;
  if (s->Data) {
    mime_wipe(s->Data, s->Size);
    ExFreePool(s->Data);
  }
  ExFreePool(s);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptDeriveKey(PVOID shared_secret, PCWSTR kdf, PVOID params,
                               PUCHAR out, ULONG out_len, PULONG result,
                               ULONG flags)
{
  SECRET *s = secret_of(shared_secret);
  if (!s)
    return STATUS_INVALID_HANDLE;
  if (!kdf || !result)
    return STATUS_INVALID_PARAMETER;
  const CNG_BUFFER_DESC *desc = params;
  if (!_wcsicmp(kdf, L"TRUNCATE")) {
    *result = s->Size;
    if (!out)
      return STATUS_SUCCESS;
    ULONG n = out_len < s->Size ? out_len : s->Size;
    memcpy(out, s->Data, n);
    *result = n;
    return STATUS_SUCCESS;
  }
  const MimeHashAlg *ha = kdf_hash_alg(desc);
  if (!ha)
    return STATUS_NOT_SUPPORTED;
  if (!_wcsicmp(kdf, L"HASH")) {
    *result = ha->digest_size;
    if (!out)
      return STATUS_SUCCESS;
    if (out_len < ha->digest_size)
      return STATUS_BUFFER_TOO_SMALL;
    MimeHashCtx ctx;
    ha->init(&ctx);
    const CNG_BUFFER *pre = find_kdf_buf(desc, KDF_SECRET_PREPEND);
    const CNG_BUFFER *app = find_kdf_buf(desc, KDF_SECRET_APPEND);
    if (pre && pre->pvBuffer && pre->cbBuffer)
      ha->update(&ctx, pre->pvBuffer, pre->cbBuffer);
    ha->update(&ctx, s->Data, s->Size);
    if (app && app->pvBuffer && app->cbBuffer)
      ha->update(&ctx, app->pvBuffer, app->cbBuffer);
    ha->final(&ctx, out);
    return STATUS_SUCCESS;
  }
  if (!_wcsicmp(kdf, L"HMAC")) {
    *result = ha->digest_size;
    if (!out)
      return STATUS_SUCCESS;
    if (out_len < ha->digest_size)
      return STATUS_BUFFER_TOO_SMALL;
    const CNG_BUFFER *hk = find_kdf_buf(desc, KDF_HMAC_KEY);
    const void *key_ptr =
        (flags & KDF_USE_SECRET_AS_HMAC_KEY_FLAG) || !hk ? s->Data
                                                         : hk->pvBuffer;
    ULONG key_len =
        (flags & KDF_USE_SECRET_AS_HMAC_KEY_FLAG) || !hk ? s->Size
                                                         : hk->cbBuffer;
    MimeHmac hm;
    mime_hmac_init(&hm, ha, key_ptr, key_len);
    const CNG_BUFFER *pre = find_kdf_buf(desc, KDF_SECRET_PREPEND);
    const CNG_BUFFER *app = find_kdf_buf(desc, KDF_SECRET_APPEND);
    if (pre && pre->pvBuffer && pre->cbBuffer)
      mime_hmac_update(&hm, pre->pvBuffer, pre->cbBuffer);
    mime_hmac_update(&hm, s->Data, s->Size);
    if (app && app->pvBuffer && app->cbBuffer)
      mime_hmac_update(&hm, app->pvBuffer, app->cbBuffer);
    mime_hmac_final(&hm, out);
    mime_wipe(&hm, sizeof(hm));
    return STATUS_SUCCESS;
  }
  if (!_wcsicmp(kdf, L"TLS_PRF")) {
    const CNG_BUFFER *lbl = find_kdf_buf(desc, KDF_TLS_PRF_LABEL);
    const CNG_BUFFER *seed = find_kdf_buf(desc, KDF_TLS_PRF_SEED);
    *result = out_len;
    if (!out)
      return STATUS_SUCCESS;
    mime_tls_prf(find_kdf_buf(desc, KDF_HASH_ALGORITHM) ? ha : nullptr, s->Data,
                 s->Size, lbl ? lbl->pvBuffer : nullptr,
                 lbl ? lbl->cbBuffer : 0, seed ? seed->pvBuffer : nullptr,
                 seed ? seed->cbBuffer : 0, out, out_len);
    return STATUS_SUCCESS;
  }
  if (!_wcsicmp(kdf, L"HKDF")) {
    const CNG_BUFFER *salt = find_kdf_buf(desc, KDF_HKDF_SALT);
    const CNG_BUFFER *info = find_kdf_buf(desc, KDF_HKDF_INFO);
    *result = out_len;
    if (!out)
      return STATUS_SUCCESS;
    UCHAR prk[MIME_HASH_MAX_DIGEST];
    mime_hkdf_extract(ha, salt ? salt->pvBuffer : nullptr,
                      salt ? salt->cbBuffer : 0, s->Data, s->Size, prk);
    int rc = mime_hkdf_expand(ha, prk, ha->digest_size,
                              info ? info->pvBuffer : nullptr,
                              info ? info->cbBuffer : 0, out, out_len);
    mime_wipe(prk, sizeof(prk));
    return rc == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  }
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI BCryptKeyDerivation(PVOID key_handle, PVOID params, PUCHAR out,
                                   ULONG out_len, PULONG result, ULONG flags)
{
  if (flags || !result)
    return STATUS_INVALID_PARAMETER;
  KEY *k = key_of(key_handle);
  if (!k)
    return STATUS_INVALID_HANDLE;
  if (k->Alg->Info->Kind != ALG_KDF)
    return STATUS_NOT_SUPPORTED;
  const CNG_BUFFER_DESC *desc = params;
  *result = out_len;
  if (!out)
    return STATUS_SUCCESS;
  switch (k->Alg->Info->Kdf) {
  case KDF_PBKDF2: {
    const MimeHashAlg *ha = kdf_hash_alg(desc);
    if (!ha)
      return STATUS_NOT_SUPPORTED;
    const CNG_BUFFER *salt = find_kdf_buf(desc, KDF_SALT);
    const CNG_BUFFER *iter = find_kdf_buf(desc, KDF_ITERATION_COUNT);
    ULONG64 count = 10000ull;
    if (iter && iter->pvBuffer && iter->cbBuffer >= sizeof(ULONG64))
      memcpy(&count, iter->pvBuffer, sizeof(count));
    if (!count)
      return STATUS_INVALID_PARAMETER;
    mime_pbkdf2(ha, k->Secret, k->SecretLen, salt ? salt->pvBuffer : nullptr,
                salt ? salt->cbBuffer : 0, count, out, out_len);
    return STATUS_SUCCESS;
  }
  case KDF_SP800108: {
    const MimeHashAlg *ha = kdf_hash_alg(desc);
    if (!ha)
      return STATUS_NOT_SUPPORTED;
    const CNG_BUFFER *lbl = find_kdf_buf(desc, KDF_LABEL);
    const CNG_BUFFER *ctx = find_kdf_buf(desc, KDF_CONTEXT);
    mime_sp800108_hmac(ha, k->Secret, k->SecretLen,
                       lbl ? lbl->pvBuffer : nullptr, lbl ? lbl->cbBuffer : 0,
                       ctx ? ctx->pvBuffer : nullptr, ctx ? ctx->cbBuffer : 0,
                       out, out_len);
    return STATUS_SUCCESS;
  }
  case KDF_HKDF: {
    const MimeHashAlg *ha = k->HkdfHash ? k->HkdfHash : kdf_hash_alg(desc);
    if (!ha)
      return STATUS_NOT_SUPPORTED;
    const CNG_BUFFER *info = find_kdf_buf(desc, KDF_HKDF_INFO);
    UCHAR prk[MIME_HASH_MAX_DIGEST];
    const UCHAR *use_prk = k->HkdfPrk;
    ULONG prk_len = k->HkdfPrkLen;
    if (!k->HkdfFinalized) {
      const CNG_BUFFER *salt = find_kdf_buf(desc, KDF_HKDF_SALT);
      mime_hkdf_extract(ha, salt ? salt->pvBuffer : nullptr,
                        salt ? salt->cbBuffer : 0, k->Secret, k->SecretLen,
                        prk);
      use_prk = prk;
      prk_len = ha->digest_size;
    }
    int rc = mime_hkdf_expand(ha, use_prk, prk_len,
                              info ? info->pvBuffer : nullptr,
                              info ? info->cbBuffer : 0, out, out_len);
    mime_wipe(prk, sizeof(prk));
    return rc == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  }
  case KDF_TLS11:
  case KDF_TLS12: {
    const MimeHashAlg *ha =
        k->Alg->Info->Kdf == KDF_TLS12 ? kdf_hash_alg(desc) : nullptr;
    if (k->Alg->Info->Kdf == KDF_TLS12 && !ha)
      return STATUS_NOT_SUPPORTED;
    const CNG_BUFFER *lbl = find_kdf_buf(desc, KDF_TLS_PRF_LABEL);
    const CNG_BUFFER *seed = find_kdf_buf(desc, KDF_TLS_PRF_SEED);
    mime_tls_prf(ha, k->Secret, k->SecretLen, lbl ? lbl->pvBuffer : nullptr,
                 lbl ? lbl->cbBuffer : 0, seed ? seed->pvBuffer : nullptr,
                 seed ? seed->cbBuffer : 0, out, out_len);
    return STATUS_SUCCESS;
  }
  case KDF_CAPI: {
    const MimeHashAlg *ha = kdf_hash_alg(desc);
    if (!ha || out_len > 2u * ha->digest_size)
      return STATUS_INVALID_PARAMETER;
    UCHAR digest[MIME_HASH_MAX_DIGEST];
    mime_hash(ha, k->Secret, k->SecretLen, digest);
    mime_capi_expand(ha, digest, out, out_len);
    mime_wipe(digest, sizeof(digest));
    return STATUS_SUCCESS;
  }
  default:
    return STATUS_NOT_SUPPORTED;
  }
}

void NTAPI BCryptFreeBuffer(PVOID buffer)
{
  if (buffer)
    ExFreePool(buffer);
}

NTSTATUS NTAPI BCryptGetFipsAlgorithmMode(PBOOLEAN enabled)
{
  if (!enabled)
    return STATUS_INVALID_PARAMETER;
  *enabled = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CngGetFipsAlgorithmMode(PBOOLEAN enabled)
{
  return BCryptGetFipsAlgorithmMode(enabled);
}

/* the public keys a verifier imports; private blobs and key generation are not here yet. */
NTSTATUS NTAPI BCryptImportKeyPair(PVOID algorithm, PVOID import_key, PCWSTR type, PVOID *handle, PUCHAR input,
                                   ULONG size, ULONG flags)
{
    (void)flags;
    const ALG *a = alg_of(algorithm);
    if (!a || (a->Info->Kind != ALG_RSA && a->Info->Kind != ALG_ECDSA))
        return STATUS_INVALID_HANDLE;
    if (import_key || !type || !handle || !input)
        return STATUS_INVALID_PARAMETER;
    KEY *k = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*k), 'yKgC');
    if (!k)
        return STATUS_NO_MEMORY;
    k->Magic = KEY_MAGIC;
    k->Alg = a;
    NTSTATUS status = a->Info->Kind == ALG_RSA ? import_rsa(k, type, input, size) : import_ecc(k, type, input, size);
    if (!NT_SUCCESS(status)) {
        BCryptDestroyKey(k);
        return status;
    }
    *handle = k;
    return STATUS_SUCCESS;
}

static const MimeHashAlg *hash_named(PCWSTR name)
{
    for (ULONG i = 0; name && i < RTL_NUMBER_OF(g_algorithms); i++)
        if (g_algorithms[i].Kind == ALG_HASH && !_wcsicmp(g_algorithms[i].Name, name))
            return g_algorithms[i].Hash;
    return nullptr;
}

typedef struct PKCS1_PADDING_INFO {
    PCWSTR AlgId;
} PKCS1_PADDING_INFO;

typedef struct PSS_PADDING_INFO {
    PCWSTR AlgId;
    ULONG Salt;
} PSS_PADDING_INFO;

NTSTATUS NTAPI BCryptVerifySignature(PVOID handle, PVOID padding, PUCHAR hash, ULONG hash_size, PUCHAR signature,
                                     ULONG signature_size, ULONG flags)
{
    KEY *k = key_of(handle);
    if (!k)
        return STATUS_INVALID_HANDLE;
    if (!hash || !signature)
        return STATUS_INVALID_PARAMETER;
    int result;
    if (k->Rsa) {
        if (flags & BCRYPT_PAD_PSS) {
            const PSS_PADDING_INFO *pss = padding;
            const MimeHashAlg *alg = pss ? hash_named(pss->AlgId) : nullptr;
            if (!alg)
                return STATUS_INVALID_PARAMETER;
            result = mime_rsa_pss_verify(k->Rsa, alg, hash, hash_size, pss->Salt, signature, signature_size);
        } else if (flags & BCRYPT_PAD_PKCS1) {
            const PKCS1_PADDING_INFO *pkcs1 = padding;
            const MimeHashAlg *alg = pkcs1 && pkcs1->AlgId ? hash_named(pkcs1->AlgId) : nullptr;
            if (pkcs1 && pkcs1->AlgId && !alg)
                return STATUS_NOT_SUPPORTED;
            result = mime_rsa_pkcs1_verify(k->Rsa, alg, hash, hash_size, signature, signature_size);
        } else {
            return STATUS_INVALID_PARAMETER;
        }
    } else {
        if (!k->Ec.curve)
            return STATUS_INVALID_HANDLE;
        if (signature_size != 2 * mime_ec_size(k->Ec.curve))
            return STATUS_INVALID_SIGNATURE_;
        result = mime_ecdsa_verify(&k->Ec, hash, hash_size, signature, signature_size);
    }
    if (result == MIME_CRYPTO_OK)
        return STATUS_SUCCESS;
    return result == MIME_CRYPTO_ERR_NOMEM ? STATUS_NO_MEMORY : STATUS_INVALID_SIGNATURE_;
}

/* the size is always told. without a buffer that is all, a buffer too small is refused. */
static NTSTATUS export_begin(ULONG needed, PUCHAR out, ULONG size, PULONG result)
{
    *result = needed;
    if (out && size < needed)
        return STATUS_BUFFER_TOO_SMALL;
    return STATUS_SUCCESS;
}

/* BCRYPT_RSAKEY_BLOB of a public key: the exponent in as few bytes as hold it, then the modulus, both big endian. */
static NTSTATUS export_rsa(const KEY *k, PCWSTR type, PUCHAR out, ULONG size, PULONG result)
{
    if (!wcscmp(type, L"RSAPRIVATEBLOB") || !wcscmp(type, L"PRIVATEBLOB") || !wcscmp(type, L"RSAFULLPRIVATEBLOB"))
        return STATUS_INVALID_PARAMETER;
    if (wcscmp(type, L"RSAPUBLICBLOB") && wcscmp(type, L"PUBLICBLOB"))
        return STATUS_NOT_SUPPORTED;
    ULONG exponent = (mime_bn_bits(&k->Rsa->e) + 7) / 8, modulus = (mime_bn_bits(&k->Rsa->n) + 7) / 8;
    if (!exponent)
        exponent = 1;
    NTSTATUS status = export_begin(sizeof(RSAKEY_BLOB) + exponent + modulus, out, size, result);
    if (!out || !NT_SUCCESS(status))
        return status;
    RSAKEY_BLOB blob = {BCRYPT_RSAPUBLIC_MAGIC, k->Rsa->bits, exponent, modulus, 0, 0};
    memcpy(out, &blob, sizeof(blob));
    if (!mime_bn_to_bytes(&k->Rsa->e, out + sizeof(blob), exponent) ||
        !mime_bn_to_bytes(&k->Rsa->n, out + sizeof(blob) + exponent, modulus))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

/* BCRYPT_ECCKEY_BLOB of a public key. the blobs that carry the parameters of the curve are not written. */
static NTSTATUS export_ecc(const KEY *k, PCWSTR type, PUCHAR out, ULONG size, PULONG result)
{
    ULONG length = mime_ec_size(k->Ec.curve);
    /* windows tells the size of the public part before it finds the private one missing. */
    if (!wcscmp(type, L"PRIVATEBLOB") || !wcscmp(type, L"ECCPRIVATEBLOB")) {
        *result = sizeof(ECCKEY_BLOB) + 2 * length;
        return STATUS_INVALID_PARAMETER;
    }
    if (!wcscmp(type, L"ECCFULLPRIVATEBLOB"))
        return STATUS_INVALID_PARAMETER;
    if (wcscmp(type, L"PUBLICBLOB") && wcscmp(type, L"ECCPUBLICBLOB"))
        return STATUS_NOT_SUPPORTED;
    NTSTATUS status = export_begin(sizeof(ECCKEY_BLOB) + 2 * length, out, size, result);
    if (!out || !NT_SUCCESS(status))
        return status;
    ECCKEY_BLOB blob = {k->Ec.curve == &mime_p256 ? 0x31534345 : k->Ec.curve == &mime_p384 ? 0x33534345 : 0x35534345,
                        length};
    memcpy(out, &blob, sizeof(blob));
    memcpy(out + sizeof(blob), k->Ec.x, length);
    memcpy(out + sizeof(blob) + length, k->Ec.y, length);
    return STATUS_SUCCESS;
}

/*
 * BCryptExportKey of cng for the keys this module holds, public ones. a key to wrap with must be a
 * symmetric key, which there is none of here, and the blobs of the old providers are refused as windows does.
 */
static NTSTATUS export_sym(const KEY *k, PVOID export_key, PCWSTR type,
                           PUCHAR out, ULONG size, PULONG result)
{
  if (!_wcsicmp(type, L"KeyDataBlob")) {
    if (export_key)
      return STATUS_INVALID_HANDLE;
    ULONG need = (ULONG)sizeof(CNG_KEY_DATA_BLOB) + k->SecretLen;
    NTSTATUS st = export_begin(need, out, size, result);
    if (!out || !NT_SUCCESS(st))
      return st;
    CNG_KEY_DATA_BLOB hdr = {
      BCRYPT_KEY_DATA_BLOB_MAGIC,
      BCRYPT_KEY_DATA_BLOB_VERSION1,
      k->SecretLen,
    };
    memcpy(out, &hdr, sizeof(hdr));
    if (k->SecretLen)
      memcpy(out + sizeof(hdr), k->Secret, k->SecretLen);
    return STATUS_SUCCESS;
  }
  if (!_wcsicmp(type, L"OpaqueKeyBlob")) {
    if (export_key)
      return STATUS_INVALID_HANDLE;
    NTSTATUS st = export_begin(k->SecretLen, out, size, result);
    if (!out || !NT_SUCCESS(st))
      return st;
    if (k->SecretLen)
      memcpy(out, k->Secret, k->SecretLen);
    return STATUS_SUCCESS;
  }
  if (!_wcsicmp(type, L"Rfc3565KeyWrapBlob")) {
    KEY *kek = key_of(export_key);
    if (!kek || kek->Alg->Info->Cipher != CIPHER_AES)
      return STATUS_INVALID_HANDLE;
    if (k->SecretLen < 16u || (k->SecretLen & 7u))
      return STATUS_INVALID_PARAMETER;
    ULONG need = k->SecretLen + 8u;
    NTSTATUS st = export_begin(need, out, size, result);
    if (!out || !NT_SUCCESS(st))
      return st;
    return mime_aes_wrap(&kek->Sym.Aes, k->Secret, k->SecretLen, out) ==
                   MIME_CRYPTO_OK
               ? STATUS_SUCCESS
               : STATUS_INVALID_PARAMETER;
  }
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI BCryptExportKey(PVOID handle, PVOID export_key, PCWSTR type,
                               PUCHAR output, ULONG size, PULONG result,
                               ULONG flags)
{
  static const WCHAR *const capi[] = {
    L"CAPIPUBLICBLOB",      L"CAPIPRIVATEBLOB",     L"CAPIDSAPUBLICBLOB",
    L"CAPIDSAPRIVATEBLOB",  L"V2CAPIDSAPUBLICBLOB", L"V2CAPIDSAPRIVATEBLOB",
    L"CAPIDHPUBLICBLOB",    L"CAPIDHPRIVATEBLOB",
  };
  if (!result || !type)
    return STATUS_INVALID_PARAMETER;
  KEY *k = key_of(handle);
  if (!k)
    return STATUS_INVALID_HANDLE;
  for (ULONG i = 0; i < RTL_NUMBER_OF(capi); i++) {
    if (!wcscmp(type, capi[i]))
      return STATUS_NOT_SUPPORTED;
  }
  if (flags)
    return STATUS_INVALID_PARAMETER;
  if (k->Alg->Info->Kind == ALG_CIPHER || k->Alg->Info->Kind == ALG_KDF)
    return export_sym(k, export_key, type, output, size, result);
  if (export_key)
    return STATUS_INVALID_HANDLE;
  if (k->Rsa)
    return export_rsa(k, type, output, size, result);
  if (k->Ec.curve)
    return export_ecc(k, type, output, size, result);
  return STATUS_INVALID_HANDLE;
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

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
