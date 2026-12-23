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
  BOOLEAN Reusable, Finalized;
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
  ULONG PendingBits;
  BOOLEAN PendingPair;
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
    void *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, 'KgnC');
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
static ALG *g_pseudo_map[64];
static volatile LONG g_pseudo_ready = 0;

static void init_pseudo_map(void)
{
  if (__builtin_expect(
    __atomic_load_n(&g_pseudo_ready, __ATOMIC_ACQUIRE) == 2, 1
  )) {
    return;
  }
  LONG expected = 0;
  if (__atomic_compare_exchange_n(
    &g_pseudo_ready, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE
  )) {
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
      ALG *a = &g_pseudo[i];
      for (ULONG j = 0; j < RTL_NUMBER_OF(g_algorithms); j++) {
        if (!wcscmp(g_algorithms[j].Name, table[i].Name)) {
          a->Info = &g_algorithms[j];
          break;
        }
      }
      a->Hmac = table[i].Hmac;
      a->Chain = table[i].Chain;
      a->Magic = ALG_MAGIC;
      ULONG slot = (ULONG)(table[i].Value >> 4);
      if (slot < RTL_NUMBER_OF(g_pseudo_map)) {
        g_pseudo_map[slot] = a;
      }
    }
    __atomic_store_n(&g_pseudo_ready, 2, __ATOMIC_RELEASE);
    return;
  }
  while (__atomic_load_n(&g_pseudo_ready, __ATOMIC_ACQUIRE) != 2) {
    __asm__ __volatile__("pause");
  }
}

static const ALG *pseudo_handle(ULONG_PTR value)
{
  if ((value & 0xFu) != 1u) {
    return nullptr;
  }
  ULONG_PTR slot = value >> 4;
  if (slot >= RTL_NUMBER_OF(g_pseudo_map)) {
    return nullptr;
  }
  init_pseudo_map();
  return g_pseudo_map[slot];
}

static const ALG *alg_of(PVOID handle)
{
  ULONG_PTR v = (ULONG_PTR)handle;
  if (__builtin_expect(v >= 0x1000u, 1)) {
    const ALG *a = handle;
    return a->Magic == ALG_MAGIC ? a : nullptr;
  }
  return pseudo_handle(v);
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
    if (!h || h->Finalized)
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
    if (!h || h->Finalized)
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
    h->Finalized = !h->Reusable;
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
    /* a finished slot starts over, with the reusable flag or without. */
    slot->Reusable = TRUE;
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

#define CNG_ENTROPY_MAGIC 0x637253797072744Eull
#define CNG_SSL_PROV_MAGIC 0x44444441u
#define CNG_SSL_KEY_MAGIC 0x594B4C53u
#define CNG_SSL_BLOB_MAGIC 0x424B4C53u
#define CNG_PROV_TAG 'rpGC'
#define CNG_SSL_TAG 'lsGC'
#define CNG_ENT_TAG 'neGC'
#define NTE_INVALID_HANDLE_ ((NTSTATUS)0x80090026L)
#define NTE_BAD_DATA_ ((NTSTATUS)0x80090005L)
#define NTE_BUFFER_TOO_SMALL_ ((NTSTATUS)0x80090028L)
#define NTE_NOT_SUPPORTED_ ((NTSTATUS)0x80090029L)

typedef struct _CNG_ENTROPY_SOURCE {
  ULONG64 Magic;
  LIST_ENTRY Link;
  ULONG Type;
  ULONG Pad;
  PWSTR Name;
  PVOID Callback;
  PVOID CallbackContext;
} CNG_ENTROPY_SOURCE;

MIME_FIELD_AT(CNG_ENTROPY_SOURCE, Type, 0x18);
MIME_FIELD_AT(CNG_ENTROPY_SOURCE, Callback, 0x28);

typedef struct _CNG_PROVIDER_ENTRY {
  LIST_ENTRY Link;
  PWSTR Name;
  ULONG Flags;
} CNG_PROVIDER_ENTRY;

typedef struct _CNG_CTX_FUNC_ENTRY {
  LIST_ENTRY Link;
  ULONG Table;
  PWSTR Context;
  ULONG InterfaceId;
  PWSTR Function;
  PWSTR Provider;
  ULONG Position;
} CNG_CTX_FUNC_ENTRY;

typedef struct _CNG_CRYPT_PROVIDER_REF {
  ULONG dwInterface;
  PWSTR pszFunction;
  PWSTR pszProvider;
  ULONG cProperties;
  PVOID *rgpProperties;
  PVOID pUM;
  PVOID pKM;
} CNG_CRYPT_PROVIDER_REF;

typedef struct _CNG_CRYPT_PROVIDER_REFS {
  ULONG cProviders;
  CNG_CRYPT_PROVIDER_REF **rgpProviders;
} CNG_CRYPT_PROVIDER_REFS;

typedef struct _CNG_SSL_PROVIDER {
  ULONG Size;
  ULONG Magic;
  ULONG Version;
  ULONG Flags;
  volatile LONG RefCount;
  ULONG Pad0;
  UCHAR Reserved[0x198];
} CNG_SSL_PROVIDER;

MIME_STATIC_ASSERT(sizeof(CNG_SSL_PROVIDER) == 0x1B0, "CNG_SSL_PROVIDER size");

typedef struct _CNG_SSL_CIPHER_SUITE {
  ULONG dwProtocol;
  ULONG dwCipherSuite;
  ULONG dwBaseCipherSuite;
  WCHAR szCipherSuite[64];
  WCHAR szCipher[64];
  ULONG dwCipherLen;
  ULONG dwCipherBlockLen;
  WCHAR szHash[64];
  ULONG dwHashLen;
  WCHAR szExchange[64];
  ULONG dwMinExchangeLen;
  ULONG dwMaxExchangeLen;
  WCHAR szCertificate[64];
  ULONG dwKeyType;
} CNG_SSL_CIPHER_SUITE;

typedef struct _CNG_SSL_CIPHER_LENGTHS {
  ULONG cbLength;
  ULONG dwHeaderLen;
  ULONG dwFixedTrailerLen;
  ULONG dwMaxVariableTrailerLen;
  ULONG dwFlags;
} CNG_SSL_CIPHER_LENGTHS;

typedef struct _CNG_SSL_KEY {
  ULONG Size;
  ULONG Magic;
  ULONG Protocol;
  ULONG CipherSuite;
  ULONG KeyLen;
  ULONG IvLen;
  ULONG MacKeyLen;
  ULONG IsAead;
  ULONG IsTls13;
  ULONG Pad;
  UCHAR Key[32];
  UCHAR Iv[16];
  UCHAR MacKey[48];
  MimeAes Aes;
} CNG_SSL_KEY;

typedef struct _CNG_SSL_KEY_BLOB {
  ULONG Magic;
  ULONG Protocol;
  ULONG CipherSuite;
  ULONG KeyLen;
  ULONG IvLen;
  ULONG MacKeyLen;
  ULONG IsAead;
  ULONG IsTls13;
  UCHAR Key[32];
  UCHAR Iv[16];
  UCHAR MacKey[48];
} CNG_SSL_KEY_BLOB;

static volatile LONG g_cng_ext_init = 0;
static KSPIN_LOCK g_cng_ext_lock;
static LIST_ENTRY g_entropy_sources;
static LIST_ENTRY g_cng_providers;
static LIST_ENTRY g_cng_ctx_funcs;
static UCHAR g_entropy_pool[32];

static void cng_ext_ensure_init(void)
{
  if (__atomic_load_n(&g_cng_ext_init, __ATOMIC_ACQUIRE) == 2) {
    return;
  }
  LONG expected = 0;
  if (__atomic_compare_exchange_n(
    &g_cng_ext_init, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE
  )) {
    KeInitializeSpinLock(&g_cng_ext_lock);
    InitializeListHead(&g_entropy_sources);
    InitializeListHead(&g_cng_providers);
    InitializeListHead(&g_cng_ctx_funcs);
    MimeRandomBytes(g_entropy_pool, sizeof(g_entropy_pool));
    __atomic_store_n(&g_cng_ext_init, 2, __ATOMIC_RELEASE);
    return;
  }
  while (__atomic_load_n(&g_cng_ext_init, __ATOMIC_ACQUIRE) != 2) {
    __asm__ __volatile__("pause");
  }
}

static PWSTR cng_dup_wstr(PCWSTR src)
{
  if (!src) {
    return nullptr;
  }
  SIZE_T len = 0;
  while (src[len]) {
    len++;
  }
  PWSTR dst = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (len + 1) * sizeof(WCHAR), CNG_PROV_TAG
  );
  if (dst) {
    memcpy(dst, src, (len + 1) * sizeof(WCHAR));
  }
  return dst;
}

static void cng_copy_wstr(WCHAR *dst, SIZE_T cap, PCWSTR src)
{
  SIZE_T i = 0;
  if (src) {
    while (i + 1 < cap && src[i]) {
      dst[i] = src[i];
      i++;
    }
  }
  dst[i] = 0;
}

NTSTATUS NTAPI EntropyRegisterSource(
  PHANDLE source_handle,
  ULONG source_type,
  PCWSTR source_name
)
{
  cng_ext_ensure_init();
  if (!source_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_ENTROPY_SOURCE *src = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*src), CNG_ENT_TAG
  );
  if (!src) {
    return STATUS_NO_MEMORY;
  }
  memset(src, 0, sizeof(*src));
  src->Magic = CNG_ENTROPY_MAGIC;
  src->Type = source_type;
  src->Name = cng_dup_wstr(source_name);

  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  InsertTailList(&g_entropy_sources, &src->Link);
  KeReleaseSpinLock(&g_cng_ext_lock, irql);

  *source_handle = (HANDLE)src;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI EntropyUnregisterSource(HANDLE source_handle)
{
  cng_ext_ensure_init();
  CNG_ENTROPY_SOURCE *src = (CNG_ENTROPY_SOURCE *)source_handle;
  if (!src || src->Magic != CNG_ENTROPY_MAGIC) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  RemoveEntryList(&src->Link);
  KeReleaseSpinLock(&g_cng_ext_lock, irql);

  src->Magic = 0;
  if (src->Name) {
    ExFreePool(src->Name);
  }
  ExFreePool(src);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI EntropyProvideData(
  HANDLE source_handle,
  const UCHAR *data,
  ULONG data_len,
  ULONG entropy_estimate
)
{
  (void)entropy_estimate;
  cng_ext_ensure_init();
  CNG_ENTROPY_SOURCE *src = (CNG_ENTROPY_SOURCE *)source_handle;
  if (!src || src->Magic != CNG_ENTROPY_MAGIC) {
    return STATUS_INVALID_PARAMETER;
  }
  if (!data || !data_len) {
    return STATUS_SUCCESS;
  }

  MimeHashCtx ctx;
  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  mime_sha256.init(&ctx);
  mime_sha256.update(&ctx, g_entropy_pool, sizeof(g_entropy_pool));
  mime_sha256.update(&ctx, data, data_len);
  mime_sha256.final(&ctx, g_entropy_pool);
  KeReleaseSpinLock(&g_cng_ext_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI EntropyRegisterCallback(
  HANDLE source_handle,
  PVOID callback,
  PVOID context
)
{
  cng_ext_ensure_init();
  CNG_ENTROPY_SOURCE *src = (CNG_ENTROPY_SOURCE *)source_handle;
  if (!src || src->Magic != CNG_ENTROPY_MAGIC || src->Type != 3) {
    return STATUS_INVALID_PARAMETER;
  }
  src->Callback = callback;
  src->CallbackContext = context;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptGenerateKeyPair(
  PVOID algorithm,
  PVOID *handle,
  ULONG length,
  ULONG flags
)
{
  (void)flags;
  const ALG *a = alg_of(algorithm);
  if (!a || (a->Info->Kind != ALG_RSA && a->Info->Kind != ALG_ECDSA)) {
    return STATUS_INVALID_HANDLE;
  }
  if (!handle) {
    return STATUS_INVALID_PARAMETER;
  }

  KEY *k = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*k), 'yKgC');
  if (!k) {
    return STATUS_NO_MEMORY;
  }
  memset(k, 0, sizeof(*k));
  k->Magic = KEY_MAGIC;
  k->Alg = a;
  k->PendingPair = TRUE;

  if (a->Info->Kind == ALG_RSA) {
    k->PendingBits = length ? length : 2048;
  }
  else {
    const MimeEcCurve *curve = a->Info->Curve ? *a->Info->Curve : nullptr;
    if (!curve) {
      if (length == 384) {
        curve = &mime_p384;
      }
      else if (length == 521) {
        curve = &mime_p521;
      }
      else {
        curve = &mime_p256;
      }
    }
    k->Ec.curve = curve;
    k->PendingBits = mime_ec_bits(curve);
  }

  *handle = k;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptFinalizeKeyPair(PVOID handle, ULONG flags)
{
  (void)flags;
  KEY *k = key_of(handle);
  if (!k) {
    return STATUS_INVALID_HANDLE;
  }
  if (!k->PendingPair) {
    return STATUS_SUCCESS;
  }

  if (k->Alg->Info->Kind == ALG_RSA) {
    k->Rsa = mime_rsa_new();
    if (!k->Rsa) {
      return STATUS_NO_MEMORY;
    }
    int rc = mime_rsa_generate(k->Rsa, k->PendingBits ? k->PendingBits : 2048);
    if (rc != MIME_CRYPTO_OK) {
      mime_rsa_free(k->Rsa);
      k->Rsa = nullptr;
      return STATUS_INVALID_PARAMETER;
    }
  }
  else if (k->Alg->Info->Kind == ALG_ECDSA) {
    const MimeEcCurve *curve = k->Ec.curve ? k->Ec.curve : &mime_p256;
    int rc = mime_ec_generate(&k->Ec, curve);
    if (rc != MIME_CRYPTO_OK) {
      return STATUS_INVALID_PARAMETER;
    }
  }
  else {
    return STATUS_NOT_SUPPORTED;
  }

  k->PendingPair = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptSignHash(
  PVOID handle,
  PVOID padding,
  PUCHAR input,
  ULONG input_size,
  PUCHAR output,
  ULONG output_size,
  PULONG result,
  ULONG flags
)
{
  KEY *k = key_of(handle);
  if (!k) {
    return STATUS_INVALID_HANDLE;
  }
  if (!input || !result) {
    return STATUS_INVALID_PARAMETER;
  }

  if (k->Rsa) {
    ULONG sig_len = (k->Rsa->bits + 7u) / 8u;
    *result = sig_len;
    if (!output) {
      return STATUS_SUCCESS;
    }
    if (output_size < sig_len) {
      return STATUS_BUFFER_TOO_SMALL;
    }

    int rc;
    if (flags & BCRYPT_PAD_PSS) {
      const PSS_PADDING_INFO *pss = padding;
      const MimeHashAlg *alg = pss ? hash_named(pss->AlgId) : nullptr;
      if (!alg) {
        return STATUS_INVALID_PARAMETER;
      }
      rc = mime_rsa_pss_sign(k->Rsa, alg, input, input_size, pss->Salt, output);
    }
    else if (flags & BCRYPT_PAD_PKCS1) {
      const PKCS1_PADDING_INFO *pkcs1 = padding;
      const MimeHashAlg *alg =
        (pkcs1 && pkcs1->AlgId) ? hash_named(pkcs1->AlgId) : nullptr;
      if (pkcs1 && pkcs1->AlgId && !alg) {
        return STATUS_NOT_SUPPORTED;
      }
      rc = mime_rsa_pkcs1_sign(k->Rsa, alg, input, input_size, output);
    }
    else {
      rc = mime_rsa_pkcs1_sign(k->Rsa, nullptr, input, input_size, output);
    }
    return rc == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  }

  if (k->Ec.curve && k->Ec.private_key) {
    ULONG sig_len = 2u * mime_ec_size(k->Ec.curve);
    *result = sig_len;
    if (!output) {
      return STATUS_SUCCESS;
    }
    if (output_size < sig_len) {
      return STATUS_BUFFER_TOO_SMALL;
    }
    int rc = mime_ecdsa_sign(&k->Ec, input, input_size, output);
    return rc == MIME_CRYPTO_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  }

  return STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI BCryptRegisterProvider(
  PCWSTR provider,
  ULONG flags,
  PVOID reg
)
{
  (void)reg;
  cng_ext_ensure_init();
  if (!provider) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_PROVIDER_ENTRY *entry = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*entry), CNG_PROV_TAG
  );
  if (!entry) {
    return STATUS_NO_MEMORY;
  }
  entry->Name = cng_dup_wstr(provider);
  entry->Flags = flags;

  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  InsertTailList(&g_cng_providers, &entry->Link);
  KeReleaseSpinLock(&g_cng_ext_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptUnregisterProvider(PCWSTR provider)
{
  cng_ext_ensure_init();
  if (!provider) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_PROVIDER_ENTRY *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  for (
    PLIST_ENTRY e = g_cng_providers.Flink;
    e != &g_cng_providers;
    e = e->Flink
  ) {
    CNG_PROVIDER_ENTRY *cur = CONTAINING_RECORD(e, CNG_PROVIDER_ENTRY, Link);
    if (cur->Name && !_wcsicmp(cur->Name, provider)) {
      RemoveEntryList(&cur->Link);
      found = cur;
      break;
    }
  }
  KeReleaseSpinLock(&g_cng_ext_lock, irql);

  if (!found) {
    return STATUS_NOT_FOUND_;
  }
  if (found->Name) {
    ExFreePool(found->Name);
  }
  ExFreePool(found);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptAddContextFunctionProvider(
  ULONG table,
  PCWSTR context,
  ULONG interface_id,
  PCWSTR function,
  PCWSTR provider,
  ULONG position
)
{
  cng_ext_ensure_init();
  if (!context || !function || !provider) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_CTX_FUNC_ENTRY *entry = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*entry), CNG_PROV_TAG
  );
  if (!entry) {
    return STATUS_NO_MEMORY;
  }
  memset(entry, 0, sizeof(*entry));
  entry->Table = table;
  entry->Context = cng_dup_wstr(context);
  entry->InterfaceId = interface_id;
  entry->Function = cng_dup_wstr(function);
  entry->Provider = cng_dup_wstr(provider);
  entry->Position = position;

  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  if (position == 0) {
    InsertHeadList(&g_cng_ctx_funcs, &entry->Link);
  }
  else {
    InsertTailList(&g_cng_ctx_funcs, &entry->Link);
  }
  KeReleaseSpinLock(&g_cng_ext_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptResolveProviders(
  PCWSTR context,
  ULONG interface_id,
  PCWSTR function,
  PCWSTR provider,
  ULONG mode,
  ULONG flags,
  PULONG buffer_size,
  PVOID *buffer_out
)
{
  (void)context;
  (void)mode;
  (void)flags;
  cng_ext_ensure_init();
  if (!buffer_size || !buffer_out) {
    return STATUS_INVALID_PARAMETER;
  }

  PCWSTR prov_name = provider ? provider : L"Microsoft Primitive Provider";
  PCWSTR func_name = function ? function : L"AES";
  SIZE_T prov_bytes = (wcslen(prov_name) + 1) * sizeof(WCHAR);
  SIZE_T func_bytes = (wcslen(func_name) + 1) * sizeof(WCHAR);
  SIZE_T total =
    sizeof(CNG_CRYPT_PROVIDER_REFS) +
    sizeof(CNG_CRYPT_PROVIDER_REF *) +
    sizeof(CNG_CRYPT_PROVIDER_REF) +
    prov_bytes +
    func_bytes;

  if (!*buffer_out) {
    *buffer_out = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, CNG_PROV_TAG);
    if (!*buffer_out) {
      return STATUS_NO_MEMORY;
    }
    *buffer_size = (ULONG)total;
  }
  else if (*buffer_size < total) {
    *buffer_size = (ULONG)total;
    return STATUS_BUFFER_TOO_SMALL;
  }

  UCHAR *base = (UCHAR *)*buffer_out;
  memset(base, 0, total);
  CNG_CRYPT_PROVIDER_REFS *refs = (CNG_CRYPT_PROVIDER_REFS *)base;
  CNG_CRYPT_PROVIDER_REF **arr =
    (CNG_CRYPT_PROVIDER_REF **)(base + sizeof(CNG_CRYPT_PROVIDER_REFS));
  CNG_CRYPT_PROVIDER_REF *item =
    (CNG_CRYPT_PROVIDER_REF *)((UCHAR *)arr + sizeof(CNG_CRYPT_PROVIDER_REF *));
  PWSTR func_dst = (PWSTR)((UCHAR *)item + sizeof(CNG_CRYPT_PROVIDER_REF));
  PWSTR prov_dst = (PWSTR)((UCHAR *)func_dst + func_bytes);

  memcpy(func_dst, func_name, func_bytes);
  memcpy(prov_dst, prov_name, prov_bytes);
  item->dwInterface = interface_id ? interface_id : 1;
  item->pszFunction = func_dst;
  item->pszProvider = prov_dst;
  arr[0] = item;
  refs->cProviders = 1;
  refs->rgpProviders = arr;
  *buffer_size = (ULONG)total;
  return STATUS_SUCCESS;
}

static CNG_SSL_PROVIDER *ssl_prov_of(HANDLE h)
{
  CNG_SSL_PROVIDER *p = (CNG_SSL_PROVIDER *)h;
  if (
    !p ||
    p->Size < sizeof(CNG_SSL_PROVIDER) ||
    p->Magic != CNG_SSL_PROV_MAGIC
  ) {
    return nullptr;
  }
  return p;
}

static CNG_SSL_KEY *ssl_key_of(HANDLE h)
{
  CNG_SSL_KEY *k = (CNG_SSL_KEY *)h;
  if (!k || k->Size < sizeof(CNG_SSL_KEY) || k->Magic != CNG_SSL_KEY_MAGIC) {
    return nullptr;
  }
  return k;
}

NTSTATUS NTAPI SslOpenProvider(
  PHANDLE provider_out,
  PCWSTR provider_name,
  ULONG flags
)
{
  (void)provider_name;
  cng_ext_ensure_init();
  if (!provider_out) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_SSL_PROVIDER *prov = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*prov), CNG_SSL_TAG
  );
  if (!prov) {
    return STATUS_NO_MEMORY;
  }
  memset(prov, 0, sizeof(*prov));
  prov->Size = sizeof(*prov);
  prov->Magic = CNG_SSL_PROV_MAGIC;
  prov->Version = 1;
  prov->Flags = flags;
  prov->RefCount = 1;
  *provider_out = (HANDLE)prov;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslIncrementProviderReferenceCount(HANDLE provider)
{
  CNG_SSL_PROVIDER *prov = ssl_prov_of(provider);
  if (!prov) {
    return NTE_INVALID_HANDLE_;
  }
  __atomic_add_fetch(&prov->RefCount, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslDecrementProviderReferenceCount(HANDLE provider)
{
  CNG_SSL_PROVIDER *prov = ssl_prov_of(provider);
  if (!prov) {
    return NTE_INVALID_HANDLE_;
  }
  if (__atomic_sub_fetch(&prov->RefCount, 1, __ATOMIC_ACQ_REL) <= 0) {
    prov->Magic = 0;
    ExFreePool(prov);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslFreeObject(HANDLE object, ULONG flags)
{
  (void)flags;
  if (!object) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_PROVIDER *prov = ssl_prov_of(object);
  if (prov) {
    return SslDecrementProviderReferenceCount(object);
  }
  CNG_SSL_KEY *key = ssl_key_of(object);
  if (key) {
    mime_wipe(key, sizeof(*key));
    ExFreePool(key);
    return STATUS_SUCCESS;
  }
  return NTE_INVALID_HANDLE_;
}

typedef struct _SSL_SUITE_DESC {
  ULONG Suite;
  PCWSTR SuiteName;
  PCWSTR CipherName;
  ULONG CipherLen;
  ULONG BlockLen;
  PCWSTR HashName;
  ULONG HashLen;
  PCWSTR ExchangeName;
  PCWSTR CertName;
  ULONG IsAead;
} SSL_SUITE_DESC;

static const SSL_SUITE_DESC g_ssl_suites[] = {
  {
    0x1301, L"TLS_AES_128_GCM_SHA256",
    L"AES", 128, 16, L"SHA256", 32, L"ECDH", L"ECDSA", 1
  },
  {
    0x1302, L"TLS_AES_256_GCM_SHA384",
    L"AES", 256, 16, L"SHA384", 48, L"ECDH", L"ECDSA", 1
  },
  {
    0xC02F, L"TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256",
    L"AES", 128, 16, L"SHA256", 32, L"ECDH", L"RSA", 1
  },
  {
    0xC030, L"TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384",
    L"AES", 256, 16, L"SHA384", 48, L"ECDH", L"RSA", 1
  },
  {
    0xC02B, L"TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256",
    L"AES", 128, 16, L"SHA256", 32, L"ECDH", L"ECDSA", 1
  },
  {
    0xC02C, L"TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384",
    L"AES", 256, 16, L"SHA384", 48, L"ECDH", L"ECDSA", 1
  },
  {
    0x009C, L"TLS_RSA_WITH_AES_128_GCM_SHA256",
    L"AES", 128, 16, L"SHA256", 32, L"RSA", L"RSA", 1
  },
  {
    0x009D, L"TLS_RSA_WITH_AES_256_GCM_SHA384",
    L"AES", 256, 16, L"SHA384", 48, L"RSA", L"RSA", 1
  },
  {
    0xC027, L"TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256",
    L"AES", 128, 16, L"SHA256", 32, L"ECDH", L"RSA", 0
  },
  {
    0xC028, L"TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA384",
    L"AES", 256, 16, L"SHA384", 48, L"ECDH", L"RSA", 0
  },
  {
    0x003C, L"TLS_RSA_WITH_AES_128_CBC_SHA256",
    L"AES", 128, 16, L"SHA256", 32, L"RSA", L"RSA", 0
  },
  {
    0x003D, L"TLS_RSA_WITH_AES_256_CBC_SHA256",
    L"AES", 256, 16, L"SHA256", 32, L"RSA", L"RSA", 0
  },
  {
    0x002F, L"TLS_RSA_WITH_AES_128_CBC_SHA",
    L"AES", 128, 16, L"SHA1", 20, L"RSA", L"RSA", 0
  },
  {
    0x0035, L"TLS_RSA_WITH_AES_256_CBC_SHA",
    L"AES", 256, 16, L"SHA1", 20, L"RSA", L"RSA", 0
  },
};

static const SSL_SUITE_DESC *ssl_find_suite(ULONG suite)
{
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_ssl_suites); i++) {
    if (g_ssl_suites[i].Suite == suite) {
      return &g_ssl_suites[i];
    }
  }
  return nullptr;
}

NTSTATUS NTAPI SslLookupCipherSuiteInfo(
  HANDLE provider,
  ULONG protocol,
  ULONG cipher_suite,
  ULONG key_type,
  CNG_SSL_CIPHER_SUITE *info,
  ULONG flags
)
{
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  if (!info) {
    return STATUS_INVALID_PARAMETER;
  }

  const SSL_SUITE_DESC *d = ssl_find_suite(cipher_suite);
  if (!d) {
    return STATUS_NOT_FOUND_;
  }

  memset(info, 0, sizeof(*info));
  info->dwProtocol = protocol;
  info->dwCipherSuite = cipher_suite;
  info->dwBaseCipherSuite = cipher_suite;
  cng_copy_wstr(info->szCipherSuite, 64, d->SuiteName);
  cng_copy_wstr(info->szCipher, 64, d->CipherName);
  info->dwCipherLen = d->CipherLen;
  info->dwCipherBlockLen = d->BlockLen;
  cng_copy_wstr(info->szHash, 64, d->HashName);
  info->dwHashLen = d->HashLen;
  cng_copy_wstr(info->szExchange, 64, d->ExchangeName);
  info->dwMinExchangeLen = 256;
  info->dwMaxExchangeLen = 4096;
  cng_copy_wstr(info->szCertificate, 64, d->CertName);
  info->dwKeyType = key_type;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslLookupCipherLengths(
  HANDLE provider,
  ULONG protocol,
  ULONG cipher_suite,
  ULONG key_type,
  CNG_SSL_CIPHER_LENGTHS *lengths,
  ULONG lengths_size,
  ULONG flags
)
{
  (void)key_type;
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  if (!lengths || lengths_size < sizeof(*lengths)) {
    return STATUS_INVALID_PARAMETER;
  }

  const SSL_SUITE_DESC *d = ssl_find_suite(cipher_suite);
  if (!d) {
    return STATUS_NOT_FOUND_;
  }

  lengths->cbLength = sizeof(*lengths);
  if (d->IsAead) {
    lengths->dwHeaderLen = (protocol == 0x0304) ? 0 : 8;
    lengths->dwFixedTrailerLen = 16;
    lengths->dwMaxVariableTrailerLen = (protocol == 0x0304) ? 1 : 0;
  }
  else {
    lengths->dwHeaderLen = (protocol >= 0x0302) ? d->BlockLen : 0;
    lengths->dwFixedTrailerLen = d->HashLen;
    lengths->dwMaxVariableTrailerLen = d->BlockLen;
  }
  lengths->dwFlags = 0;
  return STATUS_SUCCESS;
}

static void ssl_build_nonce(
  const CNG_SSL_KEY *key,
  ULONG64 seq,
  UCHAR nonce[12]
)
{
  if (key->IsTls13) {
    memcpy(nonce, key->Iv, 12);
    for (ULONG i = 0; i < 8; i++) {
      nonce[4 + i] ^= (UCHAR)(seq >> (56u - i * 8u));
    }
  }
  else {
    memcpy(nonce, key->Iv, 4);
    for (ULONG i = 0; i < 8; i++) {
      nonce[4 + i] = (UCHAR)(seq >> (56u - i * 8u));
    }
  }
}

NTSTATUS NTAPI SslEncryptPacket(
  HANDLE provider,
  HANDLE key_handle,
  PUCHAR input,
  ULONG input_len,
  PUCHAR output,
  ULONG output_len,
  PULONG result,
  ULONG64 seq_num,
  ULONG content_type,
  ULONG flags
)
{
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_KEY *k = ssl_key_of(key_handle);
  if (!k) {
    return NTE_INVALID_HANDLE_;
  }
  if (!result) {
    return STATUS_INVALID_PARAMETER;
  }

  if (k->IsAead) {
    ULONG hdr = k->IsTls13 ? 0 : 8;
    ULONG need = hdr + input_len + 16;
    *result = need;
    if (!output) {
      return STATUS_SUCCESS;
    }
    if (output_len < need) {
      return NTE_BUFFER_TOO_SMALL_;
    }

    UCHAR nonce[12];
    ssl_build_nonce(k, seq_num, nonce);
    if (hdr) {
      memcpy(output, nonce + 4, 8);
    }

    UCHAR aad[13];
    for (ULONG i = 0; i < 8; i++) {
      aad[i] = (UCHAR)(seq_num >> (56u - i * 8u));
    }
    aad[8] = (UCHAR)content_type;
    aad[9] = (UCHAR)((k->Protocol >> 8) & 0xFFu);
    aad[10] = (UCHAR)(k->Protocol & 0xFFu);
    aad[11] = (UCHAR)((input_len >> 8) & 0xFFu);
    aad[12] = (UCHAR)(input_len & 0xFFu);

    MimeGcm gcm;
    mime_gcm_init(&gcm, &k->Aes, nonce, 12);
    mime_gcm_aad(&gcm, aad, sizeof(aad));
    if (input_len) {
      mime_gcm_encrypt(&gcm, &k->Aes, input, output + hdr, input_len);
    }
    mime_gcm_tag(&gcm, &k->Aes, output + hdr + input_len, 16);
    return STATUS_SUCCESS;
  }

  ULONG mac_len = k->MacKeyLen ? k->MacKeyLen : 32;
  ULONG pad_len = 16u - ((input_len + mac_len + 1u) & 15u);
  ULONG total = 16u + input_len + mac_len + pad_len + 1u;
  *result = total;
  if (!output) {
    return STATUS_SUCCESS;
  }
  if (output_len < total) {
    return NTE_BUFFER_TOO_SMALL_;
  }

  UCHAR iv[16];
  MimeRandomBytes(iv, sizeof(iv));
  memcpy(output, iv, 16);
  if (input_len) {
    memcpy(output + 16, input, input_len);
  }
  const MimeHashAlg *ha = (mac_len == 20) ? &mime_sha1 : &mime_sha256;
  mime_hmac(ha, k->MacKey, mac_len, input, input_len, output + 16 + input_len);
  memset(output + 16 + input_len + mac_len, (int)pad_len, pad_len + 1u);
  mime_cbc_encrypt(
    &mime_cipher_aes,
    &k->Aes,
    iv,
    output + 16,
    output + 16,
    total - 16
  );
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslDecryptPacket(
  HANDLE provider,
  HANDLE key_handle,
  PUCHAR input,
  ULONG input_len,
  PUCHAR output,
  ULONG output_len,
  PULONG result,
  ULONG64 seq_num,
  ULONG flags
)
{
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_KEY *k = ssl_key_of(key_handle);
  if (!k) {
    return NTE_INVALID_HANDLE_;
  }
  if (!input || !result) {
    return STATUS_INVALID_PARAMETER;
  }

  if (k->IsAead) {
    ULONG hdr = k->IsTls13 ? 0 : 8;
    if (input_len < hdr + 16) {
      return NTE_BAD_DATA_;
    }
    ULONG pt_len = input_len - hdr - 16;
    *result = pt_len;
    if (!output) {
      return STATUS_SUCCESS;
    }
    if (output_len < pt_len) {
      return NTE_BUFFER_TOO_SMALL_;
    }

    UCHAR nonce[12];
    if (k->IsTls13) {
      ssl_build_nonce(k, seq_num, nonce);
    }
    else {
      memcpy(nonce, k->Iv, 4);
      memcpy(nonce + 4, input, 8);
    }

    UCHAR aad[13];
    for (ULONG i = 0; i < 8; i++) {
      aad[i] = (UCHAR)(seq_num >> (56u - i * 8u));
    }
    aad[8] = 23;
    aad[9] = (UCHAR)((k->Protocol >> 8) & 0xFFu);
    aad[10] = (UCHAR)(k->Protocol & 0xFFu);
    aad[11] = (UCHAR)((pt_len >> 8) & 0xFFu);
    aad[12] = (UCHAR)(pt_len & 0xFFu);

    MimeGcm gcm;
    UCHAR tag[16];
    mime_gcm_init(&gcm, &k->Aes, nonce, 12);
    mime_gcm_aad(&gcm, aad, sizeof(aad));
    if (pt_len) {
      mime_gcm_decrypt(&gcm, &k->Aes, input + hdr, output, pt_len);
    }
    mime_gcm_tag(&gcm, &k->Aes, tag, 16);
    if (!mime_ct_equal(tag, input + hdr + pt_len, 16)) {
      return STATUS_AUTH_TAG_MISMATCH_;
    }
    return STATUS_SUCCESS;
  }

  if (input_len < 32 || (input_len & 15u)) {
    return NTE_BAD_DATA_;
  }
  ULONG ct_len = input_len - 16;
  UCHAR iv[16];
  memcpy(iv, input, 16);
  if (!output) {
    *result = ct_len;
    return STATUS_SUCCESS;
  }
  if (output_len < ct_len) {
    *result = ct_len;
    return NTE_BUFFER_TOO_SMALL_;
  }
  mime_cbc_decrypt(&mime_cipher_aes, &k->Aes, iv, input + 16, output, ct_len);
  UCHAR pad = output[ct_len - 1];
  ULONG mac_len = k->MacKeyLen ? k->MacKeyLen : 32;
  if ((ULONG)pad + 1u + mac_len > ct_len) {
    return NTE_BAD_DATA_;
  }
  *result = ct_len - pad - 1u - mac_len;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslExportKey(
  HANDLE provider,
  HANDLE key_handle,
  PCWSTR blob_type,
  PUCHAR output,
  ULONG output_len,
  PULONG result,
  ULONG flags
)
{
  (void)blob_type;
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_KEY *k = ssl_key_of(key_handle);
  if (!k) {
    return NTE_INVALID_HANDLE_;
  }
  if (!result) {
    return STATUS_INVALID_PARAMETER;
  }
  *result = sizeof(CNG_SSL_KEY_BLOB);
  if (!output) {
    return STATUS_SUCCESS;
  }
  if (output_len < sizeof(CNG_SSL_KEY_BLOB)) {
    return NTE_BUFFER_TOO_SMALL_;
  }

  CNG_SSL_KEY_BLOB blob = {};
  blob.Magic = CNG_SSL_BLOB_MAGIC;
  blob.Protocol = k->Protocol;
  blob.CipherSuite = k->CipherSuite;
  blob.KeyLen = k->KeyLen;
  blob.IvLen = k->IvLen;
  blob.MacKeyLen = k->MacKeyLen;
  blob.IsAead = k->IsAead;
  blob.IsTls13 = k->IsTls13;
  memcpy(blob.Key, k->Key, sizeof(blob.Key));
  memcpy(blob.Iv, k->Iv, sizeof(blob.Iv));
  memcpy(blob.MacKey, k->MacKey, sizeof(blob.MacKey));
  memcpy(output, &blob, sizeof(blob));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslImportKey(
  HANDLE provider,
  PHANDLE key_out,
  PCWSTR blob_type,
  PUCHAR input,
  ULONG input_len,
  ULONG flags
)
{
  (void)blob_type;
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  if (!key_out || !input || input_len < sizeof(CNG_SSL_KEY_BLOB)) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_SSL_KEY_BLOB blob;
  memcpy(&blob, input, sizeof(blob));
  if (blob.Magic != CNG_SSL_BLOB_MAGIC) {
    return NTE_BAD_DATA_;
  }

  CNG_SSL_KEY *k = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*k), CNG_SSL_TAG
  );
  if (!k) {
    return STATUS_NO_MEMORY;
  }
  memset(k, 0, sizeof(*k));
  k->Size = sizeof(*k);
  k->Magic = CNG_SSL_KEY_MAGIC;
  k->Protocol = blob.Protocol;
  k->CipherSuite = blob.CipherSuite;
  k->KeyLen = blob.KeyLen ? blob.KeyLen : 16;
  k->IvLen = blob.IvLen;
  k->MacKeyLen = blob.MacKeyLen;
  k->IsAead = blob.IsAead;
  k->IsTls13 = blob.IsTls13;
  memcpy(k->Key, blob.Key, sizeof(k->Key));
  memcpy(k->Iv, blob.Iv, sizeof(k->Iv));
  memcpy(k->MacKey, blob.MacKey, sizeof(k->MacKey));
  mime_aes_init(&k->Aes, k->Key, k->KeyLen);
  *key_out = (HANDLE)k;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslExpandWriteKey(
  HANDLE provider,
  HANDLE master_key,
  PUCHAR key_block,
  ULONG key_block_len,
  PHANDLE write_key_out,
  ULONG flags
)
{
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_KEY *mk = ssl_key_of(master_key);
  if (!mk || !write_key_out) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_SSL_KEY *wk = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*wk), CNG_SSL_TAG
  );
  if (!wk) {
    return STATUS_NO_MEMORY;
  }
  *wk = *mk;

  UCHAR derived[64];
  mime_tls_prf(
    &mime_sha256,
    mk->Key,
    mk->KeyLen ? mk->KeyLen : 32,
    "key expansion",
    13,
    key_block,
    key_block_len,
    derived,
    sizeof(derived)
  );
  wk->KeyLen = mk->KeyLen ? mk->KeyLen : 16;
  memcpy(wk->Key, derived, wk->KeyLen);
  memcpy(wk->Iv, derived + wk->KeyLen, 12);
  mime_aes_init(&wk->Aes, wk->Key, wk->KeyLen);
  mime_wipe(derived, sizeof(derived));
  *write_key_out = (HANDLE)wk;
  return STATUS_SUCCESS;
}

static void tls13_hkdf_expand_label(
  const MimeHashAlg *ha,
  const UCHAR *secret,
  ULONG secret_len,
  const CHAR *label,
  ULONG label_len,
  UCHAR *out,
  ULONG out_len
)
{
  UCHAR info[64];
  ULONG pos = 0;
  info[pos++] = (UCHAR)((out_len >> 8) & 0xFFu);
  info[pos++] = (UCHAR)(out_len & 0xFFu);
  info[pos++] = (UCHAR)(6u + label_len);
  memcpy(info + pos, "tls13 ", 6);
  pos += 6;
  memcpy(info + pos, label, label_len);
  pos += label_len;
  info[pos++] = 0;
  mime_hkdf_expand(ha, secret, secret_len, info, pos, out, out_len);
}

NTSTATUS NTAPI SslExpandNextGenTrafficKey(
  HANDLE provider,
  HANDLE traffic_secret,
  PUCHAR params,
  ULONG params_len,
  PHANDLE traffic_key_out,
  ULONG flags
)
{
  (void)params;
  (void)params_len;
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_KEY *ts = ssl_key_of(traffic_secret);
  if (!ts || !traffic_key_out) {
    return STATUS_INVALID_PARAMETER;
  }

  CNG_SSL_KEY *tk = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*tk), CNG_SSL_TAG
  );
  if (!tk) {
    return STATUS_NO_MEMORY;
  }
  *tk = *ts;
  tk->IsAead = 1;
  tk->IsTls13 = 1;
  ULONG klen = ts->KeyLen ? ts->KeyLen : 16;
  const MimeHashAlg *ha = (klen == 32) ? &mime_sha384 : &mime_sha256;
  tls13_hkdf_expand_label(ha, ts->Key, ts->KeyLen, "key", 3, tk->Key, klen);
  tls13_hkdf_expand_label(ha, ts->Key, ts->KeyLen, "iv", 2, tk->Iv, 12);
  tk->KeyLen = klen;
  tk->IvLen = 12;
  mime_aes_init(&tk->Aes, tk->Key, tk->KeyLen);
  *traffic_key_out = (HANDLE)tk;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SslExportKeyingMaterial(
  HANDLE provider,
  HANDLE master_key,
  PCHAR label,
  ULONG label_len,
  PUCHAR context,
  ULONG context_len,
  PUCHAR output,
  ULONG output_len,
  ULONG flags
)
{
  (void)flags;
  if (!ssl_prov_of(provider)) {
    return NTE_INVALID_HANDLE_;
  }
  CNG_SSL_KEY *mk = ssl_key_of(master_key);
  if (!mk || !output || !output_len) {
    return STATUS_INVALID_PARAMETER;
  }
  mime_tls_prf(
    &mime_sha256,
    mk->Key,
    mk->KeyLen ? mk->KeyLen : 32,
    label,
    label_len,
    context,
    context_len,
    output,
    output_len
  );
  return STATUS_SUCCESS;
}

typedef struct _BCRYPT_ALGORITHM_IDENTIFIER_K {
  PWSTR pszName;
  ULONG dwClass;
  ULONG dwFlags;
} BCRYPT_ALGORITHM_IDENTIFIER_K;

typedef struct _BCRYPT_PROVIDER_NAME_K {
  PWSTR pszProviderName;
} BCRYPT_PROVIDER_NAME_K;

static volatile LONG g_cng_module_refs = 0;
static volatile ULONG g_cng_reseed_count = 0;

NTSTATUS NTAPI BCryptEnumAlgorithms(
  ULONG alg_ops,
  ULONG *alg_count_out,
  BCRYPT_ALGORITHM_IDENTIFIER_K **alg_list_out,
  ULONG flags
)
{
  (void)alg_ops;
  (void)flags;
  if (!alg_count_out || !alg_list_out) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG n = (ULONG)RTL_NUMBER_OF(g_algorithms);
  SIZE_T total = (SIZE_T)n * sizeof(BCRYPT_ALGORITHM_IDENTIFIER_K);
  BCRYPT_ALGORITHM_IDENTIFIER_K *list = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, total, CNG_PROV_TAG
  );
  if (!list) {
    return STATUS_NO_MEMORY;
  }
  for (ULONG i = 0; i < n; i++) {
    list[i].pszName = (PWSTR)g_algorithms[i].Name;
    list[i].dwClass = (ULONG)g_algorithms[i].Kind;
    list[i].dwFlags = 0;
  }
  *alg_count_out = n;
  *alg_list_out = list;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptEnumProviders(
  PCWSTR alg_id,
  ULONG *impl_count_out,
  BCRYPT_PROVIDER_NAME_K **impl_list_out,
  ULONG flags
)
{
  (void)flags;
  if (!alg_id || !impl_count_out || !impl_list_out) {
    return STATUS_INVALID_PARAMETER;
  }
  static const WCHAR ms_prim[] = L"Microsoft Primitive Provider";
  BCRYPT_PROVIDER_NAME_K *list = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*list), CNG_PROV_TAG
  );
  if (!list) {
    return STATUS_NO_MEMORY;
  }
  list[0].pszProviderName = (PWSTR)ms_prim;
  *impl_count_out = 1;
  *impl_list_out = list;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptRegisterConfigChangeNotify(PKEVENT *event_out)
{
  if (!event_out) {
    return STATUS_INVALID_PARAMETER;
  }
  PKEVENT ev = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ev), CNG_PROV_TAG);
  if (!ev) {
    return STATUS_NO_MEMORY;
  }
  KeInitializeEvent(ev, NotificationEvent, FALSE);
  *event_out = ev;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BCryptUnregisterConfigChangeNotify(PKEVENT event_handle)
{
  if (!event_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  ExFreePool(event_handle);
  return STATUS_SUCCESS;
}

void NTAPI EntropyPoolTriggerReseedForIum(void)
{
  cng_ext_ensure_init();
  UCHAR fresh[32];
  MimeRandomBytes(fresh, sizeof(fresh));
  KIRQL irql;
  KeAcquireSpinLock(&g_cng_ext_lock, &irql);
  for (ULONG i = 0; i < sizeof(g_entropy_pool); i++) {
    g_entropy_pool[i] ^= fresh[i];
  }
  KeReleaseSpinLock(&g_cng_ext_lock, irql);
  __atomic_add_fetch(&g_cng_reseed_count, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
  (void)registry;
  cng_ext_ensure_init();
  init_pseudo_map();
  __atomic_add_fetch(&g_cng_module_refs, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
  if (__atomic_load_n(&g_cng_module_refs, __ATOMIC_ACQUIRE) > 0) {
    __atomic_sub_fetch(&g_cng_module_refs, 1, __ATOMIC_ACQ_REL);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver;
  return DllInitialize(registry);
}
