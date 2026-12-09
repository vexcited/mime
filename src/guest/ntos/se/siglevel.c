#include "ntos.h"
#include <crypto/crypto.h>

#define SIGNING_FLAG_CACHE 0x4
#define CACHE_FLAGS 0x8002
#define LEVEL_UNSIGNED_CACHED 2
#define LEVEL_AUTHENTICODE 4
#define LEVEL_MICROSOFT 8
#define LEVEL_WINDOWS 12
#define CALG_MD5_ 0x8003
#define CALG_SHA1_ 0x8004
#define CALG_SHA_256_ 0x800c
#define CALG_SHA_384_ 0x800d
#define CALG_SHA_512_ 0x800e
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
    BOOLEAN AttributesWritable; /* measured: an unsigned file cached through such a handle is told with flag 0x4000. */
    UCHAR Thumbprint[32];
    BOOLEAN HasThumbprint;
} SIGNING_ENTRY;

static SIGNING_ENTRY *g_entries;
static KSPIN_LOCK g_lock;

void *mime_crypto_alloc(size_t size)
{
    void *p = ExAllocatePool2(POOL_FLAG_PAGED, size ? size : 1, 'giSM');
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
static const UCHAR OID_MESSAGE_DIGEST[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x04};
static const UCHAR OID_NESTED_SIGNATURE[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x04, 0x01};
static const UCHAR OID_RFC3161_COUNTERSIGN[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x03, 0x03, 0x01};
static const UCHAR OID_COMMON_NAME[] = {0x55, 0x04, 0x03};
static const UCHAR OID_EKU[] = {0x55, 0x1d, 0x25};
static const UCHAR OID_WINDOWS_COMPONENT[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x0a, 0x03, 0x06};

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
    if (oid_is(&oid, OID_SHA256, sizeof(OID_SHA256)) || oid_is(&oid, OID_RSA_SHA256, sizeof(OID_RSA_SHA256)))
        return &mime_sha256;
    if (oid_is(&oid, OID_SHA384, sizeof(OID_SHA384)) || oid_is(&oid, OID_RSA_SHA384, sizeof(OID_RSA_SHA384)))
        return &mime_sha384;
    if (oid_is(&oid, OID_SHA512, sizeof(OID_SHA512)) || oid_is(&oid, OID_RSA_SHA512, sizeof(OID_RSA_SHA512)))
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

/* a pkcs #1 v1.5 signature by a key over data. */
static BOOLEAN verify(const TLV *key_info, const TLV *algorithm, const UCHAR *data, SIZE_T size, const UCHAR *signature,
                      SIZE_T signature_size, const MimeHashAlg *alg)
{
    if (!alg)
        alg = hash_of(algorithm);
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

/* the roots of microsoft, by the sha-1 names their stores keep them under, with Windows 26300 ci.dll RootTable flags/policy. */
static const struct {
    PCWSTR Thumb;
    ULONG Flags;
    ULONG RootPolicy;
} g_microsoft_roots[] = {
    {L"8F43288AD272F3103B6FB1428485EA3014C0BCFE", 0x00000080, 7}, /* microsoft root certificate authority 2011. */
    {L"3B1EFD3A66EA28B16697394703A72CA340A05BD5", 0x00000802, 6}, /* microsoft root certificate authority 2010. */
    {L"CDD4EEAE6000AC7F40C3802C171E30148030C072", 0x00000002, 5}, /* microsoft root certificate authority. */
    {L"A43489159A520F0D93D032CCAF37E7FE20A8B419", 0x00000002, 4}, /* microsoft root authority. */
    {L"7F88CD7223F3C813818C994614A89C99FA3B5247", 0x00000002, 3}, /* microsoft authenticode(tm) root authority. */
    {L"8FBE4D070EF8AB1BCCAF2A9D5CCAE7282A2C66B3", 0x00000008, 8}, /* microsoft code verification root. */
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

/* the level of the root that issued the top of a chain: microsoft, another root of the machine, or none. */
static UCHAR root_level_ex(const CERT *top, PUCHAR *root_spki, PULONG root_spki_size, PULONG out_flags,
                           PULONG out_root_policy)
{
    if (root_spki)
        *root_spki = nullptr;
    if (root_spki_size)
        *root_spki_size = 0;
    if (out_flags)
        *out_flags = 0x10; /* non-Microsoft Authenticode root (MinCryptVerifyCertificateWithPolicy2). */
    if (out_root_policy)
        *out_root_policy = 1; /* MINCRYPT_KNOWN_ROOT_NONE */
    static const PCWSTR stores[] = {L"ROOT", L"AuthRoot"};
    UCHAR level = 0;
    UCHAR *blob = ExAllocatePool2(POOL_FLAG_PAGED, 16384, 'giSM');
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
            level = LEVEL_AUTHENTICODE;
            for (ULONG m = 0; m < RTL_NUMBER_OF(g_microsoft_roots); m++) {
                if (!_wcsicmp(thumb, g_microsoft_roots[m].Thumb)) {
                    level = LEVEL_MICROSOFT;
                    if (out_flags)
                        *out_flags = g_microsoft_roots[m].Flags;
                    if (out_root_policy)
                        *out_root_policy = g_microsoft_roots[m].RootPolicy;
                }
            }
            if (root_spki && root_spki_size && root.KeyInfo.Total > 0) {
                PUCHAR copy = ExAllocatePool2(POOL_FLAG_PAGED, root.KeyInfo.Total, 'giSM');
                if (copy) {
                    memcpy(copy, root.KeyInfo.Start, root.KeyInfo.Total);
                    *root_spki = copy;
                    *root_spki_size = (ULONG)root.KeyInfo.Total;
                }
            }
        }
        ZwClose(key);
    }
    ExFreePool(blob);
    return level;
}

static UCHAR root_level(const CERT *top)
{
    return root_level_ex(top, nullptr, nullptr, nullptr, nullptr);
}

/*
 * walks a certificate chain upward from leaf through embedded issuers, stopping as soon as the current
 * certificate is directly signed by a trusted root in ROOT/AuthRoot. this matches Windows MinCrypt /
 * CryptoAPI cross-signed chain resolution (for example a DigiCert Trusted Root G4 intermediate accompanied
 * by a cross-signed G4 certificate issued by an older root not in AuthRoot).
 */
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
        if (level) {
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

typedef struct IMAGE {
    HANDLE File;
    LONG64 Size;
    ULONG ChecksumAt, DirectoryAt, SignatureAt, SignatureSize;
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

/* the authenticode hash: the file but its checksum, its certificate entry and the table itself. */
static BOOLEAN image_hash(const IMAGE *m, const MimeHashAlg *alg, UCHAR *out)
{
    UCHAR *buffer = ExAllocatePool2(POOL_FLAG_PAGED, CHUNK, 'giSM');
    MimeHashCtx *ctx = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(MimeHashCtx), 'giSM');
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
                alg->update(ctx, buffer, n);
            at += n;
        }
    }
    if (ok)
        alg->final(ctx, out);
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
    UCHAR *table = ExAllocatePool2(POOL_FLAG_PAGED, m->SignatureSize, 'giSM');
    CERT *certs = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'giSM');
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
    UCHAR *set = ExAllocatePool2(POOL_FLAG_PAGED, attributes.Total, 'giSM');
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
    if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_COMPONENT, sizeof(OID_WINDOWS_COMPONENT)))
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
 * measured on windows 11 26300: a level is set only for the files given, with flag 4 whatever else is set; without it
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
    SIGNING_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), 'giSM');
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

/*
 * PolicyInfo / CertChainInfoHeader / CertChainMember layouts verified against Windows 11 26300 ci.dll
 * (I_MincryptAddChainInfo, MincryptFreePolicyInfo, MinCryptVerifyCertificateWithPolicy2, I_MinCryptGetCommonName).
 */
typedef struct CI_BLOB_ {
    ULONG Length;
    ULONG Pad;
    PUCHAR Data;
} CI_BLOB_;
MIME_STATIC_ASSERT(sizeof(CI_BLOB_) == 16, "CI_BLOB");

typedef struct CI_STRING_ {
    const UCHAR *Pointer;
    USHORT Length;
    UCHAR Tag;
    UCHAR Pad[5];
} CI_STRING_;
MIME_STATIC_ASSERT(sizeof(CI_STRING_) == 16, "CI_STRING");

typedef struct CI_CHAIN_MEMBER_ {
    ULONG DigestId;
    ULONG DigestSize;
    UCHAR DigestBuffer[64];
    CI_STRING_ SubjectName;
    CI_STRING_ IssuerName;
    CI_BLOB_ Certificate;
} CI_CHAIN_MEMBER_;
MIME_STATIC_ASSERT(sizeof(CI_CHAIN_MEMBER_) == 120, "CI_CHAIN_MEMBER");

typedef struct CI_CHAIN_INFO_HEADER_ {
    ULONG BufferSize;
    ULONG Pad04;
    CI_BLOB_ *PtrToPublicKeys;
    ULONG NumberOfPublicKeys;
    ULONG Pad14;
    CI_BLOB_ *PtrToEKUs;
    ULONG NumberOfEKUs;
    ULONG Pad24;
    CI_CHAIN_MEMBER_ *PtrToCertChainMembers;
    ULONG NumberOfCertChainMembers;
    ULONG RootPolicy;
    CI_BLOB_ SignerPolicy;
    UCHAR Reserved[32];
} CI_CHAIN_INFO_HEADER_;
MIME_STATIC_ASSERT(sizeof(CI_CHAIN_INFO_HEADER_) == 104, "CI_CHAIN_INFO_HEADER");

typedef struct CI_POLICY_INFO_ {
    ULONG StructSize;
    NTSTATUS VerificationStatus;
    ULONG Flags;
    ULONG Pad0C;
    CI_CHAIN_INFO_HEADER_ *CertChainInfo;
    LARGE_INTEGER RevocationTime;
    LARGE_INTEGER NotBeforeTime;
    LARGE_INTEGER NotAfterTime;
} CI_POLICY_INFO_;
MIME_STATIC_ASSERT(sizeof(CI_POLICY_INFO_) == 48, "CI_POLICY_INFO");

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
    SIGNING_ENTRY *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy), 'giSM');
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

static NTSTATUS build_policy_info(CERT *chain[], ULONG chain_count, const UCHAR *root_spki, ULONG root_spki_size,
                                  ULONG pi_flags, ULONG root_policy, PVOID policy_out)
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

static BOOLEAN verify_rfc3161_timestamp(const TLV *uattrs, const TLV *outer_sig, PVOID tsa_policy_out,
                                        PLARGE_INTEGER signing_time)
{
    DER ua = der_of(uattrs);
    TLV attr;
    while (der_take(&ua, 0x30, &attr)) {
        DER ad = der_of(&attr);
        TLV aoid, aset;
        if (!der_take(&ad, 0x06, &aoid) || !oid_is(&aoid, OID_RFC3161_COUNTERSIGN, sizeof(OID_RFC3161_COUNTERSIGN)) ||
            !der_take(&ad, 0x31, &aset))
            continue;
        DER sv = der_of(&aset);
        TLV ci, coid, cexp, sd, ver, algs, cont, t, certs_t = {}, signers_t = {};
        if (!der_take(&sv, 0x30, &ci))
            continue;
        DER cid = der_of(&ci);
        if (!der_take(&cid, 0x06, &coid) || !der_take(&cid, 0xa0, &cexp))
            continue;
        DER sdd = der_of(&cexp);
        if (!der_take(&sdd, 0x30, &sd))
            continue;
        sdd = der_of(&sd);
        if (!der_take(&sdd, 0x02, &ver) || !der_take(&sdd, 0x31, &algs) || !der_take(&sdd, 0x30, &cont))
            continue;
        while (der_next(&sdd, &t)) {
            if (t.Tag == 0xa0)
                certs_t = t;
            else if (t.Tag == 0x31)
                signers_t = t;
        }
        if (!certs_t.Start || signers_t.Tag != 0x31)
            continue;

        /* encapContentInfo: OID + [0] EXPLICIT OCTET STRING containing TSTInfo. */
        DER ec = der_of(&cont);
        TLV ec_oid, ec_exp, ec_oct;
        if (!der_take(&ec, 0x06, &ec_oid) || !der_take(&ec, 0xa0, &ec_exp))
            continue;
        ec = der_of(&ec_exp);
        if (!der_take(&ec, 0x04, &ec_oct))
            continue;
        DER tst_d = der_of(&ec_oct);
        TLV tst, tst_ver, tst_pol, mi, mi_alg, mi_hash, tst_ser, gen_time;
        if (!der_take(&tst_d, 0x30, &tst))
            continue;
        tst_d = der_of(&tst);
        if (!der_take(&tst_d, 0x02, &tst_ver) || !der_take(&tst_d, 0x06, &tst_pol) || !der_take(&tst_d, 0x30, &mi) ||
            !der_take(&tst_d, 0x02, &tst_ser) || !der_next(&tst_d, &gen_time))
            continue;
        DER mi_d = der_of(&mi);
        if (!der_take(&mi_d, 0x30, &mi_alg) || !der_take(&mi_d, 0x04, &mi_hash))
            continue;
        const MimeHashAlg *malg = hash_of(&mi_alg);
        UCHAR sig_digest[MIME_HASH_MAX_DIGEST];
        if (!malg || mi_hash.Length != malg->digest_size)
            continue;
        mime_hash(malg, outer_sig->Content, outer_sig->Length, sig_digest);
        if (memcmp(sig_digest, mi_hash.Content, mi_hash.Length))
            continue;

        CERT *tcerts = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'giSM');
        if (!tcerts)
            continue;
        ULONG tcount = 0;
        DER cl = der_of(&certs_t);
        while (tcount < 16 && der_next(&cl, &t))
            if (t.Tag == 0x30 && cert_parse(t.Start, t.Total, &tcerts[tcount]))
                tcount++;

        DER si_d = der_of(&signers_t);
        TLV si, siv, is_t, salg, sattrs, ealg, tsig;
        BOOLEAN ok = FALSE;
        PUCHAR tspki = nullptr;
        ULONG tspki_sz = 0;
        if (der_take(&si_d, 0x30, &si)) {
            si_d = der_of(&si);
            if (der_take(&si_d, 0x02, &siv) && der_take(&si_d, 0x30, &is_t) && der_take(&si_d, 0x30, &salg) &&
                der_take(&si_d, 0xa0, &sattrs) && der_take(&si_d, 0x30, &ealg) && der_take(&si_d, 0x04, &tsig)) {
                DER isd = der_of(&is_t);
                TLV iss, ser;
                CERT *tleaf = nullptr;
                const MimeHashAlg *salgo = hash_of(&salg);
                if (salgo && der_take(&isd, 0x30, &iss) && der_take(&isd, 0x02, &ser)) {
                    for (ULONG i = 0; i < tcount && !tleaf; i++)
                        if (same(&tcerts[i].Issuer, &iss) && same(&tcerts[i].Serial, &ser))
                            tleaf = &tcerts[i];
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
                        m = der_take(&avd, 0x04, &aval2) && aval2.Length == salgo->digest_size &&
                            !memcmp(aval2.Content, chash, aval2.Length);
                    }
                    if (m) {
                        UCHAR *sbuf = ExAllocatePool2(POOL_FLAG_PAGED, sattrs.Total, 'giSM');
                        if (sbuf) {
                            memcpy(sbuf, sattrs.Start, sattrs.Total);
                            sbuf[0] = 0x31;
                            BOOLEAN v = verify(&tleaf->KeyInfo, &ealg, sbuf, sattrs.Total, tsig.Content, tsig.Length,
                                               salgo);
                            ExFreePool(sbuf);
                            if (v) {
                                CERT *tchain[16];
                                ULONG tcc = 0, tflags = 0, trpol = 1;
                                if (build_trusted_chain(tcerts, tcount, tleaf, tchain, 16, &tcc, &tspki, &tspki_sz,
                                                        &tflags, &trpol)) {
                                    LARGE_INTEGER st_time = {};
                                    if (parse_x509_time(&gen_time, &st_time)) {
                                        if (signing_time)
                                            *signing_time = st_time;
                                        if (!tsa_policy_out ||
                                            NT_SUCCESS(build_policy_info(tchain, tcc, tspki, tspki_sz, tflags, trpol,
                                                                         tsa_policy_out)))
                                            ok = TRUE;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        if (tspki)
            ExFreePool(tspki);
        ExFreePool(tcerts);
        if (ok)
            return TRUE;
    }
    return FALSE;
}

/*
 * verifies a WIN_CERTIFICATE (PKCS#7 Authenticode SignedData) against either an expected file hash (CiCheckSignedFile)
 * or an opened PE IMAGE (CiValidateFileObject). populates signer PolicyInfo, RFC 3161 TSA PolicyInfo, SigningTime,
 * and file digest outputs matching Windows 11 26300 ci.dll.
 */
/*
 * verifies one DER PKCS#7 ContentInfo (Authenticode SignedData) against either an expected file hash or an opened PE
 * IMAGE. when allow_nested is TRUE and the outer signature fails or does not meet requested_level, also tries any
 * szOID_NESTED_SIGNATURE (1.3.6.1.4.1.311.2.4.1) nested signatures (such as WHQL / attestation dual-signatures).
 */
static NTSTATUS verify_authenticode_pkcs7(const UCHAR *der_bytes, ULONG der_size, const UCHAR *expected_hash,
                                          ULONG expected_hash_size, ULONG expected_alg, const IMAGE *image,
                                          UCHAR requested_level, BOOLEAN allow_nested, PVOID signer_policy_out,
                                          PVOID tsa_policy_out, PLARGE_INTEGER signing_time, PUCHAR out_hash,
                                          PULONG out_hash_size, PULONG out_alg, UCHAR *out_level,
                                          UCHAR out_leaf_thumb[32])
{
    CERT *certs = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'giSM');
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
    UCHAR *set_buf = ExAllocatePool2(POOL_FLAG_PAGED, attributes.Total, 'giSM');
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
    if (!level)
        goto try_nested;
    if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_COMPONENT, sizeof(OID_WINDOWS_COMPONENT)))
        level = LEVEL_WINDOWS;
    if (requested_level && level < requested_level)
        goto try_nested;

    if (out_level)
        *out_level = level;
    if (out_leaf_thumb)
        mime_hash(&mime_sha256, leaf->Tbs.Start, leaf->Tbs.Total, out_leaf_thumb);

    if (signer_policy_out) {
        status = build_policy_info(chain, chain_count, root_spki, root_spki_size, pi_flags, root_policy,
                                   signer_policy_out);
        if (!NT_SUCCESS(status))
            goto done;
    }
    if (tsa_policy_out)
        memset(tsa_policy_out, 0, sizeof(CI_POLICY_INFO_));
    if (signing_time)
        signing_time->QuadPart = 0;
    if (uattrs.Start)
        verify_rfc3161_timestamp(&uattrs, &signature, tsa_policy_out, signing_time);
    if (out_alg)
        *out_alg = calg_of(alg);
    if (out_hash_size) {
        *out_hash_size = (ULONG)alg->digest_size;
        if (out_hash)
            memcpy(out_hash, img_hash, alg->digest_size);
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
                                                        expected_hash_size, expected_alg, image, requested_level, FALSE,
                                                        signer_policy_out, tsa_policy_out, signing_time, out_hash,
                                                        out_hash_size, out_alg, out_level, out_leaf_thumb);
                if (NT_SUCCESS(ns)) {
                    status = STATUS_SUCCESS;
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
                                         UCHAR requested_level, PVOID signer_policy_out, PVOID tsa_policy_out,
                                         PLARGE_INTEGER signing_time, PUCHAR out_hash, PULONG out_hash_size,
                                         PULONG out_alg, UCHAR *out_level, UCHAR out_leaf_thumb[32])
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
                                     requested_level, TRUE, signer_policy_out, tsa_policy_out, signing_time, out_hash,
                                     out_hash_size, out_alg, out_level, out_leaf_thumb);
}

/*
 * verifies a raw DER PKCS#7 SignedData (.cat catalog file) and confirms expected_hash appears as a DER OCTET STRING
 * inside the signed CTL content. populates signer PolicyInfo, RFC 3161 TSA PolicyInfo, and SigningTime.
 */
static NTSTATUS verify_catalog_blob(const UCHAR *der_bytes, ULONG der_size, const UCHAR *expected_hash,
                                    ULONG expected_hash_size, ULONG match_offset, UCHAR requested_level,
                                    PVOID signer_policy_out, PVOID tsa_policy_out, PLARGE_INTEGER signing_time,
                                    UCHAR *out_level, UCHAR out_leaf_thumb[32])
{
    if (!der_bytes || der_size < 16 || !expected_hash || (expected_hash_size != 20 && expected_hash_size != 32))
        return STATUS_NOT_FOUND;

    CERT *certs = ExAllocatePool2(POOL_FLAG_PAGED, 16 * sizeof(CERT), 'giSM');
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

    UCHAR *set_buf = ExAllocatePool2(POOL_FLAG_PAGED, attributes.Total, 'giSM');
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
    if (!level)
        goto done;
    if (level == LEVEL_MICROSOFT && has_usage(leaf, OID_WINDOWS_COMPONENT, sizeof(OID_WINDOWS_COMPONENT)))
        level = LEVEL_WINDOWS;
    if (requested_level && level < requested_level)
        goto done;

    if (out_level)
        *out_level = level;
    if (out_leaf_thumb)
        mime_hash(&mime_sha256, leaf->Tbs.Start, leaf->Tbs.Total, out_leaf_thumb);

    if (signer_policy_out) {
        status = build_policy_info(chain, chain_count, root_spki, root_spki_size, pi_flags, root_policy,
                                   signer_policy_out);
        if (!NT_SUCCESS(status))
            goto done;
    }
    if (tsa_policy_out)
        memset(tsa_policy_out, 0, sizeof(CI_POLICY_INFO_));
    if (signing_time)
        signing_time->QuadPart = 0;
    if (uattrs.Start)
        verify_rfc3161_timestamp(&uattrs, &signature, tsa_policy_out, signing_time);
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
    for (ULONG i = count / 2; i-- > 0;)
        cat_sift(e, i, count);
    for (ULONG i = count; i-- > 1;) {
        CI_CAT_ENTRY_ t = e[0];
        e[0] = e[i];
        e[i] = t;
        cat_sift(e, 0, i);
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

    UCHAR *dir_buf = ExAllocatePool2(POOL_FLAG_PAGED, 65536, 'giSM');
    g_cat_entries = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)CI_CAT_ENTRY_LIMIT * sizeof(CI_CAT_ENTRY_), 'giSM');
    g_cat_names = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)CI_CAT_FILE_LIMIT * sizeof(PWSTR), 'giSM');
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
                PWSTR full = ExAllocatePool2(POOL_FLAG_PAGED, (full_chars + 1) * sizeof(WCHAR), 'giSM');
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
                                file_buf = ExAllocatePool2(POOL_FLAG_PAGED, file_cap, 'giSM');
                            }
                            if (file_buf && NT_SUCCESS(read_at(fh, 0, file_buf, fsz))) {
                                ULONG cat_idx = g_cat_count++;
                                g_cat_names[cat_idx] = full;
                                full = nullptr;
                                for (ULONG i = 0; i + 22 <= fsz && g_cat_entry_count < CI_CAT_ENTRY_LIMIT;) {
                                    if (file_buf[i] == 0x04) {
                                        ULONG dlen = file_buf[i + 1];
                                        if ((dlen == 32 && i + 34 <= fsz) || (dlen == 20 && i + 22 <= fsz)) {
                                            ULONG64 key;
                                            memcpy(&key, file_buf + i + 2, sizeof(key));
                                            g_cat_entries[g_cat_entry_count++] =
                                                (CI_CAT_ENTRY_){key, cat_idx, i};
                                            i += 2 + dlen;
                                            continue;
                                        }
                                    }
                                    i++;
                                }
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

static NTSTATUS lookup_hash_in_catalogs_once(const UCHAR *hash, ULONG hash_size, BOOLEAN reload,
                                             UCHAR requested_level, PVOID signer_policy_out,
                                             PUNICODE_STRING catalog_name_out, PLARGE_INTEGER signing_time,
                                             PVOID tsa_policy_out, UCHAR *out_level, UCHAR out_leaf_thumb[32])
{
    NTSTATUS NTAPI RtlDuplicateUnicodeString(ULONG flags, PCUNICODE_STRING source, PUNICODE_STRING target);
    if (!hash || (hash_size != 20 && hash_size != 32))
        return STATUS_NOT_FOUND;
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
            UCHAR *buf = ExAllocatePool2(POOL_FLAG_PAGED, fsz, 'giSM');
            if (buf) {
                if (NT_SUCCESS(read_at(fh, 0, buf, fsz)) && off + 2 + hash_size <= fsz && buf[off] == 0x04 &&
                    buf[off + 1] == (UCHAR)hash_size && !memcmp(buf + off + 2, hash, hash_size)) {
                    status = verify_catalog_blob(buf, fsz, hash, hash_size, off, requested_level, signer_policy_out,
                                                 tsa_policy_out, signing_time, out_level, out_leaf_thumb);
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
                                        PVOID signer_policy_out, PUNICODE_STRING catalog_name_out,
                                        PLARGE_INTEGER signing_time, PVOID tsa_policy_out, UCHAR *out_level,
                                        UCHAR out_leaf_thumb[32])
{
    return lookup_hash_in_catalogs_once(hash, hash_size, reload, requested_level, signer_policy_out, catalog_name_out,
                                         signing_time, tsa_policy_out, out_level, out_leaf_thumb);
}

NTSTATUS NTAPI SeCiVerifyHashInCatalog(PVOID hash, SIZE_T hash_size, ULONG algorithm, BOOLEAN reload, ULONG flags,
                                       ULONG policy_flags, PVOID signer_policy_out, PUNICODE_STRING catalog_name_out,
                                       PLARGE_INTEGER signing_time, PVOID tsa_policy_out)
{
    (void)algorithm;
    (void)flags;
    (void)policy_flags;
    if (!hash || (hash_size != 20 && hash_size != 32))
        return STATUS_NOT_FOUND;
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE old_mode = thread->PreviousMode;
    thread->PreviousMode = KernelMode;
    NTSTATUS status = lookup_hash_in_catalogs((const UCHAR *)hash, (ULONG)hash_size, reload, 0, signer_policy_out,
                                              catalog_name_out, signing_time, tsa_policy_out, nullptr, nullptr);
    thread->PreviousMode = old_mode;
    return status;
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
                                               (ULONG)hash_size, algorithm, nullptr, 0, signer_policy_out,
                                               tsa_policy_out, signing_time, nullptr, nullptr, nullptr, nullptr,
                                               nullptr);
    thread->PreviousMode = old_mode;
    return status;
}

NTSTATUS NTAPI SeCiValidateFileObject(PFILE_OBJECT file, ULONG policy_flags, UCHAR requested_level,
                                      PVOID signer_policy_out, PVOID tsa_policy_out, PLARGE_INTEGER signing_time,
                                      PUCHAR thumbprint, PULONG thumbprint_size, PULONG thumbprint_algorithm)
{
    (void)policy_flags;
    if (!file)
        return STATUS_INVALID_PARAMETER;
    if (thumbprint_size && *thumbprint_size < 64) {
        *thumbprint_size = 64;
        return STATUS_BUFFER_TOO_SMALL;
    }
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

    IMAGE m = {h, st.Size.QuadPart};
    if (!image_layout(&m)) {
        status = STATUS_INVALID_IMAGE_HASH_;
        goto done;
    }
    UCHAR level = 0;
    if (!m.SignatureSize) {
        /* catalog-signed PE (e.g., wldap32.dll, uxtheme.dll): compute Authenticode hash and verify in CatRoot. */
        UCHAR img_hash[MIME_HASH_MAX_DIGEST];
        const MimeHashAlg *algs[2] = {&mime_sha256, &mime_sha1};
        status = STATUS_INVALID_IMAGE_HASH_;
        for (ULONG a = 0; a < 2; a++) {
            if (!image_hash(&m, algs[a], img_hash))
                continue;
            status = lookup_hash_in_catalogs(img_hash, (ULONG)algs[a]->digest_size, FALSE, requested_level,
                                             signer_policy_out, nullptr, signing_time, tsa_policy_out, &level,
                                             st.Thumbprint);
            if (NT_SUCCESS(status)) {
                if (thumbprint_algorithm)
                    *thumbprint_algorithm = calg_of(algs[a]);
                if (thumbprint_size) {
                    *thumbprint_size = (ULONG)algs[a]->digest_size;
                    if (thumbprint)
                        memcpy(thumbprint, img_hash, algs[a]->digest_size);
                }
                st.Level = level;
                st.HasThumbprint = TRUE;
                cache_signing_entry(&st);
                break;
            }
        }
        if (!NT_SUCCESS(status))
            status = STATUS_INVALID_IMAGE_HASH_;
        goto done;
    }
    if (m.SignatureSize > MAX_SIGNATURE || m.SignatureSize < 8 ||
        (LONG64)m.SignatureAt + m.SignatureSize > m.Size) {
        status = STATUS_INVALID_IMAGE_HASH_;
        goto done;
    }
    table = ExAllocatePool2(POOL_FLAG_PAGED, m.SignatureSize, 'giSM');
    if (!table) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }
    if (!NT_SUCCESS(read_at(m.File, m.SignatureAt, table, m.SignatureSize))) {
        status = STATUS_INVALID_IMAGE_HASH_;
        goto done;
    }
    status = verify_authenticode_blob(table, m.SignatureSize, nullptr, 0, 0, &m, requested_level, signer_policy_out,
                                      tsa_policy_out, signing_time, thumbprint, thumbprint_size, thumbprint_algorithm,
                                      &level, st.Thumbprint);
    if (NT_SUCCESS(status)) {
        st.Level = level;
        st.HasThumbprint = TRUE;
        cache_signing_entry(&st);
    }

done:
    if (table)
        ExFreePool(table);
    thread->PreviousMode = old_mode;
    ZwClose(h);
    return status;
}
