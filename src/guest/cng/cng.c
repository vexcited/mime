#include <mime/ddk.h>
#include "rtl.h"
#include <crypto/crypto.h>

#define STATUS_INVALID_SIGNATURE_ ((NTSTATUS)0xC000A000L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_INVALID_BUFFER_SIZE_ ((NTSTATUS)0xC0000206L)

#define BCRYPT_ALG_HANDLE_HMAC_FLAG 0x8
#define BCRYPT_HASH_REUSABLE_FLAG 0x20
#define BCRYPT_PROV_DISPATCH 0x1
#define BCRYPT_PAD_PKCS1 0x2
#define BCRYPT_PAD_PSS 0x8
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x2
#define BCRYPT_RSAPUBLIC_MAGIC 0x31415352
#define BCRYPT_RSAPRIVATE_MAGIC 0x32415352
#define BCRYPT_RSAFULLPRIVATE_MAGIC 0x33415352

typedef enum { ALG_HASH, ALG_RSA, ALG_ECDSA, ALG_RNG } ALG_KIND;

typedef struct ALG_INFO {
    const WCHAR *Name;
    ALG_KIND Kind;
    const MimeHashAlg *Hash;
    const MimeEcCurve *const *Curve;
    /* the object lengths windows gives, of a hash and of its hmac. */
    ULONG ObjectLength, HmacObjectLength;
} ALG_INFO;

static const MimeEcCurve *const g_p256 = &mime_p256, *const g_p384 = &mime_p384, *const g_p521 = &mime_p521;

static const ALG_INFO g_algorithms[] = {
    {L"MD5", ALG_HASH, &mime_md5, nullptr, 240, 304},
    {L"SHA1", ALG_HASH, &mime_sha1, nullptr, 256, 352},
    {L"SHA256", ALG_HASH, &mime_sha256, nullptr, 256, 352},
    {L"SHA384", ALG_HASH, &mime_sha384, nullptr, 352, 512},
    {L"SHA512", ALG_HASH, &mime_sha512, nullptr, 352, 512},
    {L"RSA", ALG_RSA},
    {L"RSA_SIGN", ALG_RSA},
    {L"ECDSA_P256", ALG_ECDSA, nullptr, &g_p256},
    {L"ECDSA_P384", ALG_ECDSA, nullptr, &g_p384},
    {L"ECDSA_P521", ALG_ECDSA, nullptr, &g_p521},
    {L"ECDSA", ALG_ECDSA},
    {L"RNG", ALG_RNG},
};

#define ALG_MAGIC 0x484C4741  /* "AGLH" */
#define HASH_MAGIC 0x48534148 /* "HASH" */
#define KEY_MAGIC 0x5059454B  /* "KEYP" */

typedef struct ALG {
    ULONG Magic;
    const ALG_INFO *Info;
    BOOLEAN Hmac, Reusable;
} ALG;

typedef struct HASH {
    ULONG Magic;
    const ALG *Alg;
    BOOLEAN Reusable;
    MimeHashCtx Ctx;
    MimeHmac *Hmac;
} HASH;

typedef struct KEY {
    ULONG Magic;
    const ALG *Alg;
    MimeRsa *Rsa;
    MimeEcKey Ec;
} KEY;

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
static ALG g_pseudo[16];

static const ALG *pseudo_handle(ULONG_PTR value)
{
    if (value >= 0x1000 || (value & 0xF) != 1)
        return nullptr;
    static const struct {
        ULONG_PTR Value;
        const WCHAR *Name;
        BOOLEAN Hmac;
    } table[] = {{0x21, L"MD5"},          {0x31, L"SHA1"},         {0x41, L"SHA256"},        {0x51, L"SHA384"},
                 {0x61, L"SHA512"},       {0x81, L"RNG"},          {0x91, L"MD5", TRUE},     {0xa1, L"SHA1", TRUE},
                 {0xb1, L"SHA256", TRUE}, {0xc1, L"SHA384", TRUE}, {0xd1, L"SHA512", TRUE}};
    for (ULONG i = 0; i < RTL_NUMBER_OF(table); i++) {
        if (table[i].Value != value)
            continue;
        ALG *a = &g_pseudo[i];
        if (!a->Info) {
            for (ULONG j = 0; j < RTL_NUMBER_OF(g_algorithms); j++)
                if (!wcscmp(g_algorithms[j].Name, table[i].Name))
                    a->Info = &g_algorithms[j];
            a->Hmac = table[i].Hmac;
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

static KEY *key_of(PVOID handle)
{
    KEY *k = handle;
    return k && k->Magic == KEY_MAGIC ? k : nullptr;
}

NTSTATUS NTAPI BCryptOpenAlgorithmProvider(PVOID *handle, PCWSTR id, PCWSTR implementation, ULONG flags)
{
    if (!handle || !id || (flags & ~(BCRYPT_ALG_HANDLE_HMAC_FLAG | BCRYPT_HASH_REUSABLE_FLAG | BCRYPT_PROV_DISPATCH)))
        return STATUS_INVALID_PARAMETER;
    if (implementation && _wcsicmp(implementation, L"Microsoft Primitive Provider"))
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

static ULONG key_bits(const KEY *k)
{
    return k->Rsa ? k->Rsa->bits : k->Ec.curve ? mime_ec_bits(k->Ec.curve) : 0;
}

NTSTATUS NTAPI BCryptGetProperty(PVOID object, PCWSTR property, PUCHAR out, ULONG size, PULONG result, ULONG flags)
{
    (void)flags;
    if (!property || !result)
        return STATUS_INVALID_PARAMETER;
    const ALG *a = alg_of(object);
    HASH *h = a ? nullptr : hash_of(object);
    KEY *k = a || h ? nullptr : key_of(object);
    if (h)
        a = h->Alg;
    if (k) {
        if (!_wcsicmp(property, L"KeyLength") || !_wcsicmp(property, L"KeyStrength"))
            return put_ulong(key_bits(k), out, size, result);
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
            return put_ulong(a->Hmac ? info->HmacObjectLength : info->ObjectLength, out, size, result);
    }
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI BCryptSetProperty(PVOID object, PCWSTR property, PUCHAR in, ULONG size, ULONG flags)
{
    (void)in;
    (void)size;
    (void)flags;
    if (!property)
        return STATUS_INVALID_PARAMETER;
    return alg_of(object) || hash_of(object) || key_of(object) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_HANDLE;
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
    mime_wipe(k, sizeof(*k));
    ExFreePool(k);
    return STATUS_SUCCESS;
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
 * BCryptExportKey of cng 26300 for the keys this module holds, public ones. a key to wrap with must be a
 * symmetric key, which there is none of here, and the blobs of the old providers are refused as windows does.
 */
NTSTATUS NTAPI BCryptExportKey(PVOID handle, PVOID export_key, PCWSTR type, PUCHAR output, ULONG size, PULONG result,
                               ULONG flags)
{
    static const WCHAR *const capi[] = {L"CAPIPUBLICBLOB",     L"CAPIPRIVATEBLOB",      L"CAPIDSAPUBLICBLOB",
                                        L"CAPIDSAPRIVATEBLOB", L"V2CAPIDSAPUBLICBLOB",  L"V2CAPIDSAPRIVATEBLOB",
                                        L"CAPIDHPUBLICBLOB",   L"CAPIDHPRIVATEBLOB"};
    if (!result || !type)
        return STATUS_INVALID_PARAMETER;
    KEY *k = key_of(handle);
    if (!k || export_key)
        return STATUS_INVALID_HANDLE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(capi); i++)
        if (!wcscmp(type, capi[i]))
            return STATUS_NOT_SUPPORTED;
    if (flags)
        return STATUS_INVALID_PARAMETER;
    return k->Rsa ? export_rsa(k, type, output, size, result) : export_ecc(k, type, output, size, result);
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
