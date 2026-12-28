/*
 * ncrypt: the key storage router and the Microsoft software key storage
 * provider, whose keys are bcrypt keys. what bcrypt cannot do fails with
 * NTE_NOT_SUPPORTED. named keys persist as their private blob under the
 * user's or the machine's Crypto\Keys directory. the platform crypto
 * provider finds no tpm.
 */
#define NCRYPTAPI
#include <mime/win32/ncrypt.h>
#include <crypto/crypto.h>

#define PROVIDER_MAGIC 0x44440001
#define KEY_MAGIC 0x44440002
#define SECRET_MAGIC 0x44440003
#define TBS_E_TPM_NOT_FOUND ((SECURITY_STATUS)0x8028400FL)
#define STATUS_NOT_FOUND_ ((SECURITY_STATUS)0xC0000225L)
#define FILE_MAGIC 0x50534B4D

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }


/* ------------------------------------------------------------------ bcrypt */

typedef void *BCRYPT_HANDLE;
static struct {
    LONG (WINAPI *open)(BCRYPT_HANDLE *, LPCWSTR, LPCWSTR, ULONG);
    LONG (WINAPI *close)(BCRYPT_HANDLE, ULONG);
    LONG (WINAPI *generate)(BCRYPT_HANDLE, BCRYPT_HANDLE *, ULONG, ULONG);
    LONG (WINAPI *finalize)(BCRYPT_HANDLE, ULONG);
    LONG (WINAPI *destroy)(BCRYPT_HANDLE);
    LONG (WINAPI *export_key)(BCRYPT_HANDLE, BCRYPT_HANDLE, LPCWSTR, PUCHAR, ULONG, ULONG *, ULONG);
    LONG (WINAPI *import_pair)(BCRYPT_HANDLE, BCRYPT_HANDLE, LPCWSTR, BCRYPT_HANDLE *, PUCHAR, ULONG, ULONG);
    LONG (WINAPI *sign)(BCRYPT_HANDLE, void *, PUCHAR, ULONG, PUCHAR, ULONG, ULONG *, ULONG);
    LONG (WINAPI *verify)(BCRYPT_HANDLE, void *, PUCHAR, ULONG, PUCHAR, ULONG, ULONG);
    LONG (WINAPI *encrypt)(BCRYPT_HANDLE, PUCHAR, ULONG, void *, PUCHAR, ULONG, PUCHAR, ULONG, ULONG *, ULONG);
    LONG (WINAPI *decrypt)(BCRYPT_HANDLE, PUCHAR, ULONG, void *, PUCHAR, ULONG, PUCHAR, ULONG, ULONG *, ULONG);
    LONG (WINAPI *agree)(BCRYPT_HANDLE, BCRYPT_HANDLE, BCRYPT_HANDLE *, ULONG);
    LONG (WINAPI *derive)(BCRYPT_HANDLE, LPCWSTR, void *, PUCHAR, ULONG, ULONG *, ULONG);
    LONG (WINAPI *destroy_secret)(BCRYPT_HANDLE);
} g_bcrypt;

static INIT_ONCE g_bcrypt_once = INIT_ONCE_STATIC_INIT;

static BOOL WINAPI load_bcrypt(INIT_ONCE *once, void *param, void **context)
{
    HMODULE module = LoadLibraryW(L"bcrypt.dll");
    if (!module)
        return TRUE;
    static const char *const names[] = {
        "BCryptOpenAlgorithmProvider", "BCryptCloseAlgorithmProvider", "BCryptGenerateKeyPair",
        "BCryptFinalizeKeyPair", "BCryptDestroyKey", "BCryptExportKey", "BCryptImportKeyPair", "BCryptSignHash",
        "BCryptVerifySignature", "BCryptEncrypt", "BCryptDecrypt", "BCryptSecretAgreement", "BCryptDeriveKey",
        "BCryptDestroySecret",
    };
    FARPROC *slots = (FARPROC *)&g_bcrypt;
    for (UINT i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        slots[i] = GetProcAddress(module, names[i]);
    return TRUE;
}

static void bcrypt(void)
{
    InitOnceExecuteOnce(&g_bcrypt_once, load_bcrypt, nullptr, nullptr);
}

/* maps a bcrypt NTSTATUS to the NTE code the router returns. */
static SECURITY_STATUS normalize(LONG status)
{
    switch ((ULONG)status) {
    case 0: return ERROR_SUCCESS;
    case 0xC0000008: return NTE_INVALID_HANDLE;
    case 0xC000000D: return NTE_INVALID_PARAMETER;
    case 0xC0000017: case 0xC000009A: return NTE_NO_MEMORY;
    case 0xC0000023: return NTE_BUFFER_TOO_SMALL;
    case 0xC00000BB: return NTE_NOT_SUPPORTED;
    case 0xC0000225: return NTE_NOT_SUPPORTED;
    }
    return status;
}

#define NCRYPT_IMPL_HARDWARE_FLAG 0x00000001
#define PCP_FILE_MAGIC 0x50435032u
#define TPM_HANDLE_SRK_RSA 0x81000001u
#define TPM_HANDLE_EK_RSA 0x81010001u
#define TPM_RH_OWNER 0x40000001u
#define TPM_RH_NULL 0x40000007u
#define TPM_RS_PW 0x40000009u
#define TPM_RH_ENDORSEMENT 0x4000000Bu
#define TPM_GENERATED_VALUE 0xFF544347u
#define TPM_ST_ATTEST_CERTIFY 0x8017u
#define TPM_ST_HASHCHECK 0x8024u
#define TPM_ALG_RSA 0x0001u
#define TPM_ALG_SHA1 0x0004u
#define TPM_ALG_AES 0x0006u
#define TPM_ALG_SHA256 0x000Bu
#define TPM_ALG_SHA384 0x000Cu
#define TPM_ALG_SHA512 0x000Du
#define TPM_ALG_NULL 0x0010u
#define TPM_ALG_RSASSA 0x0014u
#define TPM_ALG_RSAES 0x0015u
#define TPM_ALG_RSAPSS 0x0016u
#define TPM_ALG_OAEP 0x0017u
#define TPM_ALG_ECDSA 0x0018u
#define TPM_ALG_ECC 0x0023u
#define TPM_ALG_CFB 0x0043u
#define TPM_ECC_NIST_P256 0x0003u
#define TPM_ECC_NIST_P384 0x0004u
#define TPM_ECC_NIST_P521 0x0005u
#define BCRYPT_PAD_NONE_ 0x00000001u
#define BCRYPT_PAD_PKCS1_ 0x00000002u
#define BCRYPT_PAD_OAEP_ 0x00000004u
#define BCRYPT_PAD_PSS_ 0x00000008u
#define NTE_BAD_DATA_ ((SECURITY_STATUS)0x80090005L)
#define NTE_BAD_SIGNATURE_ ((SECURITY_STATUS)0x80090006L)
#define BCRYPT_PCP_KEY_MAGIC 0x4D504350u
#define PCPTYPE_TPM20 0x00000002u
#define PCP_KEY_FLAGS_WIN8_TPM20 0x00000002u
#define NCRYPT_TPM_PERSISTENT_KEY_BLOB_MAGIC 0x4D54504Bu
#define TPM_E_ERROR_MASK 0x80280000u
#define TPM_E_PCP_BUFFER_TOO_SMALL ((SECURITY_STATUS)0x80290406L)
#define TPM_E_KEY_ALREADY_FINALIZED ((SECURITY_STATUS)0x80290414L)

typedef struct {
  DWORD magic;
  DWORD cbHeader;
  DWORD tpmHandle;
} PCP_PERSISTENT_KEY_BLOB_HEADER;

typedef struct {
  DWORD magic;
  DWORD cbHeader;
  DWORD pcpType;
  DWORD flags;
  ULONG cbPublic;
  ULONG cbPrivate;
  ULONG cbMigrationPublic;
  ULONG cbMigrationPrivate;
  ULONG cbPolicyDigestList;
  ULONG cbPCRBinding;
  ULONG cbPCRDigest;
  ULONG cbEncryptedSecret;
  ULONG cbTpm12HostageBlob;
  USHORT pcrAlgId;
  USHORT pad;
} PCP_20_KEY_BLOB;

static_assert(sizeof(PCP_PERSISTENT_KEY_BLOB_HEADER) == 12);
static_assert(sizeof(PCP_20_KEY_BLOB) == 56);

typedef struct {
  UINT32 structVersion;
  UINT32 tpmVersion;
  UINT32 tpmInterfaceType;
  UINT32 tpmImpRevision;
} PCP_TPM_DEVICE_INFO;

typedef struct {
  UINT32 version;
  UINT32 flags;
} PCP_TBS_CONTEXT_PARAMS2;

static struct {
  BOOL (WINAPI *is_present)(void);
  UINT32 (WINAPI *get_info)(UINT32, PVOID);
  UINT32 (WINAPI *ctx_create)(const void *, PVOID *);
  UINT32 (WINAPI *ctx_close)(PVOID);
  UINT32 (WINAPI *submit)(PVOID, UINT32, UINT32, const BYTE *, UINT32,
                          PBYTE, UINT32 *);
} g_tbs;

static INIT_ONCE g_tbs_once = INIT_ONCE_STATIC_INIT;

static BOOL WINAPI load_tbs(INIT_ONCE *once, void *param, void **context)
{
  (void)once;
  (void)param;
  (void)context;
  HMODULE module = LoadLibraryW(L"tbs.dll");
  if (!module)
    return TRUE;
  g_tbs.is_present = (void *)GetProcAddress(module, "Tbsi_Is_Tpm_Present");
  g_tbs.get_info = (void *)GetProcAddress(module, "Tbsi_GetDeviceInfo");
  g_tbs.ctx_create = (void *)GetProcAddress(module, "Tbsi_Context_Create");
  g_tbs.ctx_close = (void *)GetProcAddress(module, "Tbsip_Context_Close");
  g_tbs.submit = (void *)GetProcAddress(module, "Tbsip_Submit_Command");
  return TRUE;
}

static BOOL tbs_ready(void)
{
  InitOnceExecuteOnce(&g_tbs_once, load_tbs, nullptr, nullptr);
  return g_tbs.is_present && g_tbs.get_info && g_tbs.ctx_create &&
         g_tbs.ctx_close && g_tbs.submit;
}

static UINT16 pcp_be16(const BYTE *p)
{
  return (UINT16)(((UINT16)p[0] << 8) | p[1]);
}

static UINT32 pcp_be32(const BYTE *p)
{
  return ((UINT32)p[0] << 24) | ((UINT32)p[1] << 16) |
         ((UINT32)p[2] << 8) | p[3];
}

static void pcp_put_be16(BYTE *p, UINT16 v)
{
  p[0] = (BYTE)(v >> 8);
  p[1] = (BYTE)v;
}

static void pcp_put_be32(BYTE *p, UINT32 v)
{
  p[0] = (BYTE)(v >> 24);
  p[1] = (BYTE)(v >> 16);
  p[2] = (BYTE)(v >> 8);
  p[3] = (BYTE)v;
}

static BOOL pcp_tpm_submit_rc(
  PVOID ctx,
  const BYTE *cmd,
  UINT32 cmd_len,
  BYTE *resp,
  UINT32 *resp_len,
  UINT32 *out_rc
)
{
  if (out_rc) {
    *out_rc = 0;
  }
  if (!ctx || !g_tbs.submit) {
    return FALSE;
  }
  if (g_tbs.submit(ctx, 0, 200, cmd, cmd_len, resp, resp_len) != 0) {
    return FALSE;
  }
  if (*resp_len < 10) {
    return FALSE;
  }
  UINT32 rc = pcp_be32(resp + 6);
  if (out_rc) {
    *out_rc = rc;
  }
  return rc == 0;
}

static BOOL pcp_tpm_submit(PVOID ctx, const BYTE *cmd, UINT32 cmd_len,
                           BYTE *resp, UINT32 *resp_len)
{
  return pcp_tpm_submit_rc(ctx, cmd, cmd_len, resp, resp_len, nullptr);
}

static BOOL pcp_tpm_get_prop(PVOID ctx, UINT32 prop, UINT32 *out)
{
  BYTE cmd[22] = {
    0x80, 0x01, 0, 0, 0, 22, 0, 0, 0x01, 0x7A,
    0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 1,
  };
  pcp_put_be32(cmd + 14, prop);
  BYTE resp[64];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(ctx, cmd, sizeof(cmd), resp, &rlen) || rlen < 27)
    return FALSE;
  if (pcp_be32(resp + 15) < 1)
    return FALSE;
  *out = pcp_be32(resp + 23);
  return TRUE;
}

static BOOL pcp_tpm_read_rsa_pub(PVOID ctx, UINT32 handle, BYTE *blob,
                                 DWORD cap, DWORD *out_len)
{
  BYTE cmd[14] = {
    0x80, 0x01, 0, 0, 0, 14, 0, 0, 0x01, 0x73,
    0, 0, 0, 0,
  };
  pcp_put_be32(cmd + 10, handle);
  BYTE resp[1024];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(ctx, cmd, sizeof(cmd), resp, &rlen) || rlen < 24)
    return FALSE;

  UINT16 pub_size = pcp_be16(resp + 10);
  if (12u + pub_size > rlen || pub_size < 14)
    return FALSE;

  const BYTE *p = resp + 12;
  const BYTE *end = p + pub_size;
  UINT16 alg = pcp_be16(p);
  if (alg != 0x0001u)
    return FALSE;
  p += 8;
  if (p + 2 > end)
    return FALSE;
  UINT16 auth_len = pcp_be16(p);
  p += 2;
  if (p + auth_len + 2 > end)
    return FALSE;
  p += auth_len;

  UINT16 sym_alg = pcp_be16(p);
  p += 2;
  if (sym_alg != 0x0010u) {
    if (p + 4 > end)
      return FALSE;
    p += 4;
  }
  if (p + 2 > end)
    return FALSE;
  UINT16 scheme = pcp_be16(p);
  p += 2;
  if (scheme != 0x0010u) {
    if (p + 2 > end)
      return FALSE;
    p += 2;
  }
  if (p + 8 > end)
    return FALSE;
  UINT32 exp = pcp_be32(p + 2);
  if (!exp)
    exp = 65537u;
  UINT16 mod_len = pcp_be16(p + 6);
  p += 8;
  if (!mod_len || p + mod_len > end)
    return FALSE;

  BYTE exp_be[4];
  pcp_put_be32(exp_be, exp);
  DWORD exp_start = 0;
  while (exp_start < 3 && !exp_be[exp_start])
    exp_start++;
  DWORD exp_len = 4 - exp_start;
  DWORD total = 24 + exp_len + mod_len;
  *out_len = total;
  if (!blob)
    return TRUE;
  if (cap < total)
    return FALSE;

  ULONG hdr[6] = {0x31415352u, (ULONG)mod_len * 8u, exp_len, mod_len, 0, 0};
  memcpy(blob, hdr, sizeof(hdr));
  memcpy(blob + 24, exp_be + exp_start, exp_len);
  memcpy(blob + 24 + exp_len, p, mod_len);
  return TRUE;
}

static BOOL pcp_tpm_read_nv(PVOID ctx, UINT32 nv_index, BYTE **out_data,
                            DWORD *out_len)
{
  BYTE pub_cmd[14] = {
    0x80, 0x01, 0, 0, 0, 14, 0, 0, 0x01, 0x69,
    0, 0, 0, 0,
  };
  pcp_put_be32(pub_cmd + 10, nv_index);
  BYTE resp[1024];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(ctx, pub_cmd, sizeof(pub_cmd), resp, &rlen) || rlen < 26)
    return FALSE;

  UINT16 nv_pub_sz = pcp_be16(resp + 10);
  if (12u + nv_pub_sz > rlen || nv_pub_sz < 14)
    return FALSE;
  const BYTE *p = resp + 12;
  const BYTE *end = p + nv_pub_sz;
  p += 10;
  if (p + 2 > end)
    return FALSE;
  UINT16 policy_len = pcp_be16(p);
  p += 2;
  if (p + policy_len + 2 > end)
    return FALSE;
  p += policy_len;
  UINT16 data_size = pcp_be16(p);
  if (!data_size || data_size > 16384u)
    return FALSE;

  BYTE *buf = HeapAlloc(GetProcessHeap(), 0, data_size);
  if (!buf)
    return FALSE;

  UINT32 auth_handles[2] = {nv_index, 0x40000001u};
  UINT32 offset = 0;
  while (offset < data_size) {
    UINT16 chunk = (UINT16)((data_size - offset) > 512u
                                ? 512u
                                : (data_size - offset));
    BOOL chunk_ok = FALSE;
    for (int ah = 0; ah < 2 && !chunk_ok; ah++) {
      BYTE rd_cmd[35] = {
        0x80, 0x02, 0, 0, 0, 35, 0, 0, 0x01, 0x4E,
        0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 9,
        0x40, 0x00, 0x00, 0x09, 0, 0, 0, 0, 0,
        0, 0, 0, 0,
      };
      pcp_put_be32(rd_cmd + 10, auth_handles[ah]);
      pcp_put_be32(rd_cmd + 14, nv_index);
      pcp_put_be16(rd_cmd + 31, chunk);
      pcp_put_be16(rd_cmd + 33, (UINT16)offset);
      rlen = sizeof(resp);
      if (pcp_tpm_submit(ctx, rd_cmd, sizeof(rd_cmd), resp, &rlen) &&
          rlen >= 16) {
        UINT16 got = pcp_be16(resp + 14);
        if (got > 0 && 16u + got <= rlen && offset + got <= data_size) {
          memcpy(buf + offset, resp + 16, got);
          offset += got;
          chunk_ok = TRUE;
        }
      }
    }
    if (!chunk_ok) {
      HeapFree(GetProcessHeap(), 0, buf);
      return FALSE;
    }
  }

  *out_data = buf;
  *out_len = data_size;
  return TRUE;
}

static BOOL pcp_tpm_read_ek_cert(PVOID ctx, BYTE **out_data, DWORD *out_len)
{
  /*
   * the certificates of the TCG EK credential profile: rsa 2048 and p256,
   * then the high range of rsa 2048, p256, p384, p521, rsa 3072, rsa 4096.
   */
  static const UINT32 indices[] = {
    0x01C00002u, 0x01C0000Au, 0x01C00012u, 0x01C00014u,
    0x01C00016u, 0x01C00018u, 0x01C0001Cu, 0x01C0001Eu,
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(indices); i++) {
    if (pcp_tpm_read_nv(ctx, indices[i], out_data, out_len))
      return TRUE;
  }
  return FALSE;
}

static BOOL pcp_tpm_read_pcrs(PVOID ctx, BYTE out[768])
{
  memset(out, 0, 768);
  for (UINT32 bank = 0; bank < 3; bank++) {
    BYTE cmd[20] = {
      0x80, 0x01, 0, 0, 0, 20, 0, 0, 0x01, 0x7E,
      0, 0, 0, 1, 0x00, 0x0B, 3, 0, 0, 0,
    };
    cmd[17 + bank] = 0xFF;
    BYTE resp[512];
    UINT32 rlen = sizeof(resp);
    if (!pcp_tpm_submit(ctx, cmd, sizeof(cmd), resp, &rlen) || rlen < 22)
      return FALSE;

    UINT32 pos = 14;
    if (pos + 4 > rlen)
      return FALSE;
    UINT32 sel_count = pcp_be32(resp + pos);
    pos += 4;
    for (UINT32 s = 0; s < sel_count; s++) {
      if (pos + 3 > rlen)
        return FALSE;
      BYTE sel_sz = resp[pos + 2];
      pos += 3 + sel_sz;
      if (pos > rlen)
        return FALSE;
    }
    if (pos + 4 > rlen)
      return FALSE;
    UINT32 val_count = pcp_be32(resp + pos);
    pos += 4;
    for (UINT32 v = 0; v < val_count && v < 8; v++) {
      if (pos + 2 > rlen)
        return FALSE;
      UINT16 dsz = pcp_be16(resp + pos);
      pos += 2;
      if (pos + dsz > rlen)
        return FALSE;
      UINT32 copy = dsz < 32 ? dsz : 32;
      memcpy(out + (bank * 8 + v) * 32, resp + pos, copy);
      pos += dsz;
    }
  }
  return TRUE;
}

static BOOL pcp_reg_read_binary(LPCWSTR subkey, LPCWSTR value, BYTE **out,
                                DWORD *out_len)
{
  DWORD bytes = 0;
  if (RegGetValueW(HKEY_LOCAL_MACHINE, subkey, value, RRF_RT_REG_BINARY,
                   nullptr, nullptr, &bytes) != ERROR_SUCCESS || !bytes)
    return FALSE;
  BYTE *buf = HeapAlloc(GetProcessHeap(), 0, bytes);
  if (!buf)
    return FALSE;
  if (RegGetValueW(HKEY_LOCAL_MACHINE, subkey, value, RRF_RT_REG_BINARY,
                   nullptr, buf, &bytes) != ERROR_SUCCESS) {
    HeapFree(GetProcessHeap(), 0, buf);
    return FALSE;
  }
  *out = buf;
  *out_len = bytes;
  return TRUE;
}

/* ------------------------------------------------------------------ objects */

typedef struct OBJECT {
  DWORD magic;
  struct OBJECT *next;
} OBJECT;

typedef struct {
  OBJECT header;
  LONG refs;
  BOOL platform;
  PVOID tbs_ctx;
  UINT32 tpm_version;
  UINT32 tpm_mfr;
  UINT32 tpm_fw1;
  UINT32 tpm_fw2;
  UINT32 srk_handle;
  BOOL srk_transient;
  BYTE ek_pub[600];
  DWORD ek_pub_len;
  WCHAR platform_type[128];
} PROVIDER;

typedef struct {
  OBJECT header;
  PROVIDER *provider;
  WCHAR algorithm[32];
  LPWSTR name;
  DWORD length, export_policy, key_usage, flags;
  BOOL finalized;
  BCRYPT_HANDLE alg, key;
  DWORD legacy_spec;
  BOOL from_legacy;
  BOOL imported;
  BOOL platform;
  UINT32 tpm_version;
  DWORD pcp_usage_policy;
  UINT32 pcp_handle;
  BOOL pcp_persistent;
  BYTE *tpm_priv;
  DWORD tpm_priv_len;
  BYTE *tpm_pub;
  DWORD tpm_pub_len;
  BYTE tpm_name[66];
  DWORD tpm_name_len;
  BYTE pcp_auth[32];
  DWORD pcp_auth_len;
} KEY;

typedef struct {
    OBJECT header;
    BCRYPT_HANDLE secret;
} SECRET;

static SRWLOCK g_lock = SRWLOCK_INIT;
static OBJECT *g_objects;

static void *new_object(DWORD magic, SIZE_T size)
{
    OBJECT *object = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    if (!object)
        return nullptr;
    object->magic = magic;
    AcquireSRWLockExclusive(&g_lock);
    object->next = g_objects;
    g_objects = object;
    ReleaseSRWLockExclusive(&g_lock);
    return object;
}

static void *find_object(NCRYPT_HANDLE handle, DWORD magic)
{
    void *found = nullptr;
    AcquireSRWLockShared(&g_lock);
    for (OBJECT *object = g_objects; object; object = object->next)
        if ((NCRYPT_HANDLE)object == handle && (!magic || object->magic == magic)) {
            found = object;
            break;
        }
    ReleaseSRWLockShared(&g_lock);
    return found;
}

static void unlink_object(OBJECT *object)
{
    AcquireSRWLockExclusive(&g_lock);
    for (OBJECT **link = &g_objects; *link; link = &(*link)->next)
        if (*link == object) {
            *link = object->next;
            break;
        }
    ReleaseSRWLockExclusive(&g_lock);
    object->magic = 0;
}

static void free_object(OBJECT *object)
{
  unlink_object(object);
  HeapFree(GetProcessHeap(), 0, object);
}

static void pcp_tpm_flush(PVOID ctx, UINT32 handle);

/* a key outlives the handle of its provider and flushes through its context. */
static void attach_provider(KEY *key, PROVIDER *provider)
{
  InterlockedIncrement(&provider->refs);
  key->provider = provider;
  key->platform = provider->platform;
  key->tpm_version = provider->tpm_version;
}

static void release_provider(PROVIDER *provider)
{
  if (InterlockedDecrement(&provider->refs)) {
    return;
  }
  if (provider->srk_transient) {
    pcp_tpm_flush(provider->tbs_ctx, provider->srk_handle);
  }
  if (provider->tbs_ctx && g_tbs.ctx_close) {
    g_tbs.ctx_close(provider->tbs_ctx);
  }
  HeapFree(GetProcessHeap(), 0, provider);
}

static void close_key(KEY *key)
{
  if (key->platform && key->pcp_handle && !key->pcp_persistent &&
      (key->pcp_handle & 0xFF000000u) != 0x81000000u &&
      key->provider && key->provider->tbs_ctx) {
    pcp_tpm_flush(key->provider->tbs_ctx, key->pcp_handle);
  }
  key->pcp_handle = 0;
  if (key->tpm_priv) {
    SecureZeroMemory(key->tpm_priv, key->tpm_priv_len);
    HeapFree(GetProcessHeap(), 0, key->tpm_priv);
    key->tpm_priv = nullptr;
  }
  if (key->tpm_pub) {
    HeapFree(GetProcessHeap(), 0, key->tpm_pub);
    key->tpm_pub = nullptr;
  }
  SecureZeroMemory(key->pcp_auth, sizeof(key->pcp_auth));
  if (key->key && g_bcrypt.destroy) {
    g_bcrypt.destroy(key->key);
  }
  if (key->alg && g_bcrypt.close) {
    g_bcrypt.close(key->alg, 0);
  }
  HeapFree(GetProcessHeap(), 0, key->name);
  if (key->provider) {
    release_provider(key->provider);
  }
  free_object(&key->header);
}

/* ------------------------------------------------------------------ algorithms */

static const struct {
    LPCWSTR name, group, blob;
    DWORD length;
} g_algorithms[] = {
    {L"RSA", L"RSA", L"RSAFULLPRIVATEBLOB", 2048},
    {L"ECDSA_P256", L"ECDSA", L"ECCPRIVATEBLOB", 256},
    {L"ECDSA_P384", L"ECDSA", L"ECCPRIVATEBLOB", 384},
    {L"ECDSA_P521", L"ECDSA", L"ECCPRIVATEBLOB", 521},
    {L"ECDH_P256", L"ECDH", L"ECCPRIVATEBLOB", 256},
    {L"ECDH_P384", L"ECDH", L"ECCPRIVATEBLOB", 384},
    {L"ECDH_P521", L"ECDH", L"ECCPRIVATEBLOB", 521},
    {L"DSA", L"DSA", L"DSAPRIVATEBLOB", 1024},
    {L"DH", L"DH", L"DHPRIVATEBLOB", 1024},
};

static int find_algorithm(LPCWSTR name)
{
    for (UINT i = 0; name && i < sizeof(g_algorithms) / sizeof(g_algorithms[0]); i++)
        if (!_wcsicmp(name, g_algorithms[i].name))
            return (int)i;
    return -1;
}

/* opens an algorithm from the provider's list with bcrypt. */
static SECURITY_STATUS open_algorithm(LPCWSTR name, BCRYPT_HANDLE *alg)
{
    *alg = nullptr;
    if (find_algorithm(name) < 0)
        return NTE_NOT_SUPPORTED;
    bcrypt();
    if (!g_bcrypt.open)
        return NTE_NOT_SUPPORTED;
    return normalize(g_bcrypt.open(alg, g_algorithms[find_algorithm(name)].name, nullptr, 0));
}

/* ------------------------------------------------------------------ providers */

/*
 * the rsa providers of capi whose containers the software key storage provider also opens, as crypt32 asks it to when
 * it prefers a cng handle for a certificate whose key is in one of them.
 */
static BOOL legacy_provider_name(LPCWSTR name)
{
    static const LPCWSTR names[] = {
        L"Microsoft Base Cryptographic Provider v1.0",
        L"Microsoft Enhanced Cryptographic Provider v1.0",
        L"Microsoft Strong Cryptographic Provider",
        L"Microsoft Enhanced RSA and AES Cryptographic Provider",
        L"Microsoft Enhanced RSA and AES Cryptographic Provider (Prototype)",
        L"Microsoft RSA SChannel Cryptographic Provider",
    };
    for (SIZE_T i = 0; i < RTL_NUMBER_OF(names); i++)
        if (!_wcsicmp(name, names[i]))
            return TRUE;
    return FALSE;
}

static void pcp_format_platform_type(PROVIDER *p)
{
  UINT32 family = 0x322E3000u, level = 0, rev = 138;
  UINT32 mfr = 0, fw1 = 0, fw2 = 0;
  pcp_tpm_get_prop(p->tbs_ctx, 0x00000100u, &family);
  pcp_tpm_get_prop(p->tbs_ctx, 0x00000101u, &level);
  pcp_tpm_get_prop(p->tbs_ctx, 0x00000102u, &rev);
  pcp_tpm_get_prop(p->tbs_ctx, 0x00000105u, &mfr);
  pcp_tpm_get_prop(p->tbs_ctx, 0x0000010Bu, &fw1);
  pcp_tpm_get_prop(p->tbs_ctx, 0x0000010Cu, &fw2);
  p->tpm_mfr = mfr;
  p->tpm_fw1 = fw1;
  p->tpm_fw2 = fw2;

  WCHAR vid[5] = {0};
  for (int i = 0; i < 4; i++) {
    BYTE c = (BYTE)((mfr >> (24 - i * 8)) & 0xFFu);
    vid[i] = (c >= 0x20 && c < 0x7F) ? (WCHAR)c : L' ';
  }
  _snwprintf(p->platform_type, RTL_NUMBER_OF(p->platform_type),
             L"TPM-Version:%u.0 - Level:%u-Revision:%u.%02u-VendorID:'%ls'"
             L"-Firmware:%u.%u",
             p->tpm_version ? p->tpm_version : 2u, level, rev / 100u,
             rev % 100u, vid, fw1 >> 16, fw1 & 0xFFFFu);
  p->platform_type[RTL_NUMBER_OF(p->platform_type) - 1] = 0;
}

SECURITY_STATUS WINAPI NCryptOpenStorageProvider(NCRYPT_PROV_HANDLE *handle,
                                                 LPCWSTR name, DWORD flags)
{
  if (!handle)
    return NTE_INVALID_PARAMETER;
  *handle = 0;

  BOOL is_pcp = FALSE;
  if (name && *name && _wcsicmp(name, MS_KEY_STORAGE_PROVIDER) &&
      !legacy_provider_name(name)) {
    if (!_wcsicmp(name, MS_PLATFORM_CRYPTO_PROVIDER)) {
      if (flags & ~0x1040u)
        return NTE_BAD_FLAGS;
      is_pcp = TRUE;
    }
    else {
      return STATUS_NOT_FOUND_;
    }
  }

  PVOID tbs_ctx = nullptr;
  UINT32 tpm_ver = 2;
  if (is_pcp) {
    if (!tbs_ready() || !g_tbs.is_present())
      return TBS_E_TPM_NOT_FOUND;
    PCP_TBS_CONTEXT_PARAMS2 params = {2, 6};
    UINT32 tr = g_tbs.ctx_create(&params, &tbs_ctx);
    if (tr != 0)
      return (SECURITY_STATUS)tr;
    PCP_TPM_DEVICE_INFO info = {0};
    if (g_tbs.get_info(sizeof(info), &info) == 0 && info.tpmVersion)
      tpm_ver = info.tpmVersion;
  }

  PROVIDER *provider = new_object(PROVIDER_MAGIC, sizeof(*provider));
  if (!provider) {
    if (tbs_ctx && g_tbs.ctx_close)
      g_tbs.ctx_close(tbs_ctx);
    return NTE_NO_MEMORY;
  }
  provider->refs = 1;
  provider->platform = is_pcp;
  provider->tbs_ctx = tbs_ctx;
  provider->tpm_version = tpm_ver;
  if (is_pcp)
    pcp_format_platform_type(provider);
  *handle = (NCRYPT_PROV_HANDLE)provider;
  return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptEnumStorageProviders(DWORD *count, NCryptProviderName **list, DWORD flags)
{
    static const LPCWSTR names[] = {MS_KEY_STORAGE_PROVIDER, MS_PLATFORM_CRYPTO_PROVIDER};
    if (!count || !list)
        return NTE_INVALID_PARAMETER;
    SIZE_T size = sizeof(names) / sizeof(names[0]) * sizeof(NCryptProviderName);
    for (UINT i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        size += (wcslen(names[i]) + 1) * sizeof(WCHAR);
    BYTE *buffer = HeapAlloc(GetProcessHeap(), 0, size);
    if (!buffer)
        return NTE_NO_MEMORY;
    NCryptProviderName *entries = (NCryptProviderName *)buffer;
    WCHAR *strings = (WCHAR *)(entries + sizeof(names) / sizeof(names[0]));
    for (UINT i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        SIZE_T length = wcslen(names[i]) + 1;
        memcpy(strings, names[i], length * sizeof(WCHAR));
        entries[i].pszName = strings;
        entries[i].pszComment = nullptr;
        strings += length;
    }
    *count = sizeof(names) / sizeof(names[0]);
    *list = entries;
    return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptFreeBuffer(PVOID buffer)
{
    if (buffer)
        HeapFree(GetProcessHeap(), 0, buffer);
    return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptFreeObject(NCRYPT_HANDLE handle)
{
    OBJECT *object = find_object(handle, 0);
    if (!object)
        return NTE_INVALID_HANDLE;
    if (object->magic == KEY_MAGIC) {
        close_key((KEY *)object);
    }
    else if (object->magic == SECRET_MAGIC) {
        SECRET *secret = (SECRET *)object;
        if (secret->secret && g_bcrypt.destroy_secret)
            g_bcrypt.destroy_secret(secret->secret);
        free_object(object);
    }
    else if (object->magic == PROVIDER_MAGIC) {
        unlink_object(object);
        release_provider((PROVIDER *)object);
    }
    else {
        free_object(object);
    }
    return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptIsAlgSupported(NCRYPT_PROV_HANDLE handle, LPCWSTR algorithm, DWORD flags)
{
    if (!find_object(handle, PROVIDER_MAGIC))
        return NTE_INVALID_HANDLE;
    if (!algorithm)
        return NTE_INVALID_PARAMETER;
    BCRYPT_HANDLE alg;
    SECURITY_STATUS status = open_algorithm(algorithm, &alg);
    if (!status)
        g_bcrypt.close(alg, 0);
    return status;
}

BOOL WINAPI NCryptIsKeyHandle(NCRYPT_KEY_HANDLE handle)
{
    return find_object(handle, KEY_MAGIC) != nullptr;
}

/* ------------------------------------------------------------------ persistence */

/* a key's file is its name in hex under the user's or the machine's Microsoft\Crypto\Keys. */
NTSYSAPI NTSTATUS NTAPI RtlConvertSidToUnicodeString(PUNICODE_STRING out, PSID sid, BOOLEAN allocate);

/*
 * the roaming application data of the user the thread acts for: an impersonated user's is in its profile, which a
 * service reaches its callers' keys through, as windows finds the folder from the token. the process's otherwise.
 */
static DWORD user_appdata(WCHAR *base, DWORD size)
{
    HANDLE token;
    /* as the service where it may, else as the user it acts for, whose token a service account cannot always open. */
    if (NT_SUCCESS(NtOpenThreadToken(NtCurrentThread(), 0x0008 /* TOKEN_QUERY */, TRUE, &token)) ||
        NT_SUCCESS(NtOpenThreadToken(NtCurrentThread(), 0x0008 /* TOKEN_QUERY */, FALSE, &token))) {
        BYTE buffer[sizeof(PSID) * 2 + 68];
        ULONG got = 0;
        WCHAR text[96], key[200];
        UNICODE_STRING sid = {0, sizeof(text), text};
        BOOL found = FALSE;
        if (NT_SUCCESS(NtQueryInformationToken(token, 1 /* TokenUser */, buffer, sizeof(buffer), &got)) &&
            NT_SUCCESS(RtlConvertSidToUnicodeString(&sid, *(PSID *)buffer, FALSE))) {
            text[sid.Length / sizeof(WCHAR)] = 0;
            _snwprintf(key, RTL_NUMBER_OF(key), L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%ls", text);
            key[RTL_NUMBER_OF(key) - 1] = 0;
            DWORD bytes = size * sizeof(WCHAR);
            found = !RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                                  nullptr, base, &bytes);
        }
        NtClose(token);
        if (found && wcslen(base) + 17 < size) {
            wcscat(base, L"\\AppData\\Roaming");
            return (DWORD)wcslen(base);
        }
    }
    return GetEnvironmentVariableW(L"APPDATA", base, size);
}

static BOOL key_path_ex(LPCWSTR name, DWORD flags, BOOL platform, WCHAR *path)
{
    WCHAR base[MAX_PATH];
    DWORD got = (flags & NCRYPT_MACHINE_KEY_FLAG) ? GetEnvironmentVariableW(L"ProgramData", base, MAX_PATH)
                                                  : user_appdata(base, MAX_PATH);
    if (!got || got >= MAX_PATH)
        return FALSE;
    SIZE_T length = wcslen(base);
    LPCWSTR tail = platform ? L"\\Microsoft\\Crypto\\PCPKSP\\"
                            : L"\\Microsoft\\Crypto\\Keys\\";
    SIZE_T tail_len = wcslen(tail);
    SIZE_T count = wcslen(name);
    BOOL hashed = count > 24;
    if (length + tail_len + (hashed ? 33 : count * 4) + 1 >= MAX_PATH)
        return FALSE;
    memcpy(path, base, length * sizeof(WCHAR));
    memcpy(path + length, tail, (tail_len + 1) * sizeof(WCHAR));
    length += tail_len;
    if (hashed) {
        ULONG64 a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
        for (LPCWSTR p = name; *p; p++) {
            a = (a ^ (*p & 0xff)) * 0x100000001b3ull;
            a = (a ^ (*p >> 8)) * 0x100000001b3ull;
            b = (b ^ (*p >> 8)) * 0x100000001b3ull;
            b = (b ^ (*p & 0xff)) * 0x100000001b3ull;
        }
        path[length++] = 'x';
        for (int shift = 60; shift >= 0; shift -= 4)
            path[length++] = L"0123456789abcdef"[(a >> shift) & 15];
        for (int shift = 60; shift >= 0; shift -= 4)
            path[length++] = L"0123456789abcdef"[(b >> shift) & 15];
    }
    else {
        for (LPCWSTR p = name; *p; p++)
            for (int shift = 12; shift >= 0; shift -= 4)
                path[length++] = L"0123456789abcdef"[(*p >> shift) & 15];
    }
    path[length] = 0;
    return TRUE;
}

static void make_directories(WCHAR *path)
{
    for (WCHAR *p = path + 3; *p; p++)
        if (*p == '\\') {
            *p = 0;
            CreateDirectoryW(path, nullptr);
            *p = '\\';
        }
}

typedef struct {
    DWORD magic, length, export_policy, key_usage, blob_size;
    WCHAR algorithm[32];
} KEY_FILE;

typedef struct {
  BYTE *buf;
  DWORD len;
  DWORD cap;
  BOOL fail;
} TPM_WR;

static void tpm_wr_bytes(TPM_WR *w, const void *src, DWORD n)
{
  if (w->fail || w->len + n > w->cap) {
    w->fail = TRUE;
    return;
  }
  if (n) {
    memcpy(w->buf + w->len, src, n);
    w->len += n;
  }
}

static void tpm_wr_u8(TPM_WR *w, BYTE v)
{
  tpm_wr_bytes(w, &v, 1);
}

static void tpm_wr_u16(TPM_WR *w, UINT16 v)
{
  BYTE b[2];
  pcp_put_be16(b, v);
  tpm_wr_bytes(w, b, 2);
}

static void tpm_wr_u32(TPM_WR *w, UINT32 v)
{
  BYTE b[4];
  pcp_put_be32(b, v);
  tpm_wr_bytes(w, b, 4);
}

static void tpm_wr_pwap(TPM_WR *w, const BYTE *auth, DWORD auth_len)
{
  tpm_wr_u32(w, TPM_RS_PW);
  tpm_wr_u16(w, 0);
  tpm_wr_u8(w, 0);
  tpm_wr_u16(w, (UINT16)auth_len);
  if (auth_len) {
    tpm_wr_bytes(w, auth, auth_len);
  }
}

static void pcp_tpm_flush(PVOID ctx, UINT32 handle)
{
  if (!ctx || !handle) {
    return;
  }
  BYTE cmd[14] = {
    0x80, 0x01, 0, 0, 0, 14, 0, 0, 0x01, 0x65,
    0, 0, 0, 0,
  };
  pcp_put_be32(cmd + 10, handle);
  BYTE resp[32];
  UINT32 rlen = sizeof(resp);
  pcp_tpm_submit(ctx, cmd, sizeof(cmd), resp, &rlen);
}

static UINT32 pcp_tpm_open_srk(PROVIDER *provider)
{
  if (!provider || !provider->tbs_ctx) {
    return 0;
  }
  if (provider->srk_handle) {
    return provider->srk_handle;
  }

  DWORD dummy = 0;
  if (pcp_tpm_read_rsa_pub(
        provider->tbs_ctx, TPM_HANDLE_SRK_RSA, nullptr, 0, &dummy
      )) {
    provider->srk_handle = TPM_HANDLE_SRK_RSA;
    provider->srk_transient = FALSE;
    return provider->srk_handle;
  }

  BYTE cmd[256];
  TPM_WR w = {cmd, 0, sizeof(cmd), FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x00000131u);
  tpm_wr_u32(&w, TPM_RH_OWNER);
  tpm_wr_u32(&w, 9u);
  tpm_wr_pwap(&w, nullptr, 0);

  tpm_wr_u16(&w, 4u);
  tpm_wr_u16(&w, 0);
  tpm_wr_u16(&w, 0);

  BYTE pub[48];
  TPM_WR pw = {pub, 0, sizeof(pub), FALSE};
  tpm_wr_u16(&pw, TPM_ALG_RSA);
  tpm_wr_u16(&pw, TPM_ALG_SHA256);
  tpm_wr_u32(&pw, 0x00030472u);
  tpm_wr_u16(&pw, 0);
  tpm_wr_u16(&pw, TPM_ALG_AES);
  tpm_wr_u16(&pw, 128u);
  tpm_wr_u16(&pw, TPM_ALG_CFB);
  tpm_wr_u16(&pw, TPM_ALG_NULL);
  tpm_wr_u16(&pw, 2048u);
  tpm_wr_u32(&pw, 0);
  tpm_wr_u16(&pw, 0);

  tpm_wr_u16(&w, (UINT16)pw.len);
  tpm_wr_bytes(&w, pub, pw.len);
  tpm_wr_u16(&w, 0);
  tpm_wr_u32(&w, 0);
  if (w.fail || pw.fail) {
    return 0;
  }
  pcp_put_be32(cmd + 2, w.len);

  BYTE resp[1024];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(provider->tbs_ctx, cmd, w.len, resp, &rlen) ||
      rlen < 14) {
    return 0;
  }
  UINT32 h = pcp_be32(resp + 10);
  if (!h) {
    return 0;
  }

  BYTE evict[35];
  TPM_WR ew = {evict, 0, sizeof(evict), FALSE};
  tpm_wr_u16(&ew, 0x8002u);
  tpm_wr_u32(&ew, 0);
  tpm_wr_u32(&ew, 0x00000120u);
  tpm_wr_u32(&ew, TPM_RH_OWNER);
  tpm_wr_u32(&ew, h);
  tpm_wr_u32(&ew, 9u);
  tpm_wr_pwap(&ew, nullptr, 0);
  tpm_wr_u32(&ew, TPM_HANDLE_SRK_RSA);
  pcp_put_be32(evict + 2, ew.len);

  rlen = sizeof(resp);
  if (pcp_tpm_submit(provider->tbs_ctx, evict, ew.len, resp, &rlen)) {
    pcp_tpm_flush(provider->tbs_ctx, h);
    provider->srk_handle = TPM_HANDLE_SRK_RSA;
    provider->srk_transient = FALSE;
  }
  else {
    provider->srk_handle = h;
    provider->srk_transient = TRUE;
  }
  return provider->srk_handle;
}

static UINT32 pcp_tpm_ensure_srk(PROVIDER *provider)
{
  static SRWLOCK lock = SRWLOCK_INIT;
  AcquireSRWLockExclusive(&lock);
  UINT32 srk = pcp_tpm_open_srk(provider);
  ReleaseSRWLockExclusive(&lock);
  return srk;
}

static BOOL pcp_tpm_create_primary_ek(
  PVOID ctx,
  BOOL tcg_profile,
  BYTE *blob,
  DWORD cap,
  DWORD *out_len
)
{
  static const BYTE k_ek_policy[32] = {
    0x83, 0x71, 0x97, 0x67, 0x44, 0x84, 0xB3, 0xF8,
    0x1A, 0x90, 0xCC, 0x8D, 0x46, 0xA5, 0xD7, 0x24,
    0xFD, 0x52, 0xD7, 0x6E, 0x06, 0x52, 0x0B, 0x64,
    0xF2, 0xA1, 0xDA, 0x1B, 0x33, 0x14, 0x69, 0xAA,
  };

  BYTE pub[352];
  TPM_WR pw = {pub, 0, sizeof(pub), FALSE};
  tpm_wr_u16(&pw, TPM_ALG_RSA);
  tpm_wr_u16(&pw, TPM_ALG_SHA256);
  tpm_wr_u32(&pw, tcg_profile ? 0x000300B2u : 0x00030472u);
  if (tcg_profile) {
    tpm_wr_u16(&pw, sizeof(k_ek_policy));
    tpm_wr_bytes(&pw, k_ek_policy, sizeof(k_ek_policy));
  }
  else {
    tpm_wr_u16(&pw, 0);
  }
  tpm_wr_u16(&pw, TPM_ALG_AES);
  tpm_wr_u16(&pw, 128u);
  tpm_wr_u16(&pw, TPM_ALG_CFB);
  tpm_wr_u16(&pw, TPM_ALG_NULL);
  tpm_wr_u16(&pw, 2048u);
  tpm_wr_u32(&pw, 0);
  if (tcg_profile) {
    BYTE zeros[256];
    memset(zeros, 0, sizeof(zeros));
    tpm_wr_u16(&pw, sizeof(zeros));
    tpm_wr_bytes(&pw, zeros, sizeof(zeros));
  }
  else {
    tpm_wr_u16(&pw, 0);
  }

  BYTE cmd[512];
  TPM_WR w = {cmd, 0, sizeof(cmd), FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x00000131u);
  tpm_wr_u32(&w, TPM_RH_ENDORSEMENT);
  tpm_wr_u32(&w, 9u);
  tpm_wr_pwap(&w, nullptr, 0);
  tpm_wr_u16(&w, 4u);
  tpm_wr_u16(&w, 0);
  tpm_wr_u16(&w, 0);
  tpm_wr_u16(&w, (UINT16)pw.len);
  tpm_wr_bytes(&w, pub, pw.len);
  tpm_wr_u16(&w, 0);
  tpm_wr_u32(&w, 0);
  if (w.fail || pw.fail) {
    return FALSE;
  }
  pcp_put_be32(cmd + 2, w.len);

  BYTE resp[1024];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(ctx, cmd, w.len, resp, &rlen) || rlen < 14) {
    return FALSE;
  }
  UINT32 h = pcp_be32(resp + 10);
  if (!h) {
    return FALSE;
  }
  BOOL ok = pcp_tpm_read_rsa_pub(ctx, h, blob, cap, out_len);
  pcp_tpm_flush(ctx, h);
  return ok;
}

static BOOL pcp_tpm_read_or_create_ek_pub(
  PROVIDER *provider,
  BYTE *blob,
  DWORD cap,
  DWORD *out_len
)
{
  if (!provider || !provider->tbs_ctx) {
    return FALSE;
  }
  if (provider->ek_pub_len) {
    *out_len = provider->ek_pub_len;
    if (blob) {
      if (cap < provider->ek_pub_len) {
        return FALSE;
      }
      memcpy(blob, provider->ek_pub, provider->ek_pub_len);
    }
    return TRUE;
  }
  BYTE local[600];
  DWORD llen = 0;
  BOOL ok = pcp_tpm_read_rsa_pub(
    provider->tbs_ctx, TPM_HANDLE_EK_RSA, local, sizeof(local), &llen
  );
  if (!ok) {
    ok = pcp_tpm_create_primary_ek(
      provider->tbs_ctx, TRUE, local, sizeof(local), &llen
    );
  }
  if (!ok) {
    ok = pcp_tpm_create_primary_ek(
      provider->tbs_ctx, FALSE, local, sizeof(local), &llen
    );
  }
  if (!ok || !llen || llen > sizeof(provider->ek_pub)) {
    return FALSE;
  }
  memcpy(provider->ek_pub, local, llen);
  provider->ek_pub_len = llen;
  *out_len = llen;
  if (blob) {
    if (cap < llen) {
      return FALSE;
    }
    memcpy(blob, local, llen);
  }
  return TRUE;
}

static BOOL pcp_tpm_pub_to_bcrypt(
  const BYTE *pub_area,
  DWORD pub_len,
  LPCWSTR alg_hint,
  BYTE **out_blob,
  DWORD *out_len,
  LPCWSTR *out_blob_type,
  DWORD *out_bits
)
{
  const BYTE *p = pub_area;
  const BYTE *end = pub_area + pub_len;
  if (pub_len < 12) {
    return FALSE;
  }
  UINT16 type = pcp_be16(p);
  p += 8;
  if (p + 2 > end) {
    return FALSE;
  }
  UINT16 auth_len = pcp_be16(p);
  p += 2;
  if (p + auth_len + 2 > end) {
    return FALSE;
  }
  p += auth_len;

  UINT16 sym_alg = pcp_be16(p);
  p += 2;
  if (sym_alg != TPM_ALG_NULL) {
    if (p + 4 > end) {
      return FALSE;
    }
    p += 4;
  }
  if (p + 2 > end) {
    return FALSE;
  }
  UINT16 scheme = pcp_be16(p);
  p += 2;
  if (scheme != TPM_ALG_NULL && scheme != TPM_ALG_RSAES) {
    if (p + 2 > end) {
      return FALSE;
    }
    p += 2;
  }

  if (type == TPM_ALG_RSA) {
    if (p + 8 > end) {
      return FALSE;
    }
    UINT32 exp = pcp_be32(p + 2);
    if (!exp) {
      exp = 65537u;
    }
    UINT16 mod_len = pcp_be16(p + 6);
    p += 8;
    if (!mod_len || p + mod_len > end) {
      return FALSE;
    }
    BYTE exp_be[4];
    pcp_put_be32(exp_be, exp);
    DWORD exp_start = 0;
    while (exp_start < 3 && !exp_be[exp_start]) {
      exp_start++;
    }
    DWORD exp_len = 4 - exp_start;
    DWORD total = 24 + exp_len + mod_len;
    BYTE *blob = HeapAlloc(GetProcessHeap(), 0, total);
    if (!blob) {
      return FALSE;
    }
    ULONG hdr[6] = {0x31415352u, (ULONG)mod_len * 8u, exp_len, mod_len, 0, 0};
    memcpy(blob, hdr, sizeof(hdr));
    memcpy(blob + 24, exp_be + exp_start, exp_len);
    memcpy(blob + 24 + exp_len, p, mod_len);
    *out_blob = blob;
    *out_len = total;
    if (out_blob_type) {
      *out_blob_type = L"RSAPUBLICBLOB";
    }
    if (out_bits) {
      *out_bits = (DWORD)mod_len * 8u;
    }
    return TRUE;
  }

  if (type == TPM_ALG_ECC) {
    if (p + 4 > end) {
      return FALSE;
    }
    UINT16 curve = pcp_be16(p);
    p += 2;
    UINT16 kdf = pcp_be16(p);
    p += 2;
    if (kdf != TPM_ALG_NULL) {
      if (p + 2 > end) {
        return FALSE;
      }
      p += 2;
    }
    DWORD coord = curve == TPM_ECC_NIST_P256 ? 32u
                : curve == TPM_ECC_NIST_P384 ? 48u
                : curve == TPM_ECC_NIST_P521 ? 66u
                                             : 0u;
    if (!coord || p + 2 > end) {
      return FALSE;
    }
    UINT16 xlen = pcp_be16(p);
    p += 2;
    if (xlen > coord || p + xlen + 2 > end) {
      return FALSE;
    }
    const BYTE *xptr = p;
    p += xlen;
    UINT16 ylen = pcp_be16(p);
    p += 2;
    if (ylen > coord || p + ylen > end) {
      return FALSE;
    }
    const BYTE *yptr = p;

    BOOL is_dh = alg_hint && !wcsncmp(alg_hint, L"ECDH_", 5);
    ULONG magic = 0;
    if (coord == 32u) {
      magic = is_dh ? 0x314B4345u : 0x31534345u;
    }
    else if (coord == 48u) {
      magic = is_dh ? 0x334B4345u : 0x33534345u;
    }
    else {
      magic = is_dh ? 0x354B4345u : 0x35534345u;
    }
    DWORD total = 8 + coord * 2u;
    BYTE *blob = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!blob) {
      return FALSE;
    }
    ULONG hdr[2] = {magic, coord};
    memcpy(blob, hdr, sizeof(hdr));
    memcpy(blob + 8 + (coord - xlen), xptr, xlen);
    memcpy(blob + 8 + coord + (coord - ylen), yptr, ylen);
    *out_blob = blob;
    *out_len = total;
    if (out_blob_type) {
      *out_blob_type = L"ECCPUBLICBLOB";
    }
    if (out_bits) {
      *out_bits = coord == 66u ? 521u : coord * 8u;
    }
    return TRUE;
  }

  return FALSE;
}

static SECURITY_STATUS pcp_tpm_read_public(
  PVOID ctx,
  UINT32 handle,
  BYTE **out_pub,
  DWORD *out_pub_len,
  BYTE out_name[66],
  DWORD *out_name_len
)
{
  BYTE cmd[14] = {
    0x80, 0x01, 0, 0, 0, 14, 0, 0, 0x01, 0x73,
    0, 0, 0, 0,
  };
  pcp_put_be32(cmd + 10, handle);
  BYTE resp[1536];
  UINT32 rlen = sizeof(resp);
  UINT32 rc = 0;
  if (!pcp_tpm_submit_rc(ctx, cmd, sizeof(cmd), resp, &rlen, &rc)) {
    return rc ? (SECURITY_STATUS)(TPM_E_ERROR_MASK | rc) : NTE_FAIL;
  }
  if (rlen < 14u) {
    return NTE_FAIL;
  }
  UINT16 pub_size = pcp_be16(resp + 10);
  if (!pub_size || 12u + pub_size > rlen) {
    return NTE_FAIL;
  }

  UINT16 name_size = 0;
  const BYTE *name_ptr = nullptr;
  DWORD pos = 12u + pub_size;
  if (pos + 2u <= rlen) {
    name_size = pcp_be16(resp + pos);
    pos += 2u;
    if (pos + name_size > rlen || name_size > 66u) {
      return NTE_FAIL;
    }
    name_ptr = resp + pos;
  }

  BYTE *pub_copy = HeapAlloc(GetProcessHeap(), 0, pub_size);
  if (!pub_copy) {
    return NTE_NO_MEMORY;
  }
  memcpy(pub_copy, resp + 12, pub_size);
  *out_pub = pub_copy;
  *out_pub_len = pub_size;
  if (out_name && out_name_len) {
    if (name_size && name_ptr) {
      memcpy(out_name, name_ptr, name_size);
    }
    *out_name_len = name_size;
  }
  return ERROR_SUCCESS;
}

static BOOL pcp_parse_tpm_pub_meta(
  const BYTE *pub_area,
  DWORD pub_len,
  LPCWSTR *out_alg,
  DWORD *out_bits,
  DWORD *out_policy
)
{
  if (!pub_area || pub_len < 12u) {
    return FALSE;
  }
  const BYTE *p = pub_area;
  const BYTE *end = pub_area + pub_len;
  UINT16 type = pcp_be16(p);
  UINT32 attrs = pcp_be32(p + 4);
  p += 8;
  if (p + 2 > end) {
    return FALSE;
  }
  UINT16 auth_len = pcp_be16(p);
  p += 2;
  if (p + auth_len + 2 > end) {
    return FALSE;
  }
  p += auth_len;

  UINT16 sym_alg = pcp_be16(p);
  p += 2;
  if (sym_alg != TPM_ALG_NULL) {
    if (p + 4 > end) {
      return FALSE;
    }
    p += 4;
  }
  if (p + 2 > end) {
    return FALSE;
  }
  UINT16 scheme = pcp_be16(p);
  p += 2;
  if (scheme != TPM_ALG_NULL && scheme != TPM_ALG_RSAES) {
    if (p + 2 > end) {
      return FALSE;
    }
    p += 2;
  }

  DWORD policy = 0;
  if (attrs & 0x00010000u) {
    if (attrs & 0x00020000u) {
      policy = 0x4u;
    }
    else if (attrs & 0x00040000u) {
      policy = 0x8u;
    }
  }
  else {
    if (attrs & 0x00040000u) {
      policy |= 0x1u;
    }
    if (attrs & 0x00020000u) {
      policy |= 0x2u;
    }
  }

  if (type == TPM_ALG_RSA) {
    if (p + 8 > end) {
      return FALSE;
    }
    UINT16 key_bits = pcp_be16(p);
    if (!key_bits) {
      return FALSE;
    }
    *out_alg = L"RSA";
    *out_bits = key_bits;
    *out_policy = 0x00010000u | policy;
    return TRUE;
  }

  if (type == TPM_ALG_ECC) {
    if (p + 4 > end) {
      return FALSE;
    }
    UINT16 curve = pcp_be16(p);
    BOOL is_dh = (attrs & 0x00020000u) && !(attrs & 0x00040000u);
    if (curve == TPM_ECC_NIST_P256) {
      *out_alg = is_dh ? L"ECDH_P256" : L"ECDSA_P256";
      *out_bits = 256u;
    }
    else if (curve == TPM_ECC_NIST_P384) {
      *out_alg = is_dh ? L"ECDH_P384" : L"ECDSA_P384";
      *out_bits = 384u;
    }
    else if (curve == TPM_ECC_NIST_P521) {
      *out_alg = is_dh ? L"ECDH_P521" : L"ECDSA_P521";
      *out_bits = 521u;
    }
    else {
      return FALSE;
    }
    *out_policy = 0x00010000u | policy;
    return TRUE;
  }

  return FALSE;
}

static const MimeHashAlg *pcp_mime_hash_for_tpm(
  UINT16 tpm_alg,
  LPCWSTR *out_name
);

static BOOL pcp_key_tpm_name(
  const KEY *key,
  BYTE out_name[66],
  DWORD *out_len
)
{
  if (key->tpm_name_len && key->tpm_name_len <= 66u) {
    memcpy(out_name, key->tpm_name, key->tpm_name_len);
    *out_len = key->tpm_name_len;
    return TRUE;
  }
  if (!key->tpm_pub || key->tpm_pub_len < 4u) {
    return FALSE;
  }
  UINT16 name_alg = pcp_be16(key->tpm_pub + 2);
  const MimeHashAlg *hash = pcp_mime_hash_for_tpm(name_alg, nullptr);
  if (!hash || 2u + hash->digest_size > 66u) {
    return FALSE;
  }
  pcp_put_be16(out_name, name_alg);
  mime_hash(hash, key->tpm_pub, key->tpm_pub_len, out_name + 2);
  *out_len = 2u + (DWORD)hash->digest_size;
  return TRUE;
}

static SECURITY_STATUS pcp_import_public_bcrypt(KEY *key)
{
  if (!key->tpm_pub || !key->tpm_pub_len) {
    return NTE_BAD_DATA_;
  }
  BYTE *blob = nullptr;
  DWORD blen = 0;
  LPCWSTR btype = nullptr;
  DWORD bits = 0;
  if (!pcp_tpm_pub_to_bcrypt(
        key->tpm_pub, key->tpm_pub_len, key->algorithm, &blob, &blen, &btype,
        &bits
      )) {
    return NTE_BAD_DATA_;
  }
  if (!key->alg) {
    SECURITY_STATUS st = open_algorithm(key->algorithm, &key->alg);
    if (st) {
      HeapFree(GetProcessHeap(), 0, blob);
      return st;
    }
  }
  if (key->key && g_bcrypt.destroy) {
    g_bcrypt.destroy(key->key);
    key->key = nullptr;
  }
  SECURITY_STATUS st = g_bcrypt.import_pair
                         ? normalize(g_bcrypt.import_pair(
                             key->alg, nullptr, btype, &key->key, blob, blen, 0
                           ))
                         : NTE_NOT_SUPPORTED;
  if (!st && bits) {
    key->length = bits;
  }
  HeapFree(GetProcessHeap(), 0, blob);
  return st;
}

static SECURITY_STATUS pcp_tpm_create_key(KEY *key, UINT32 srk)
{
  BOOL is_rsa = !wcscmp(key->algorithm, L"RSA");
  UINT16 ecc_curve = 0;
  if (!is_rsa) {
    if (!wcscmp(key->algorithm, L"ECDSA_P256") ||
        !wcscmp(key->algorithm, L"ECDH_P256")) {
      ecc_curve = TPM_ECC_NIST_P256;
    }
    else if (!wcscmp(key->algorithm, L"ECDSA_P384") ||
             !wcscmp(key->algorithm, L"ECDH_P384")) {
      ecc_curve = TPM_ECC_NIST_P384;
    }
    else {
      return NTE_NOT_SUPPORTED;
    }
  }

  UINT32 attrs = 0x00000072u;
  if (is_rsa) {
    if (key->key_usage == 1u) {
      attrs |= 0x00020000u;
    }
    else if (key->key_usage == 2u) {
      attrs |= 0x00040000u;
    }
    else {
      attrs |= 0x00060000u;
    }
  }
  else if (!wcsncmp(key->algorithm, L"ECDH_", 5)) {
    attrs |= 0x00060000u;
  }
  else {
    attrs |= 0x00040000u;
  }

  BYTE pub[64];
  TPM_WR pw = {pub, 0, sizeof(pub), FALSE};
  tpm_wr_u16(&pw, is_rsa ? TPM_ALG_RSA : TPM_ALG_ECC);
  tpm_wr_u16(&pw, TPM_ALG_SHA256);
  tpm_wr_u32(&pw, attrs);
  tpm_wr_u16(&pw, 0);
  if (is_rsa) {
    tpm_wr_u16(&pw, TPM_ALG_NULL);
    tpm_wr_u16(&pw, TPM_ALG_NULL);
    tpm_wr_u16(&pw, (UINT16)(key->length ? key->length : 2048u));
    tpm_wr_u32(&pw, 0);
    tpm_wr_u16(&pw, 0);
  }
  else {
    tpm_wr_u16(&pw, TPM_ALG_NULL);
    tpm_wr_u16(&pw, TPM_ALG_NULL);
    tpm_wr_u16(&pw, ecc_curve);
    tpm_wr_u16(&pw, TPM_ALG_NULL);
    tpm_wr_u16(&pw, 0);
    tpm_wr_u16(&pw, 0);
  }

  BYTE cmd[256];
  TPM_WR w = {cmd, 0, sizeof(cmd), FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x00000153u);
  tpm_wr_u32(&w, srk);
  tpm_wr_u32(&w, 9u);
  tpm_wr_pwap(&w, nullptr, 0);

  tpm_wr_u16(&w, (UINT16)(4u + key->pcp_auth_len));
  tpm_wr_u16(&w, (UINT16)key->pcp_auth_len);
  if (key->pcp_auth_len) {
    tpm_wr_bytes(&w, key->pcp_auth, key->pcp_auth_len);
  }
  tpm_wr_u16(&w, 0);

  tpm_wr_u16(&w, (UINT16)pw.len);
  tpm_wr_bytes(&w, pub, pw.len);
  tpm_wr_u16(&w, 0);
  tpm_wr_u32(&w, 0);
  if (w.fail || pw.fail) {
    return NTE_FAIL;
  }
  pcp_put_be32(cmd + 2, w.len);

  BYTE resp[2048];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(key->provider->tbs_ctx, cmd, w.len, resp, &rlen) ||
      rlen < 18) {
    return NTE_FAIL;
  }
  UINT32 param_sz = pcp_be32(resp + 10);
  if (14u + param_sz > rlen || param_sz < 4) {
    return NTE_FAIL;
  }
  const BYTE *p = resp + 14;
  const BYTE *end = p + param_sz;
  UINT16 priv_len = pcp_be16(p);
  p += 2;
  if (!priv_len || p + priv_len + 2 > end) {
    return NTE_FAIL;
  }
  const BYTE *priv_ptr = p;
  p += priv_len;
  UINT16 pub_len = pcp_be16(p);
  p += 2;
  if (!pub_len || p + pub_len > end) {
    return NTE_FAIL;
  }
  const BYTE *pub_ptr = p;

  BYTE *priv_copy = HeapAlloc(GetProcessHeap(), 0, priv_len);
  BYTE *pub_copy = HeapAlloc(GetProcessHeap(), 0, pub_len);
  if (!priv_copy || !pub_copy) {
    HeapFree(GetProcessHeap(), 0, priv_copy);
    HeapFree(GetProcessHeap(), 0, pub_copy);
    return NTE_NO_MEMORY;
  }
  memcpy(priv_copy, priv_ptr, priv_len);
  memcpy(pub_copy, pub_ptr, pub_len);

  if (key->tpm_priv) {
    SecureZeroMemory(key->tpm_priv, key->tpm_priv_len);
    HeapFree(GetProcessHeap(), 0, key->tpm_priv);
  }
  if (key->tpm_pub) {
    HeapFree(GetProcessHeap(), 0, key->tpm_pub);
  }
  key->tpm_priv = priv_copy;
  key->tpm_priv_len = priv_len;
  key->tpm_pub = pub_copy;
  key->tpm_pub_len = pub_len;
  return ERROR_SUCCESS;
}

static SECURITY_STATUS pcp_tpm_load_key(KEY *key, UINT32 srk)
{
  if (!key->provider || !key->provider->tbs_ctx || !key->tpm_priv ||
      !key->tpm_pub) {
    return NTE_BAD_KEY_STATE;
  }
  DWORD cmd_cap = 64u + key->tpm_priv_len + key->tpm_pub_len;
  BYTE *cmd = HeapAlloc(GetProcessHeap(), 0, cmd_cap);
  if (!cmd) {
    return NTE_NO_MEMORY;
  }
  TPM_WR w = {cmd, 0, cmd_cap, FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x00000157u);
  tpm_wr_u32(&w, srk);
  tpm_wr_u32(&w, 9u);
  tpm_wr_pwap(&w, nullptr, 0);
  tpm_wr_u16(&w, (UINT16)key->tpm_priv_len);
  tpm_wr_bytes(&w, key->tpm_priv, key->tpm_priv_len);
  tpm_wr_u16(&w, (UINT16)key->tpm_pub_len);
  tpm_wr_bytes(&w, key->tpm_pub, key->tpm_pub_len);
  pcp_put_be32(cmd + 2, w.len);

  BYTE resp[256];
  UINT32 rlen = sizeof(resp);
  BOOL ok = !w.fail &&
            pcp_tpm_submit(key->provider->tbs_ctx, cmd, w.len, resp, &rlen) &&
            rlen >= 18;
  HeapFree(GetProcessHeap(), 0, cmd);
  if (!ok) {
    return NTE_FAIL;
  }
  UINT32 loaded = pcp_be32(resp + 10);
  if (!loaded) {
    return NTE_FAIL;
  }
  if (key->pcp_handle) {
    pcp_tpm_flush(key->provider->tbs_ctx, key->pcp_handle);
  }
  key->pcp_handle = loaded;
  return ERROR_SUCCESS;
}

static UINT16 pcp_hash_alg_from_name(LPCWSTR name, DWORD hash_size)
{
  if (name) {
    if (!_wcsicmp(name, L"SHA1")) {
      return TPM_ALG_SHA1;
    }
    if (!_wcsicmp(name, L"SHA256")) {
      return TPM_ALG_SHA256;
    }
    if (!_wcsicmp(name, L"SHA384")) {
      return TPM_ALG_SHA384;
    }
    if (!_wcsicmp(name, L"SHA512")) {
      return TPM_ALG_SHA512;
    }
  }
  switch (hash_size) {
    case 20:
      return TPM_ALG_SHA1;
    case 32:
      return TPM_ALG_SHA256;
    case 48:
      return TPM_ALG_SHA384;
    case 64:
      return TPM_ALG_SHA512;
    default:
      return TPM_ALG_SHA256;
  }
}

static const MimeHashAlg *pcp_mime_hash_for_tpm(
  UINT16 tpm_alg,
  LPCWSTR *out_name
)
{
  switch (tpm_alg) {
    case TPM_ALG_SHA1:
      if (out_name) {
        *out_name = L"SHA1";
      }
      return &mime_sha1;
    case TPM_ALG_SHA256:
      if (out_name) {
        *out_name = L"SHA256";
      }
      return &mime_sha256;
    case TPM_ALG_SHA384:
      if (out_name) {
        *out_name = L"SHA384";
      }
      return &mime_sha384;
    case TPM_ALG_SHA512:
      if (out_name) {
        *out_name = L"SHA512";
      }
      return &mime_sha512;
    default:
      return nullptr;
  }
}

static BOOL pcp_tpm_pub_scheme(
  const BYTE *pub_area,
  DWORD pub_len,
  UINT16 *out_scheme
)
{
  if (!pub_area || pub_len < 12) {
    return FALSE;
  }
  const BYTE *p = pub_area + 8;
  const BYTE *end = pub_area + pub_len;
  if (p + 2 > end) {
    return FALSE;
  }
  UINT16 auth_len = pcp_be16(p);
  p += 2;
  if (p + auth_len + 2 > end) {
    return FALSE;
  }
  p += auth_len;
  UINT16 sym_alg = pcp_be16(p);
  p += 2;
  if (sym_alg != TPM_ALG_NULL) {
    if (p + 4 > end) {
      return FALSE;
    }
    p += 4;
  }
  if (p + 2 > end) {
    return FALSE;
  }
  *out_scheme = pcp_be16(p);
  return TRUE;
}

static BOOL pcp_bcrypt_pub_to_tpm(
  const BYTE *blob,
  DWORD blob_len,
  LPCWSTR alg,
  DWORD key_usage,
  BYTE *out,
  DWORD cap,
  DWORD *out_len
)
{
  if (!blob || !alg || !out || !out_len) {
    return FALSE;
  }
  TPM_WR w = {out, 0, cap, FALSE};
  if (!wcscmp(alg, L"RSA")) {
    if (blob_len < 24u) {
      return FALSE;
    }
    ULONG hdr[6];
    memcpy(hdr, blob, sizeof(hdr));
    if (hdr[0] != 0x31415352u || !hdr[2] || hdr[2] > 4u || !hdr[3] ||
        24u + hdr[2] + hdr[3] > blob_len) {
      return FALSE;
    }
    UINT32 exp = 0;
    for (ULONG i = 0; i < hdr[2]; i++) {
      exp = (exp << 8) | blob[24u + i];
    }
    UINT32 attrs = 0x00000072u;
    if (key_usage == 1u) {
      attrs |= 0x00020000u;
    }
    else if (key_usage == 2u) {
      attrs |= 0x00040000u;
    }
    else {
      attrs |= 0x00060000u;
    }
    tpm_wr_u16(&w, TPM_ALG_RSA);
    tpm_wr_u16(&w, TPM_ALG_SHA256);
    tpm_wr_u32(&w, attrs);
    tpm_wr_u16(&w, 0);
    tpm_wr_u16(&w, TPM_ALG_NULL);
    tpm_wr_u16(&w, TPM_ALG_NULL);
    tpm_wr_u16(&w, (UINT16)hdr[1]);
    tpm_wr_u32(&w, exp == 65537u ? 0u : exp);
    tpm_wr_u16(&w, (UINT16)hdr[3]);
    tpm_wr_bytes(&w, blob + 24u + hdr[2], hdr[3]);
  }
  else {
    if (blob_len < 8u) {
      return FALSE;
    }
    ULONG hdr[2];
    memcpy(hdr, blob, sizeof(hdr));
    DWORD coord = hdr[1];
    if ((coord != 32u && coord != 48u) || 8u + coord * 2u > blob_len) {
      return FALSE;
    }
    UINT16 curve = coord == 48u ? TPM_ECC_NIST_P384 : TPM_ECC_NIST_P256;
    UINT32 attrs = 0x00000072u |
                   (!wcsncmp(alg, L"ECDH_", 5) ? 0x00060000u : 0x00040000u);
    tpm_wr_u16(&w, TPM_ALG_ECC);
    tpm_wr_u16(&w, TPM_ALG_SHA256);
    tpm_wr_u32(&w, attrs);
    tpm_wr_u16(&w, 0);
    tpm_wr_u16(&w, TPM_ALG_NULL);
    tpm_wr_u16(&w, TPM_ALG_NULL);
    tpm_wr_u16(&w, curve);
    tpm_wr_u16(&w, TPM_ALG_NULL);
    tpm_wr_u16(&w, (UINT16)coord);
    tpm_wr_bytes(&w, blob + 8u, coord);
    tpm_wr_u16(&w, (UINT16)coord);
    tpm_wr_bytes(&w, blob + 8u + coord, coord);
  }
  if (w.fail) {
    return FALSE;
  }
  *out_len = w.len;
  return TRUE;
}

static BOOL pcp_tpm_certify_try(
  KEY *subj,
  KEY *signer,
  const BYTE *nonce,
  DWORD nonce_len,
  UINT16 scheme,
  UINT16 hash_alg,
  BYTE *resp,
  UINT32 *rlen
)
{
  BYTE cmd[256];
  TPM_WR w = {cmd, 0, sizeof(cmd), FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x00000148u);
  tpm_wr_u32(&w, subj->pcp_handle);
  tpm_wr_u32(&w, signer->pcp_handle);
  tpm_wr_u32(&w, 18u + subj->pcp_auth_len + signer->pcp_auth_len);
  tpm_wr_pwap(&w, subj->pcp_auth, subj->pcp_auth_len);
  tpm_wr_pwap(&w, signer->pcp_auth, signer->pcp_auth_len);
  tpm_wr_u16(&w, (UINT16)nonce_len);
  if (nonce_len) {
    tpm_wr_bytes(&w, nonce, nonce_len);
  }
  tpm_wr_u16(&w, scheme);
  if (scheme != TPM_ALG_NULL) {
    tpm_wr_u16(&w, hash_alg);
  }
  if (w.fail) {
    return FALSE;
  }
  pcp_put_be32(cmd + 2, w.len);
  return pcp_tpm_submit(subj->provider->tbs_ctx, cmd, w.len, resp, rlen) &&
         *rlen >= 24u;
}

static SECURITY_STATUS pcp_tpm_sign(
  KEY *key,
  void *padding,
  const BYTE *hash,
  DWORD hash_size,
  BYTE *signature,
  DWORD size,
  ULONG *done,
  DWORD flags
)
{
  if (key->tpm_pub && key->tpm_pub_len >= 8u &&
      (pcp_be32(key->tpm_pub + 4) & 0x00010000u)) {
    return NTE_NOT_SUPPORTED;
  }
  BOOL is_rsa = !wcscmp(key->algorithm, L"RSA");
  DWORD expected = is_rsa ? (key->length + 7u) / 8u
                 : (!wcscmp(key->algorithm, L"ECDSA_P521") ||
                    !wcscmp(key->algorithm, L"ECDH_P521"))
                     ? 132u
                 : (!wcscmp(key->algorithm, L"ECDSA_P384") ||
                    !wcscmp(key->algorithm, L"ECDH_P384"))
                     ? 96u
                     : 64u;
  if (!signature) {
    *done = expected;
    return ERROR_SUCCESS;
  }
  if (size < expected) {
    *done = expected;
    return NTE_BUFFER_TOO_SMALL;
  }
  if (!hash_size || hash_size > 64u) {
    return NTE_INVALID_PARAMETER;
  }

  LPCWSTR alg_name = nullptr;
  UINT16 scheme = is_rsa ? TPM_ALG_RSASSA : TPM_ALG_ECDSA;
  if (is_rsa && padding) {
    if (flags & BCRYPT_PAD_PSS_) {
      struct {
        LPCWSTR alg_id;
        ULONG salt;
      } *pss = padding;
      alg_name = pss->alg_id;
      scheme = TPM_ALG_RSAPSS;
    }
    else if (flags & BCRYPT_PAD_PKCS1_) {
      struct {
        LPCWSTR alg_id;
      } *p1 = padding;
      alg_name = p1->alg_id;
      scheme = TPM_ALG_RSASSA;
    }
  }
  UINT16 hash_alg = pcp_hash_alg_from_name(alg_name, hash_size);

  UINT16 pub_scheme = TPM_ALG_NULL;
  BOOL fixed_scheme = pcp_tpm_pub_scheme(
    key->tpm_pub, key->tpm_pub_len, &pub_scheme
  ) && pub_scheme != TPM_ALG_NULL;

  BYTE cmd[256];
  TPM_WR w = {cmd, 0, sizeof(cmd), FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x0000015Du);
  tpm_wr_u32(&w, key->pcp_handle);
  tpm_wr_u32(&w, 9u + key->pcp_auth_len);
  tpm_wr_pwap(&w, key->pcp_auth, key->pcp_auth_len);
  tpm_wr_u16(&w, (UINT16)hash_size);
  tpm_wr_bytes(&w, hash, hash_size);
  if (fixed_scheme) {
    tpm_wr_u16(&w, TPM_ALG_NULL);
  }
  else {
    tpm_wr_u16(&w, scheme);
    tpm_wr_u16(&w, hash_alg);
  }
  tpm_wr_u16(&w, TPM_ST_HASHCHECK);
  tpm_wr_u32(&w, TPM_RH_NULL);
  tpm_wr_u16(&w, 0);
  if (w.fail) {
    return NTE_FAIL;
  }
  pcp_put_be32(cmd + 2, w.len);

  BYTE resp[1024];
  UINT32 rlen = sizeof(resp);
  if (!pcp_tpm_submit(key->provider->tbs_ctx, cmd, w.len, resp, &rlen) ||
      rlen < 18) {
    return NTE_FAIL;
  }
  UINT32 param_sz = pcp_be32(resp + 10);
  if (14u + param_sz > rlen || param_sz < 6) {
    return NTE_FAIL;
  }
  const BYTE *p = resp + 14;
  const BYTE *end = p + param_sz;
  UINT16 sig_alg = pcp_be16(p);
  p += 4;
  if (sig_alg == TPM_ALG_RSASSA || sig_alg == TPM_ALG_RSAPSS) {
    if (p + 2 > end) {
      return NTE_FAIL;
    }
    UINT16 slen = pcp_be16(p);
    p += 2;
    if (p + slen > end) {
      return NTE_FAIL;
    }
    *done = slen;
    if (size < slen) {
      return NTE_BUFFER_TOO_SMALL;
    }
    memcpy(signature, p, slen);
    return ERROR_SUCCESS;
  }
  if (sig_alg == TPM_ALG_ECDSA) {
    DWORD coord = expected / 2u;
    if (p + 2 > end) {
      return NTE_FAIL;
    }
    UINT16 r_len = pcp_be16(p);
    p += 2;
    if (r_len > coord || p + r_len + 2 > end) {
      return NTE_FAIL;
    }
    const BYTE *r_ptr = p;
    p += r_len;
    UINT16 s_len = pcp_be16(p);
    p += 2;
    if (s_len > coord || p + s_len > end) {
      return NTE_FAIL;
    }
    const BYTE *s_ptr = p;
    memset(signature, 0, expected);
    memcpy(signature + (coord - r_len), r_ptr, r_len);
    memcpy(signature + coord + (coord - s_len), s_ptr, s_len);
    *done = expected;
    return ERROR_SUCCESS;
  }
  return NTE_FAIL;
}

static SECURITY_STATUS pcp_tpm_rsa_decrypt(
  KEY *key,
  const BYTE *input,
  DWORD in_size,
  void *padding,
  BYTE *output,
  DWORD capacity,
  ULONG *done,
  DWORD flags
)
{
  if (!input || !in_size || in_size > 512u) {
    return NTE_INVALID_PARAMETER;
  }
  UINT16 scheme = TPM_ALG_RSAES;
  UINT16 hash_alg = TPM_ALG_SHA1;
  const BYTE *label = nullptr;
  DWORD label_len = 0;

  if (flags & BCRYPT_PAD_NONE_) {
    scheme = TPM_ALG_NULL;
  }
  else if (flags & BCRYPT_PAD_OAEP_) {
    scheme = TPM_ALG_OAEP;
    if (padding) {
      struct {
        LPCWSTR alg_id;
        PUCHAR pb_label;
        ULONG cb_label;
      } *oaep = padding;
      if (oaep->alg_id) {
        hash_alg = pcp_hash_alg_from_name(oaep->alg_id, 0);
      }
      if (oaep->pb_label && oaep->cb_label) {
        label = oaep->pb_label;
        label_len = oaep->cb_label;
      }
    }
  }
  else {
    scheme = TPM_ALG_RSAES;
  }

  if (label_len > 256u) {
    return NTE_INVALID_PARAMETER;
  }
  DWORD cmd_cap = 128u + in_size + label_len;
  BYTE *cmd = HeapAlloc(GetProcessHeap(), 0, cmd_cap);
  if (!cmd) {
    return NTE_NO_MEMORY;
  }
  TPM_WR w = {cmd, 0, cmd_cap, FALSE};
  tpm_wr_u16(&w, 0x8002u);
  tpm_wr_u32(&w, 0);
  tpm_wr_u32(&w, 0x00000159u);
  tpm_wr_u32(&w, key->pcp_handle);
  tpm_wr_u32(&w, 9u + key->pcp_auth_len);
  tpm_wr_pwap(&w, key->pcp_auth, key->pcp_auth_len);
  tpm_wr_u16(&w, (UINT16)in_size);
  tpm_wr_bytes(&w, input, in_size);
  tpm_wr_u16(&w, scheme);
  if (scheme == TPM_ALG_OAEP) {
    tpm_wr_u16(&w, hash_alg);
  }
  tpm_wr_u16(&w, (UINT16)label_len);
  if (label_len) {
    tpm_wr_bytes(&w, label, label_len);
  }
  pcp_put_be32(cmd + 2, w.len);

  BYTE resp[1024];
  UINT32 rlen = sizeof(resp);
  BOOL ok = !w.fail &&
            pcp_tpm_submit(key->provider->tbs_ctx, cmd, w.len, resp, &rlen) &&
            rlen >= 16;
  HeapFree(GetProcessHeap(), 0, cmd);
  if (!ok) {
    return NTE_BAD_DATA_;
  }
  UINT32 param_sz = pcp_be32(resp + 10);
  if (14u + param_sz > rlen || param_sz < 2) {
    return NTE_FAIL;
  }
  UINT16 msg_len = pcp_be16(resp + 14);
  if (2u + msg_len > param_sz) {
    return NTE_FAIL;
  }
  *done = msg_len;
  if (!output) {
    return ERROR_SUCCESS;
  }
  if (capacity < msg_len) {
    return NTE_BUFFER_TOO_SMALL;
  }
  memcpy(output, resp + 16, msg_len);
  return ERROR_SUCCESS;
}

static SECURITY_STATUS save_key(KEY *key)
{
  WCHAR path[MAX_PATH];
  if (!key_path_ex(key->name, key->flags, key->platform, path)) {
    return NTE_INVALID_PARAMETER;
  }

  if (key->platform && key->tpm_pub &&
      (key->tpm_priv || (key->pcp_persistent && key->pcp_handle))) {
    UINT32 priv_len = key->pcp_persistent ? 0u : key->tpm_priv_len;
    UINT32 pub_len = key->tpm_pub_len;
    DWORD blob_size =
      sizeof(UINT32) * 2u + priv_len + pub_len + sizeof(DWORD) +
      (key->pcp_persistent ? sizeof(UINT32) : 0u);
    BYTE *blob = HeapAlloc(GetProcessHeap(), 0, blob_size);
    if (!blob) {
      return NTE_NO_MEMORY;
    }
    BYTE *at = blob;
    memcpy(at, &priv_len, sizeof(priv_len));
    at += sizeof(priv_len);
    memcpy(at, &pub_len, sizeof(pub_len));
    at += sizeof(pub_len);
    if (priv_len) {
      memcpy(at, key->tpm_priv, priv_len);
      at += priv_len;
    }
    memcpy(at, key->tpm_pub, pub_len);
    at += pub_len;
    memcpy(at, &key->pcp_usage_policy, sizeof(DWORD));
    at += sizeof(DWORD);
    if (key->pcp_persistent) {
      UINT32 persistent_handle = key->pcp_handle;
      memcpy(at, &persistent_handle, sizeof(persistent_handle));
    }

    make_directories(path);
    HANDLE file = CreateFileW(
      path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
      nullptr
    );
    KEY_FILE header = {
      PCP_FILE_MAGIC, key->length, key->export_policy, key->key_usage,
      blob_size,
    };
    memcpy(header.algorithm, key->algorithm, sizeof(header.algorithm));
    DWORD written = 0;
    SECURITY_STATUS result = ERROR_SUCCESS;
    if (file == INVALID_HANDLE_VALUE ||
        !WriteFile(file, &header, sizeof(header), &written, nullptr) ||
        !WriteFile(file, blob, blob_size, &written, nullptr) ||
        !WriteFile(
          file, key->name, (DWORD)((wcslen(key->name) + 1) * sizeof(WCHAR)),
          &written, nullptr
        )) {
      result = NTE_PERM;
    }
    if (file != INVALID_HANDLE_VALUE) {
      CloseHandle(file);
    }
    SecureZeroMemory(blob, blob_size);
    HeapFree(GetProcessHeap(), 0, blob);
    return result;
  }

  int index = find_algorithm(key->algorithm);
  ULONG size = 0;
  LONG status = g_bcrypt.export_key
                  ? g_bcrypt.export_key(
                      key->key, nullptr, g_algorithms[index].blob, nullptr, 0,
                      &size, 0
                    )
                  : (LONG)0xC00000BB;
  if (status) {
    return normalize(status);
  }
  BYTE *blob = HeapAlloc(GetProcessHeap(), 0, size);
  if (!blob) {
    return NTE_NO_MEMORY;
  }
  status = g_bcrypt.export_key(
    key->key, nullptr, g_algorithms[index].blob, blob, size, &size, 0
  );
  SECURITY_STATUS result = normalize(status);
  if (!result) {
    make_directories(path);
    HANDLE file = CreateFileW(
      path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
      nullptr
    );
    KEY_FILE header = {
      FILE_MAGIC, key->length, key->export_policy, key->key_usage, size,
    };
    memcpy(header.algorithm, key->algorithm, sizeof(header.algorithm));
    DWORD written;
    if (file == INVALID_HANDLE_VALUE ||
        !WriteFile(file, &header, sizeof(header), &written, nullptr) ||
        !WriteFile(file, blob, size, &written, nullptr) ||
        !WriteFile(
          file, key->name, (DWORD)((wcslen(key->name) + 1) * sizeof(WCHAR)),
          &written, nullptr
        )) {
      result = NTE_PERM;
    }
    if (file != INVALID_HANDLE_VALUE) {
      CloseHandle(file);
    }
  }
  SecureZeroMemory(blob, size);
  HeapFree(GetProcessHeap(), 0, blob);
  return result;
}

static SECURITY_STATUS load_key(KEY *key)
{
  WCHAR path[MAX_PATH];
  if (!key_path_ex(key->name, key->flags, key->platform, path)) {
    return NTE_BAD_KEYSET;
  }
  HANDLE file = CreateFileW(
    path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr
  );
  if (file == INVALID_HANDLE_VALUE) {
    return NTE_BAD_KEYSET;
  }
  KEY_FILE header;
  DWORD read;
  SECURITY_STATUS result = NTE_BAD_KEYSET;
  BYTE *blob = nullptr;
  BOOL valid_magic = FALSE;
  if (ReadFile(file, &header, sizeof(header), &read, nullptr) &&
      read == sizeof(header) &&
      (header.magic == FILE_MAGIC || header.magic == PCP_FILE_MAGIC) &&
      header.blob_size < 0x100000 && find_algorithm(header.algorithm) >= 0) {
    valid_magic = TRUE;
    blob = HeapAlloc(
      GetProcessHeap(), 0, header.blob_size ? header.blob_size : 1
    );
    if (blob && ReadFile(file, blob, header.blob_size, &read, nullptr) &&
        read == header.blob_size) {
      result = ERROR_SUCCESS;
    }
  }
  CloseHandle(file);
  if (!result && valid_magic) {
    memcpy(key->algorithm, header.algorithm, sizeof(key->algorithm));
    key->algorithm[31] = 0;
    key->length = header.length;
    key->export_policy = header.export_policy;
    key->key_usage = header.key_usage;
    if (header.magic == PCP_FILE_MAGIC) {
      if (header.blob_size < sizeof(UINT32) * 2u) {
        result = NTE_BAD_KEYSET;
      }
      else {
        UINT32 priv_len = 0;
        UINT32 pub_len = 0;
        memcpy(&priv_len, blob, sizeof(priv_len));
        memcpy(&pub_len, blob + sizeof(UINT32), sizeof(pub_len));
        if (!pub_len ||
            sizeof(UINT32) * 2u + priv_len + pub_len > header.blob_size) {
          result = NTE_BAD_KEYSET;
        }
        else if (!priv_len) {
          DWORD need =
            sizeof(UINT32) * 2u + pub_len + sizeof(DWORD) + sizeof(UINT32);
          if (need > header.blob_size || !key->provider ||
              !key->provider->tbs_ctx) {
            result = NTE_BAD_KEYSET;
          }
          else {
            UINT32 persistent_handle = 0;
            memcpy(
              &key->pcp_usage_policy,
              blob + sizeof(UINT32) * 2u + pub_len,
              sizeof(DWORD)
            );
            memcpy(
              &persistent_handle,
              blob + sizeof(UINT32) * 2u + pub_len + sizeof(DWORD),
              sizeof(persistent_handle)
            );
            result = pcp_tpm_read_public(
              key->provider->tbs_ctx, persistent_handle, &key->tpm_pub,
              &key->tpm_pub_len, key->tpm_name, &key->tpm_name_len
            );
            if (!result) {
              key->pcp_handle = persistent_handle;
              key->pcp_persistent = TRUE;
              result = pcp_import_public_bcrypt(key);
            }
          }
        }
        else {
          key->tpm_priv = HeapAlloc(GetProcessHeap(), 0, priv_len);
          key->tpm_pub = HeapAlloc(GetProcessHeap(), 0, pub_len);
          if (!key->tpm_priv || !key->tpm_pub) {
            result = NTE_NO_MEMORY;
          }
          else {
            memcpy(key->tpm_priv, blob + sizeof(UINT32) * 2u, priv_len);
            key->tpm_priv_len = priv_len;
            memcpy(
              key->tpm_pub, blob + sizeof(UINT32) * 2u + priv_len, pub_len
            );
            key->tpm_pub_len = pub_len;
            if (sizeof(UINT32) * 2u + priv_len + pub_len + sizeof(DWORD) <=
                header.blob_size) {
              memcpy(
                &key->pcp_usage_policy,
                blob + sizeof(UINT32) * 2u + priv_len + pub_len,
                sizeof(DWORD)
              );
            }
            UINT32 srk = pcp_tpm_ensure_srk(key->provider);
            if (!srk) {
              result = NTE_FAIL;
            }
            else {
              result = pcp_tpm_load_key(key, srk);
              if (!result) {
                result = pcp_import_public_bcrypt(key);
              }
            }
          }
        }
      }
      key->finalized = !result;
    }
    else {
      result = open_algorithm(key->algorithm, &key->alg);
      if (!result) {
        LONG status =
          g_bcrypt.import_pair
            ? g_bcrypt.import_pair(
                key->alg, nullptr,
                g_algorithms[find_algorithm(key->algorithm)].blob, &key->key,
                blob, header.blob_size, 0
              )
            : (LONG)0xC00000BB;
        result = normalize(status);
      }
      key->finalized = !result;
    }
  }
  if (blob) {
    SecureZeroMemory(blob, header.blob_size);
    HeapFree(GetProcessHeap(), 0, blob);
  }
  return result;
}

/* ------------------------------------------------------------------ keys */


/* ------------------------------------------------------------------ the legacy store */

/*
 * a key can also live in a key container of the legacy provider of the same name. the key storage provider writes it
 * there when a key is finalized with NCRYPT_WRITE_KEY_TO_LEGACY_STORE_FLAG and reads it from there when a key is opened
 * with a key spec, through the legacy functions of advapi32, which keep the container.
 */
#define NCRYPT_WRITE_KEY_TO_LEGACY_STORE_FLAG 0x00000200
#define NCRYPT_NO_KEY_VALIDATION 0x00000008
#define NCRYPT_DO_NOT_FINALIZE_FLAG_ 0x00000400
#define LEGACY_AT_KEYEXCHANGE 1
#define LEGACY_AT_SIGNATURE 2
#define LEGACY_CALG_RSA_KEYX 0xA400
#define LEGACY_CALG_RSA_SIGN 0x2400
#define LEGACY_PRIVATEKEYBLOB 7
#define LEGACY_PROV_RSA_FULL 1
#define LEGACY_NEWKEYSET 0x8
#define LEGACY_DELETEKEYSET 0x10
#define LEGACY_MACHINE_KEYSET 0x20
#define LEGACY_SILENT 0x40
#define LEGACY_EXPORTABLE 0x1
#define RSA_FULLPRIVATE_MAGIC 0x33415352
#define RSA_LEGACY_MAGIC 0x32415352

static struct {
    BOOL (WINAPI *acquire)(ULONG_PTR *, LPCWSTR, LPCWSTR, DWORD, DWORD);
    BOOL (WINAPI *release)(ULONG_PTR, DWORD);
    BOOL (WINAPI *import_key)(ULONG_PTR, const BYTE *, DWORD, ULONG_PTR, DWORD, ULONG_PTR *);
    BOOL (WINAPI *get_user_key)(ULONG_PTR, DWORD, ULONG_PTR *);
    BOOL (WINAPI *export_key)(ULONG_PTR, ULONG_PTR, DWORD, DWORD, BYTE *, DWORD *);
    BOOL (WINAPI *destroy_key)(ULONG_PTR);
} g_legacy;

static INIT_ONCE g_legacy_once = INIT_ONCE_STATIC_INIT;

static BOOL WINAPI load_legacy(INIT_ONCE *once, void *param, void **context)
{
    HMODULE module = LoadLibraryW(L"advapi32.dll");
    if (!module)
        return TRUE;
    g_legacy.acquire = (void *)GetProcAddress(module, "CryptAcquireContextW");
    g_legacy.release = (void *)GetProcAddress(module, "CryptReleaseContext");
    g_legacy.import_key = (void *)GetProcAddress(module, "CryptImportKey");
    g_legacy.get_user_key = (void *)GetProcAddress(module, "CryptGetUserKey");
    g_legacy.export_key = (void *)GetProcAddress(module, "CryptExportKey");
    g_legacy.destroy_key = (void *)GetProcAddress(module, "CryptDestroyKey");
    return TRUE;
}

static BOOL legacy_available(void)
{
    InitOnceExecuteOnce(&g_legacy_once, load_legacy, nullptr, nullptr);
    return g_legacy.acquire && g_legacy.release && g_legacy.import_key && g_legacy.get_user_key && g_legacy.export_key &&
           g_legacy.destroy_key;
}

static void copy_reversed(BYTE *to, const BYTE *from, ULONG n)
{
    for (ULONG i = 0; i < n; i++)
        to[i] = from[n - 1 - i];
}

/* the private blob of the legacy provider from the big endian one of cng, or NULL when the key is not an rsa pair. */
static BYTE *legacy_from_cng(const BYTE *blob, ULONG size, DWORD spec, ULONG *out_size)
{
    if (size < 24)
        return nullptr;
    const ULONG *h = (const ULONG *)blob;
    ULONG bits = h[1], exp = h[2], mod = h[3], p = h[4], q = h[5];
    if (h[0] != RSA_FULLPRIVATE_MAGIC || exp == 0 || exp > 4 || p != q || mod != (bits + 7) / 8 || p * 2 != mod ||
        size != 24 + exp + mod * 2 + p * 5)
        return nullptr;
    ULONG total = 8 + 12 + mod * 2 + p * 5;
    BYTE *out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!out)
        return nullptr;
    out[0] = LEGACY_PRIVATEKEYBLOB;
    out[1] = 2;
    *(ULONG *)(out + 4) = spec == LEGACY_AT_SIGNATURE ? LEGACY_CALG_RSA_SIGN : LEGACY_CALG_RSA_KEYX;
    *(ULONG *)(out + 8) = RSA_LEGACY_MAGIC;
    *(ULONG *)(out + 12) = bits;
    ULONG exponent = 0;
    for (ULONG i = 0; i < exp; i++)
        exponent = exponent << 8 | blob[24 + i];
    *(ULONG *)(out + 16) = exponent;
    const BYTE *from = blob + 24 + exp;
    BYTE *to = out + 20;
    /* modulus, the two primes, the two exponents and the coefficient, then the private exponent. */
    ULONG lengths[] = {mod, p, p, p, p, p, mod};
    for (int i = 0; i < 7; i++) {
        copy_reversed(to, from, lengths[i]);
        to += lengths[i];
        from += lengths[i];
    }
    *out_size = total;
    return out;
}

/* the cng blob of an rsa pair from the legacy private blob. */
static BYTE *cng_from_legacy(const BYTE *blob, ULONG size, ULONG *out_size)
{
    if (size < 20 || blob[0] != LEGACY_PRIVATEKEYBLOB || *(const ULONG *)(blob + 8) != RSA_LEGACY_MAGIC)
        return nullptr;
    ULONG bits = *(const ULONG *)(blob + 12), exponent = *(const ULONG *)(blob + 16);
    ULONG mod = (bits + 7) / 8, p = mod / 2;
    if (bits < 256 || bits > 16384 || bits % 16 || size != 20 + mod * 2 + p * 5)
        return nullptr;
    ULONG total = 24 + 4 + mod * 2 + p * 5;
    BYTE *out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!out)
        return nullptr;
    ULONG *h = (ULONG *)out;
    h[0] = RSA_FULLPRIVATE_MAGIC;
    h[1] = bits;
    h[2] = 4;
    h[3] = mod;
    h[4] = p;
    h[5] = p;
    BYTE *to = out + 24;
    to[0] = (BYTE)(exponent >> 24);
    to[1] = (BYTE)(exponent >> 16);
    to[2] = (BYTE)(exponent >> 8);
    to[3] = (BYTE)exponent;
    to += 4;
    const BYTE *from = blob + 20;
    ULONG lengths[] = {mod, p, p, p, p, p, mod};
    for (int i = 0; i < 7; i++) {
        copy_reversed(to, from, lengths[i]);
        to += lengths[i];
        from += lengths[i];
    }
    *out_size = total;
    return out;
}

static DWORD legacy_context_flags(const KEY *key, DWORD extra)
{
    return extra | LEGACY_SILENT | ((key->flags & NCRYPT_MACHINE_KEY_FLAG) ? LEGACY_MACHINE_KEYSET : 0);
}

/* writes the finalized key into the container of its name in the legacy store. */
static SECURITY_STATUS legacy_write(KEY *key)
{
    if (!legacy_available())
        return NTE_NOT_SUPPORTED;
    int index = find_algorithm(key->algorithm);
    if (index != 0 || !key->name)
        return NTE_NOT_SUPPORTED;
    ULONG size = 0;
    if (!g_bcrypt.export_key || normalize(g_bcrypt.export_key(key->key, nullptr, g_algorithms[index].blob, nullptr, 0, &size, 0)))
        return NTE_NOT_SUPPORTED;
    BYTE *cng = HeapAlloc(GetProcessHeap(), 0, size);
    if (!cng)
        return NTE_NO_MEMORY;
    SECURITY_STATUS result = normalize(g_bcrypt.export_key(key->key, nullptr, g_algorithms[index].blob, cng, size, &size, 0));
    ULONG legacy_size = 0;
    BYTE *legacy = result ? nullptr : legacy_from_cng(cng, size, key->legacy_spec, &legacy_size);
    SecureZeroMemory(cng, size);
    HeapFree(GetProcessHeap(), 0, cng);
    if (!result && !legacy)
        result = NTE_BAD_DATA_;
    if (!result) {
        ULONG_PTR provider = 0;
        if (!g_legacy.acquire(&provider, key->name, nullptr, LEGACY_PROV_RSA_FULL, legacy_context_flags(key, LEGACY_NEWKEYSET)) &&
            ((SECURITY_STATUS)GetLastError() != NTE_EXISTS ||
             !g_legacy.acquire(&provider, key->name, nullptr, LEGACY_PROV_RSA_FULL, legacy_context_flags(key, 0))))
            result = GetLastError();
        if (!result) {
            ULONG_PTR imported = 0;
            if (g_legacy.import_key(provider, legacy, legacy_size, 0, LEGACY_EXPORTABLE, &imported))
                g_legacy.destroy_key(imported);
            else
                result = GetLastError();
            g_legacy.release(provider, 0);
        }
    }
    if (legacy) {
        SecureZeroMemory(legacy, legacy_size);
        HeapFree(GetProcessHeap(), 0, legacy);
    }
    return result;
}

/* the key of a container of the legacy store, as a key of this provider. */
/*
 * the private blob a container of the legacy store keeps for a key spec, read from its file as the key storage provider
 * of windows reads the files of capi: a key that cannot be exported is still the container's. the layout and the name
 * of the file are those of the containers of advapi32.
 */
#define CONTAINER_MAGIC_ 0x4B53494D
typedef struct {
    DWORD magic;
    WCHAR name[MAX_PATH];
    DWORD exportable[2];
    DWORD size[2];
} CONTAINER_HEADER;

static BYTE *container_blob(const KEY *key, DWORD spec, DWORD *size)
{
    WCHAR base[MAX_PATH], path[MAX_PATH];
    BOOL machine = (key->flags & NCRYPT_MACHINE_KEY_FLAG) != 0;
    DWORD n = machine ? GetEnvironmentVariableW(L"ProgramData", base, MAX_PATH) : user_appdata(base, MAX_PATH);
    if (!n || n >= MAX_PATH - 80)
        return nullptr;
    ULONG64 a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
    for (LPCWSTR c = key->name; *c; c++) {
        WCHAR w = towupper(*c);
        a = (a ^ (w & 0xff)) * 0x100000001b3ull;
        a = (a ^ (w >> 8)) * 0x100000001b3ull;
        b = (b ^ (w >> 8)) * 0x100000001b3ull;
        b = (b ^ (w & 0xff)) * 0x100000001b3ull;
    }
    _snwprintf(path, MAX_PATH, L"%ls\\Microsoft\\Crypto\\RSA\\%ls\\%016llx%016llx", base, machine ? L"MachineKeys" : L"Keys",
               a, b);
    path[MAX_PATH - 1] = 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return nullptr;
    CONTAINER_HEADER h;
    DWORD read;
    BYTE *blob = nullptr;
    int slot = spec == LEGACY_AT_KEYEXCHANGE ? 0 : 1;
    if (ReadFile(file, &h, sizeof(h), &read, nullptr) && read == sizeof(h) && h.magic == CONTAINER_MAGIC_ &&
        h.size[0] < 0x100000 && h.size[1] < 0x100000 && h.size[slot]) {
        /* the blobs end the file; the header before them holds the pointers of advapi32, of the size of its process. */
        LARGE_INTEGER file_size = {};
        GetFileSizeEx(file, &file_size);
        LARGE_INTEGER at = {.QuadPart = file_size.QuadPart - h.size[0] - h.size[1] + (slot ? h.size[0] : 0)};
        blob = HeapAlloc(GetProcessHeap(), 0, h.size[slot]);
        if (blob && (!SetFilePointerEx(file, at, nullptr, FILE_BEGIN) ||
                     !ReadFile(file, blob, h.size[slot], &read, nullptr) || read != h.size[slot])) {
            HeapFree(GetProcessHeap(), 0, blob);
            blob = nullptr;
        }
        if (blob)
            *size = h.size[slot];
    }
    CloseHandle(file);
    return blob;
}

static SECURITY_STATUS legacy_read(KEY *key, DWORD spec)
{
    if (!legacy_available())
        return NTE_NOT_SUPPORTED;
    ULONG_PTR provider = 0, user = 0;
    if (!g_legacy.acquire(&provider, key->name, nullptr, LEGACY_PROV_RSA_FULL, legacy_context_flags(key, 0)))
        return NTE_BAD_KEYSET;
    SECURITY_STATUS result = NTE_BAD_KEYSET;
    BYTE *legacy = nullptr, *cng = nullptr;
    DWORD size = 0;
    if (g_legacy.get_user_key(provider, spec, &user)) {
        result = NTE_NOT_SUPPORTED;
        BOOL exported = g_legacy.export_key(user, 0, LEGACY_PRIVATEKEYBLOB, 0, nullptr, &size) && size &&
                        (legacy = HeapAlloc(GetProcessHeap(), 0, size)) &&
                        g_legacy.export_key(user, 0, LEGACY_PRIVATEKEYBLOB, 0, legacy, &size);
        if (!exported) {
            if (legacy)
                HeapFree(GetProcessHeap(), 0, legacy);
            size = 0;
            legacy = container_blob(key, spec, &size);
        }
        if (legacy) {
            ULONG cng_size = 0;
            cng = cng_from_legacy(legacy, size, &cng_size);
            result = NTE_BAD_DATA_;
            if (cng) {
                memcpy(key->algorithm, L"RSA", sizeof(L"RSA"));
                key->length = ((const ULONG *)cng)[1];
                key->export_policy = exported ? NCRYPT_ALLOW_EXPORT_FLAG | NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG : 0;
                key->key_usage = 3;
                result = open_algorithm(key->algorithm, &key->alg);
                if (!result)
                    result = normalize(g_bcrypt.import_pair
                                           ? g_bcrypt.import_pair(key->alg, nullptr, g_algorithms[0].blob, &key->key, cng,
                                                                  cng_size, 0)
                                           : (LONG)0xC00000BB);
                if (!result) {
                    key->finalized = TRUE;
                    key->legacy_spec = spec;
                    key->from_legacy = TRUE;
                }
                SecureZeroMemory(cng, cng_size);
                HeapFree(GetProcessHeap(), 0, cng);
            }
        }
        if (legacy) {
            SecureZeroMemory(legacy, size);
            HeapFree(GetProcessHeap(), 0, legacy);
        }
        g_legacy.destroy_key(user);
    }
    g_legacy.release(provider, 0);
    return result;
}

static void legacy_delete(KEY *key)
{
    ULONG_PTR provider = 0;
    if (legacy_available() && key->name)
        g_legacy.acquire(&provider, key->name, nullptr, LEGACY_PROV_RSA_FULL, legacy_context_flags(key, LEGACY_DELETEKEYSET));
}

SECURITY_STATUS WINAPI NCryptCreatePersistedKey(NCRYPT_PROV_HANDLE handle, NCRYPT_KEY_HANDLE *out, LPCWSTR algorithm,
                                                LPCWSTR name, DWORD spec, DWORD flags)
{
    if (!out)
        return NTE_INVALID_PARAMETER;
    PROVIDER *provider = find_object(handle, PROVIDER_MAGIC);
    if (!provider)
        return NTE_INVALID_HANDLE;
    *out = 0;
    if (!algorithm)
        return NTE_INVALID_PARAMETER;
    if (flags & ~(NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG | NCRYPT_SILENT_FLAG))
        return NTE_BAD_FLAGS;
    if (spec != 0 && spec != LEGACY_AT_KEYEXCHANGE && spec != LEGACY_AT_SIGNATURE)
        return NTE_INVALID_PARAMETER;
    int index = find_algorithm(algorithm);
    if (index < 0)
        return NTE_NOT_SUPPORTED;
    WCHAR path[MAX_PATH];
    if (name && key_path_ex(name, flags, provider->platform, path) &&
        !(flags & NCRYPT_OVERWRITE_KEY_FLAG) &&
        GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        return NTE_EXISTS;
    KEY *key = new_object(KEY_MAGIC, sizeof(*key));
    if (!key)
        return NTE_NO_MEMORY;
    attach_provider(key, provider);
    memcpy(key->algorithm, g_algorithms[index].name, (wcslen(g_algorithms[index].name) + 1) * sizeof(WCHAR));
    key->length = g_algorithms[index].length;
    key->flags = flags;
    key->legacy_spec = spec;
    SECURITY_STATUS status = open_algorithm(algorithm, &key->alg);
    if (!status && name) {
        SIZE_T size = (wcslen(name) + 1) * sizeof(WCHAR);
        key->name = HeapAlloc(GetProcessHeap(), 0, size);
        if (key->name)
            memcpy(key->name, name, size);
        else
            status = NTE_NO_MEMORY;
    }
    if (status) {
        close_key(key);
        return status;
    }
    *out = (NCRYPT_KEY_HANDLE)key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptFinalizeKey(NCRYPT_KEY_HANDLE handle, DWORD flags)
{
    KEY *key = find_object(handle, KEY_MAGIC);
    if (!key)
        return NTE_INVALID_HANDLE;
    if (key->pcp_persistent)
        return TPM_E_KEY_ALREADY_FINALIZED;
    if (key->finalized)
        return NTE_BAD_KEY_STATE;
    if (flags & ~(NCRYPT_WRITE_KEY_TO_LEGACY_STORE_FLAG | NCRYPT_SILENT_FLAG | NCRYPT_NO_KEY_VALIDATION))
        return NTE_BAD_FLAGS;
    if ((flags & NCRYPT_WRITE_KEY_TO_LEGACY_STORE_FLAG) && (!key->legacy_spec || !key->name))
        return NTE_INVALID_PARAMETER;
    if (!g_bcrypt.generate || !g_bcrypt.finalize)
        return NTE_NOT_SUPPORTED;
    SECURITY_STATUS status = ERROR_SUCCESS;
    if (!key->imported) {
        if (key->platform && key->provider && key->provider->tbs_ctx) {
            UINT32 srk = pcp_tpm_ensure_srk(key->provider);
            status = srk ? pcp_tpm_create_key(key, srk) : NTE_FAIL;
            if (!status) {
                status = pcp_tpm_load_key(key, srk);
            }
            if (!status) {
                status = pcp_import_public_bcrypt(key);
            }
        }
        else {
            status = normalize(g_bcrypt.generate(key->alg, &key->key, key->length, 0));
            if (!status)
                status = normalize(g_bcrypt.finalize(key->key, 0));
        }
    }
    if (!status && key->name)
        status = save_key(key);
    if (!status && (flags & NCRYPT_WRITE_KEY_TO_LEGACY_STORE_FLAG))
        status = legacy_write(key);
    if (status && key->key && !key->imported) {
        g_bcrypt.destroy(key->key);
        key->key = nullptr;
    }
    if (status && key->pcp_handle && !key->pcp_persistent &&
        (key->pcp_handle & 0xFF000000u) != 0x81000000u &&
        key->provider && key->provider->tbs_ctx) {
        pcp_tpm_flush(key->provider->tbs_ctx, key->pcp_handle);
        key->pcp_handle = 0;
    }
    key->finalized = !status;
    return status;
}

SECURITY_STATUS WINAPI NCryptOpenKey(NCRYPT_PROV_HANDLE handle, NCRYPT_KEY_HANDLE *out, LPCWSTR name, DWORD spec,
                                     DWORD flags)
{
    if (!out)
        return NTE_INVALID_PARAMETER;
    PROVIDER *provider = find_object(handle, PROVIDER_MAGIC);
    if (!provider)
        return NTE_INVALID_HANDLE;
    *out = 0;
    if (!name)
        return NTE_INVALID_PARAMETER;
    KEY *key = new_object(KEY_MAGIC, sizeof(*key));
    if (!key)
        return NTE_NO_MEMORY;
    attach_provider(key, provider);
    key->flags = flags & NCRYPT_MACHINE_KEY_FLAG;
    SIZE_T size = (wcslen(name) + 1) * sizeof(WCHAR);
    key->name = HeapAlloc(GetProcessHeap(), 0, size);
    SECURITY_STATUS status = key->name ? ERROR_SUCCESS : NTE_NO_MEMORY;
    if (!status && spec != 0 && spec != LEGACY_AT_KEYEXCHANGE && spec != LEGACY_AT_SIGNATURE)
        status = NTE_INVALID_PARAMETER;
    if (!status) {
        memcpy(key->name, name, size);
        status = spec ? legacy_read(key, spec) : load_key(key);
    }
    if (status) {
        close_key(key);
        return status;
    }
    *out = (NCRYPT_KEY_HANDLE)key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptDeleteKey(NCRYPT_KEY_HANDLE handle, DWORD flags)
{
    KEY *key = find_object(handle, KEY_MAGIC);
    if (!key)
        return NTE_INVALID_HANDLE;
    WCHAR path[MAX_PATH];
    if (key->from_legacy)
        legacy_delete(key);
    else if (key->name && key_path_ex(key->name, key->flags, key->platform, path) &&
             !DeleteFileW(path) && GetLastError() != ERROR_FILE_NOT_FOUND)
        return NTE_PERM;
    close_key(key);
    return ERROR_SUCCESS;
}

typedef struct {
    LPWSTR name;
    DWORD flags;
} KEY_ENUM;

/* the keys of this store, one per call, NTE_NO_MORE_ITEMS after the last. */
SECURITY_STATUS WINAPI NCryptEnumKeys(NCRYPT_PROV_HANDLE handle, LPCWSTR scope, NCryptKeyName **out, PVOID *state,
                                      DWORD flags)
{
    PROVIDER *provider = find_object(handle, PROVIDER_MAGIC);
    if (!provider)
        return NTE_INVALID_HANDLE;
    if (!out || !state)
        return NTE_INVALID_PARAMETER;
    *out = nullptr;
    WCHAR pattern[MAX_PATH];
    if (!key_path_ex(L"", flags, provider->platform, pattern) ||
        wcslen(pattern) + 2 >= MAX_PATH)
        return NTE_NO_MORE_ITEMS;
    pattern[wcslen(pattern) + 1] = 0;
    pattern[wcslen(pattern)] = '*';
    /* the state is a block of the heap that the caller frees, holding how far the listing went. */
    ULONG_PTR index = *state ? *(ULONG_PTR *)*state : 0, n = 0;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(pattern, &data);
    if (find == INVALID_HANDLE_VALUE)
        return NTE_NO_MORE_ITEMS;
    SECURITY_STATUS status = NTE_NO_MORE_ITEMS;
    do {
        if (n++ != index)
            continue;
        LPCWSTR hex = data.cFileName + 5;
        SIZE_T length = wcslen(hex) / 4;
        WCHAR stored[MAX_PATH];
        BOOL named_by_file = data.cFileName[0] == 'x';
        if (named_by_file) {
            /* the name of a hashed file is at its end. */
            WCHAR full[MAX_PATH];
            wcscpy(full, pattern);
            full[wcslen(full) - 1] = 0;
            if (wcslen(full) + wcslen(data.cFileName) + 1 >= MAX_PATH)
                continue;
            wcscat(full, data.cFileName);
            HANDLE named = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            KEY_FILE head;
            DWORD got = 0;
            stored[0] = 0;
            if (named != INVALID_HANDLE_VALUE) {
                if (ReadFile(named, &head, sizeof(head), &got, nullptr) && got == sizeof(head) &&
                    SetFilePointer(named, head.blob_size, nullptr, FILE_CURRENT) != INVALID_SET_FILE_POINTER)
                    ReadFile(named, stored, sizeof(stored) - sizeof(WCHAR), &got, nullptr);
                CloseHandle(named);
            }
            stored[MAX_PATH - 1] = 0;
            if (!stored[0])
                continue;
            length = wcslen(stored);
        }
        NCryptKeyName *entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*entry) + (length + 1) * 2 +
                                                                                 32 * sizeof(WCHAR));
        if (!entry) {
            status = NTE_NO_MEMORY;
            break;
        }
        entry->pszName = (LPWSTR)(entry + 1);
        for (SIZE_T i = 0; i < length; i++) {
            WCHAR c = 0;
            if (named_by_file) {
                c = stored[i];
            } else {
                for (int j = 0; j < 4; j++) {
                    WCHAR d = hex[i * 4 + j];
                    c = (WCHAR)(c << 4 | (d >= 'a' ? d - 'a' + 10 : d - '0'));
                }
            }
            entry->pszName[i] = c;
        }
        entry->pszAlgid = entry->pszName + length + 1;
        KEY probe = {.name = entry->pszName, .flags = flags & NCRYPT_MACHINE_KEY_FLAG};
        WCHAR path[MAX_PATH];
        HANDLE file = key_path_ex(probe.name, probe.flags, provider->platform, path)
                          ? CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)
                          : INVALID_HANDLE_VALUE;
        KEY_FILE header = {0};
        DWORD read;
        if (file != INVALID_HANDLE_VALUE) {
            ReadFile(file, &header, sizeof(header), &read, nullptr);
            CloseHandle(file);
        }
        memcpy(entry->pszAlgid, header.algorithm, sizeof(header.algorithm));
        entry->pszAlgid[31] = 0;
        entry->dwFlags = flags & NCRYPT_MACHINE_KEY_FLAG;
        if (!*state && !(*state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ULONG_PTR)))) {
            HeapFree(GetProcessHeap(), 0, entry);
            status = NTE_NO_MEMORY;
            break;
        }
        *(ULONG_PTR *)*state = index + 1;
        *out = entry;
        status = ERROR_SUCCESS;
        break;
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return status;
}

/* ------------------------------------------------------------------ properties */

static SECURITY_STATUS give(const void *value, DWORD size, PBYTE output, DWORD capacity, DWORD *result)
{
    if (!result)
        return NTE_INVALID_PARAMETER;
    *result = size;
    if (!output)
        return ERROR_SUCCESS;
    if (capacity < size)
        return NTE_BUFFER_TOO_SMALL;
    memcpy(output, value, size);
    return ERROR_SUCCESS;
}

static SECURITY_STATUS give_string(LPCWSTR value, PBYTE output, DWORD capacity, DWORD *result)
{
    return give(value, (DWORD)(wcslen(value) + 1) * sizeof(WCHAR), output, capacity, result);
}

SECURITY_STATUS WINAPI NCryptGetProperty(NCRYPT_HANDLE handle, LPCWSTR property, PBYTE output, DWORD size,
                                         DWORD *result, DWORD flags)
{
    OBJECT *object = find_object(handle, 0);
    if (!object || object->magic == SECRET_MAGIC)
        return NTE_INVALID_HANDLE;
    if (!property || !result)
        return NTE_INVALID_PARAMETER;
    DWORD value;
    if (object->magic == PROVIDER_MAGIC) {
        PROVIDER *provider = (PROVIDER *)object;
        if (!wcscmp(property, NCRYPT_NAME_PROPERTY)) {
            LPCWSTR pname = provider->platform ? MS_PLATFORM_CRYPTO_PROVIDER
                                               : MS_KEY_STORAGE_PROVIDER;
            return give_string(pname, output, size, result);
        }
        if (!wcscmp(property, NCRYPT_IMPL_TYPE_PROPERTY)) {
            value = provider->platform ? NCRYPT_IMPL_HARDWARE_FLAG
                                       : NCRYPT_IMPL_SOFTWARE_FLAG;
            return give(&value, sizeof(value), output, size, result);
        }
        if (!provider->platform)
            return NTE_NOT_SUPPORTED;
        if (!wcscmp(property, L"PCP_PLATFORM_TYPE"))
            return give_string(provider->platform_type, output, size, result);
        if (!wcscmp(property, L"PCP_PROVIDER_VERSION")) {
            value = provider->tpm_version == 2 ? 2u : 1u;
            return give(&value, sizeof(value), output, size, result);
        }
        if (!wcscmp(property, L"PCP_PLATFORMHANDLE"))
            return give(&provider->tbs_ctx, sizeof(provider->tbs_ctx), output,
                        size, result);
        if (!wcscmp(property, L"PCP_TPM_MANUFACTURER_ID"))
            return give(&provider->tpm_mfr, sizeof(DWORD), output, size,
                        result);
        if (!wcscmp(property, L"PCP_TPM_FW_VERSION")) {
            UINT64 fw = ((UINT64)provider->tpm_fw1 << 32) | provider->tpm_fw2;
            return give(&fw, sizeof(fw), output, size, result);
        }
        if (!wcscmp(property, L"PCP_EKPUB")) {
            BYTE blob[600];
            DWORD blen = 0;
            if (pcp_tpm_read_or_create_ek_pub(provider, blob, sizeof(blob),
                                              &blen)) {
              return give(blob, blen, output, size, result);
            }
            BYTE *reg_blob = nullptr;
            if (pcp_reg_read_binary(
                    L"System\\CurrentControlSet\\Services\\TPM\\WMI\\Endorsement",
                    L"EKPub", &reg_blob, &blen)) {
                SECURITY_STATUS st = give(reg_blob, blen, output, size, result);
                HeapFree(GetProcessHeap(), 0, reg_blob);
                return st;
            }
            return NTE_NOT_FOUND;
        }
        if (!wcscmp(property, L"PCP_SRKPUB")) {
            UINT32 srk = pcp_tpm_ensure_srk(provider);
            BYTE blob[600];
            DWORD blen = 0;
            if (srk &&
                pcp_tpm_read_rsa_pub(provider->tbs_ctx, srk, blob,
                                     sizeof(blob), &blen)) {
              return give(blob, blen, output, size, result);
            }
            return NTE_NOT_FOUND;
        }
        if (!wcscmp(property, L"PCP_EKCERT") ||
            !wcscmp(property, L"PCP_EKNVCERT")) {
            BYTE *cert = nullptr;
            DWORD clen = 0;
            if (pcp_tpm_read_ek_cert(provider->tbs_ctx, &cert, &clen) ||
                pcp_reg_read_binary(
                    L"System\\CurrentControlSet\\Services\\TPM\\WMI\\Endorsement",
                    L"EKCert", &cert, &clen)) {
                SECURITY_STATUS st = give(cert, clen, output, size, result);
                HeapFree(GetProcessHeap(), 0, cert);
                return st;
            }
            return NTE_NOT_FOUND;
        }
        if (!wcscmp(property, L"PCP_PCRTABLE")) {
            BYTE pcrs[768];
            if (!pcp_tpm_read_pcrs(provider->tbs_ctx, pcrs))
                return NTE_FAIL;
            return give(pcrs, sizeof(pcrs), output, size, result);
        }
        return NTE_NOT_SUPPORTED;
    }
    KEY *key = (KEY *)object;
    int index = find_algorithm(key->algorithm);
    if (!wcscmp(property, NCRYPT_ALGORITHM_PROPERTY))
        return give_string(key->algorithm, output, size, result);
    if (!wcscmp(property, NCRYPT_ALGORITHM_GROUP_PROPERTY))
        return give_string(index >= 0 ? g_algorithms[index].group : L"", output, size, result);
    if (!wcscmp(property, NCRYPT_NAME_PROPERTY) || !wcscmp(property, NCRYPT_UNIQUE_NAME_PROPERTY)) {
        if (!key->name)
            return NTE_NOT_FOUND;
        return give_string(key->name, output, size, result);
    }
    if (!wcscmp(property, NCRYPT_LENGTH_PROPERTY))
        return give(&key->length, sizeof(DWORD), output, size, result);
    if (!wcscmp(property, NCRYPT_EXPORT_POLICY_PROPERTY))
        return give(&key->export_policy, sizeof(DWORD), output, size, result);
    if (!wcscmp(property, NCRYPT_KEY_USAGE_PROPERTY))
        return give(&key->key_usage, sizeof(DWORD), output, size, result);
    if (!wcscmp(property, NCRYPT_KEY_TYPE_PROPERTY)) {
        value = key->flags & NCRYPT_MACHINE_KEY_FLAG ? 1 : 0;
        return give(&value, sizeof(value), output, size, result);
    }
    if (!wcscmp(property, NCRYPT_IMPL_TYPE_PROPERTY)) {
        value = key->platform ? NCRYPT_IMPL_HARDWARE_FLAG
                              : NCRYPT_IMPL_SOFTWARE_FLAG;
        return give(&value, sizeof(value), output, size, result);
    }
    if (!wcscmp(property, NCRYPT_PROVIDER_HANDLE_PROPERTY)) {
        NCRYPT_PROV_HANDLE provider = (NCRYPT_PROV_HANDLE)key->provider;
        return give(&provider, sizeof(provider), output, size, result);
    }
    if (key->platform) {
        if (!wcscmp(property, L"PCP_KEY_USAGE_POLICY"))
            return give(&key->pcp_usage_policy, sizeof(DWORD), output, size,
                        result);
        if (!wcscmp(property, L"PCP_PLATFORMHANDLE"))
            return give(&key->pcp_handle, sizeof(UINT32), output, size,
                        result);
        if (!wcscmp(property, L"PCP_TPM2BNAME") && key->finalized) {
          BYTE name_buf[66];
          DWORD name_len = 0;
          if (!pcp_key_tpm_name(key, name_buf, &name_len)) {
            return NTE_NOT_FOUND;
          }
          return give(name_buf, name_len, output, size, result);
        }
        if (!wcscmp(property, L"PCP_TPM_PUBLIC_KEY_BLOB") &&
            key->finalized && key->tpm_pub && key->tpm_pub_len) {
          DWORD total = 2u + key->tpm_pub_len;
          *result = total;
          if (!output) {
            return ERROR_SUCCESS;
          }
          if (size < total) {
            return NTE_BUFFER_TOO_SMALL;
          }
          pcp_put_be16(output, (UINT16)key->tpm_pub_len);
          memcpy(output + 2, key->tpm_pub, key->tpm_pub_len);
          return ERROR_SUCCESS;
        }
        if ((!wcscmp(property, L"PCP_PUBLIC_KEY_BLOB") ||
             !wcscmp(property, L"PCP_TPM_PUBLIC_KEY_BLOB")) &&
            key->finalized && key->key && g_bcrypt.export_key) {
          LPCWSTR pub_type = !wcscmp(key->algorithm, L"RSA")
                               ? L"RSAPUBLICBLOB"
                               : L"ECCPUBLICBLOB";
          ULONG done = 0;
          SECURITY_STATUS st = normalize(g_bcrypt.export_key(
            key->key, nullptr, pub_type, output, size, &done, 0
          ));
          *result = done;
          return st;
        }
    }
    return NTE_NOT_SUPPORTED;
}

/* only creation properties can be set, and only until the key is finalized. */
SECURITY_STATUS WINAPI NCryptSetProperty(NCRYPT_HANDLE handle, LPCWSTR property, PBYTE input, DWORD size,
                                         DWORD flags)
{
    OBJECT *object = find_object(handle, 0);
    if (!object || object->magic == SECRET_MAGIC)
        return NTE_INVALID_HANDLE;
    if (!property || (!input && size))
        return NTE_INVALID_PARAMETER;
    if (object->magic == PROVIDER_MAGIC) {
        PROVIDER *provider = (PROVIDER *)object;
        if (provider->platform &&
            (!wcscmp(property, L"PCP_USAGEAUTH") ||
             !wcscmp(property, L"PCP_ALTERNATE_KEY_STORAGE_LOCATION")))
            return ERROR_SUCCESS;
        return NTE_NOT_SUPPORTED;
    }
    KEY *key = (KEY *)object;
    DWORD *target = nullptr;
    if (!wcscmp(property, NCRYPT_LENGTH_PROPERTY))
        target = &key->length;
    else if (!wcscmp(property, NCRYPT_EXPORT_POLICY_PROPERTY))
        target = &key->export_policy;
    else if (!wcscmp(property, NCRYPT_KEY_USAGE_PROPERTY))
        target = &key->key_usage;
    else if (key->platform && !wcscmp(property, L"PCP_KEY_USAGE_POLICY"))
        target = &key->pcp_usage_policy;
    else if (key->platform && !wcscmp(property, L"PCP_USAGEAUTH")) {
      if (size > sizeof(key->pcp_auth)) {
        return NTE_INVALID_PARAMETER;
      }
      if (size) {
        memcpy(key->pcp_auth, input, size);
      }
      key->pcp_auth_len = size;
      return ERROR_SUCCESS;
    }
    else if (key->platform &&
             (!wcscmp(property, L"PCP_PCRSELECTION") ||
              !wcscmp(property, L"PCP_ALTERNATE_KEY_STORAGE_LOCATION"))) {
      return ERROR_SUCCESS;
    }
    else
        return NTE_NOT_SUPPORTED;
    if (size != sizeof(DWORD))
        return NTE_INVALID_PARAMETER;
    if (key->finalized)
        return NTE_PERM;
    memcpy(target, input, sizeof(DWORD));
    return ERROR_SUCCESS;
}

/* ------------------------------------------------------------------ operations */

static KEY *usable_key(NCRYPT_KEY_HANDLE handle, SECURITY_STATUS *status)
{
    KEY *key = find_object(handle, KEY_MAGIC);
    *status = !key ? NTE_INVALID_HANDLE : !key->finalized ? NTE_BAD_KEY_STATE : ERROR_SUCCESS;
    return *status ? nullptr : key;
}

static BOOL private_blob(LPCWSTR type)
{
    return !wcscmp(type, L"RSAPRIVATEBLOB") || !wcscmp(type, L"RSAFULLPRIVATEBLOB") ||
           !wcscmp(type, L"ECCPRIVATEBLOB") || !wcscmp(type, L"DSAPRIVATEBLOB") || !wcscmp(type, L"DHPRIVATEBLOB") ||
           !wcscmp(type, L"PKCS8_PRIVATEKEY");
}

static SECURITY_STATUS pcp_export_opaque_key(
  KEY *key,
  PBYTE output,
  DWORD size,
  DWORD *result,
  DWORD flags
)
{
  if (flags) {
    return NTE_BAD_FLAGS;
  }
  if (!output && size) {
    return NTE_INVALID_PARAMETER;
  }
  if (!key->tpm_pub || !key->tpm_pub_len || key->tpm_pub_len > 0xFFFFu) {
    return NTE_NOT_SUPPORTED;
  }
  if (!key->pcp_persistent &&
      (!key->tpm_priv || !key->tpm_priv_len || key->tpm_priv_len > 0xFFFFu)) {
    return NTE_NOT_SUPPORTED;
  }

  DWORD cb_pub = 2u + key->tpm_pub_len;
  DWORD cb_priv = key->pcp_persistent ? 0u : (2u + key->tpm_priv_len);
  DWORD cb_pol = 4u;
  BYTE name_buf[66];
  DWORD name_len = 0;
  DWORD cb_pcr_digest = 0;
  if (key->pcp_persistent) {
    if (!key->pcp_handle || !pcp_key_tpm_name(key, name_buf, &name_len) ||
        !name_len) {
      return NTE_FAIL;
    }
    cb_pcr_digest = 4u + 2u + name_len;
  }

  DWORD total =
    (DWORD)sizeof(PCP_20_KEY_BLOB) + cb_pub + cb_priv + cb_pol + cb_pcr_digest;
  *result = total;
  if (!output || !size) {
    return ERROR_SUCCESS;
  }
  if (size < total) {
    return TPM_E_PCP_BUFFER_TOO_SMALL;
  }

  PCP_20_KEY_BLOB hdr = {0};
  hdr.magic = BCRYPT_PCP_KEY_MAGIC;
  hdr.cbHeader = sizeof(PCP_20_KEY_BLOB);
  hdr.pcpType = PCPTYPE_TPM20;
  hdr.flags = PCP_KEY_FLAGS_WIN8_TPM20;
  hdr.cbPublic = cb_pub;
  hdr.cbPrivate = cb_priv;
  hdr.cbPolicyDigestList = cb_pol;
  hdr.cbPCRDigest = cb_pcr_digest;

  BYTE *at = output;
  memcpy(at, &hdr, sizeof(hdr));
  at += sizeof(hdr);

  pcp_put_be16(at, (UINT16)key->tpm_pub_len);
  memcpy(at + 2, key->tpm_pub, key->tpm_pub_len);
  at += cb_pub;

  if (cb_priv) {
    pcp_put_be16(at, (UINT16)key->tpm_priv_len);
    memcpy(at + 2, key->tpm_priv, key->tpm_priv_len);
    at += cb_priv;
  }

  memset(at, 0, cb_pol);
  at += cb_pol;

  if (cb_pcr_digest) {
    pcp_put_be32(at, key->pcp_handle);
    pcp_put_be16(at + 4, (UINT16)name_len);
    memcpy(at + 6, name_buf, name_len);
  }
  return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptExportKey(NCRYPT_KEY_HANDLE handle, NCRYPT_KEY_HANDLE wrap, LPCWSTR type, void *params,
                                       PBYTE output, DWORD size, DWORD *result, DWORD flags)
{
    SECURITY_STATUS status;
    KEY *key = usable_key(handle, &status);
    if (!key)
        return status;
    if (!type || !result)
        return NTE_INVALID_PARAMETER;
    if (wrap)
        return NTE_NOT_SUPPORTED;
    if (!wcscmp(type, L"OpaqueKeyBlob"))
        return key->platform
                 ? pcp_export_opaque_key(key, output, size, result, flags)
                 : NTE_INVALID_PARAMETER;
    if (private_blob(type) &&
        (key->platform ||
         !(key->export_policy & NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG)))
        return NTE_NOT_SUPPORTED;
    if (!g_bcrypt.export_key)
        return NTE_NOT_SUPPORTED;
    ULONG done = 0;
    status = normalize(g_bcrypt.export_key(key->key, nullptr, type, output, size, &done, 0));
    *result = done;
    return status;
}

/* ------------------------------------------------------------------ pkcs #8 */

/* a der element: its tag, its contents and the position after it, or false at the end or on bad data. */
typedef struct {
    const BYTE *p;
    SIZE_T left;
} DER;

static BOOL der_next(DER *d, BYTE *tag, DER *contents)
{
    if (d->left < 2)
        return FALSE;
    *tag = d->p[0];
    SIZE_T length = d->p[1], at = 2;
    if (length & 0x80) {
        SIZE_T bytes = length & 0x7f;
        if (!bytes || bytes > 4 || d->left < 2 + bytes)
            return FALSE;
        length = 0;
        for (SIZE_T i = 0; i < bytes; i++)
            length = length << 8 | d->p[2 + i];
        at += bytes;
    }
    if (d->left - at < length)
        return FALSE;
    contents->p = d->p + at;
    contents->left = length;
    d->p += at + length;
    d->left -= at + length;
    return TRUE;
}

static BOOL der_expect(DER *d, BYTE want, DER *contents)
{
    BYTE tag;
    return der_next(d, &tag, contents) && tag == want;
}

/* an unsigned integer without its leading zero. */
static DER der_unsigned(DER v)
{
    while (v.left > 1 && !v.p[0]) {
        v.p++;
        v.left--;
    }
    return v;
}

static BOOL put_padded(BYTE **at, BYTE *end, DER v, SIZE_T size)
{
    v = der_unsigned(v);
    if (v.left > size || *at + size > end)
        return FALSE;
    memset(*at, 0, size - v.left);
    memcpy(*at + size - v.left, v.p, v.left);
    *at += size;
    return TRUE;
}

/* an RSAPrivateKey as a BCRYPT_RSAFULLPRIVATE_BLOB. */
static BYTE *rsa_blob(DER key, ULONG *size)
{
    DER seq, f[9];
    if (!der_expect(&key, 0x30, &seq))
        return nullptr;
    for (int i = 0; i < 9; i++)
        if (!der_expect(&seq, 0x02, &f[i]))
            return nullptr;
    DER n = der_unsigned(f[1]), e = der_unsigned(f[2]), p = der_unsigned(f[4]), q = der_unsigned(f[5]);
    ULONG cn = (ULONG)n.left, ce = (ULONG)e.left, cp = (ULONG)p.left, cq = (ULONG)q.left;
    *size = 24 + ce + cn + cp + cq + cp + cq + cp + cn;
    BYTE *blob = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, *size);
    if (!blob)
        return nullptr;
    ULONG header[6] = {0x33415352, cn * 8, ce, cn, cp, cq};
    memcpy(blob, header, sizeof(header));
    BYTE *at = blob + 24, *end = blob + *size;
    BOOL ok = put_padded(&at, end, f[2], ce) && put_padded(&at, end, f[1], cn) && put_padded(&at, end, f[4], cp) &&
              put_padded(&at, end, f[5], cq) && put_padded(&at, end, f[6], cp) && put_padded(&at, end, f[7], cq) &&
              put_padded(&at, end, f[8], cp) && put_padded(&at, end, f[3], cn);
    if (!ok) {
        SecureZeroMemory(blob, *size);
        HeapFree(GetProcessHeap(), 0, blob);
        return nullptr;
    }
    return blob;
}

/* an ECPrivateKey with its public point as a BCRYPT_ECCPRIVATE_BLOB of the ecdh magic of its curve. */
static BYTE *ec_blob(DER key, DER curve, LPCWSTR *algorithm, ULONG *size)
{
    static const BYTE p256[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
    static const BYTE p384[] = {0x2B, 0x81, 0x04, 0x00, 0x22};
    static const BYTE p521[] = {0x2B, 0x81, 0x04, 0x00, 0x23};
    ULONG bytes = 0, magic = 0;
    if (curve.left == sizeof(p256) && !memcmp(curve.p, p256, sizeof(p256))) {
        bytes = 32, magic = 0x324B4345, *algorithm = L"ECDH_P256";
    } else if (curve.left == sizeof(p384) && !memcmp(curve.p, p384, sizeof(p384))) {
        bytes = 48, magic = 0x344B4345, *algorithm = L"ECDH_P384";
    } else if (curve.left == sizeof(p521) && !memcmp(curve.p, p521, sizeof(p521))) {
        bytes = 66, magic = 0x364B4345, *algorithm = L"ECDH_P521";
    } else
        return nullptr;
    DER seq, version, d, point = {};
    if (!der_expect(&key, 0x30, &seq) || !der_expect(&seq, 0x02, &version) || !der_expect(&seq, 0x04, &d))
        return nullptr;
    while (seq.left) {
        BYTE tag;
        DER item;
        if (!der_next(&seq, &tag, &item))
            return nullptr;
        if (tag == 0xA1 && !der_expect(&item, 0x03, &point))
            return nullptr;
    }
    /* the public point is needed, as a bit string of no unused bits holding an uncompressed point. */
    if (point.left != 2 + 2 * bytes || point.p[0] || point.p[1] != 4 || d.left > bytes)
        return nullptr;
    *size = 8 + 3 * bytes;
    BYTE *blob = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, *size);
    if (!blob)
        return nullptr;
    ULONG header[2] = {magic, bytes};
    memcpy(blob, header, sizeof(header));
    memcpy(blob + 8, point.p + 2, 2 * bytes);
    memcpy(blob + 8 + 2 * bytes + bytes - d.left, d.p, d.left);
    return blob;
}

/* a PrivateKeyInfo of rsa or of an elliptic curve, as the bcrypt blob of the algorithm it names. */
static BYTE *pkcs8_blob(const BYTE *input, DWORD input_size, LPCWSTR *algorithm, LPCWSTR *type, ULONG *size)
{
    static const BYTE rsa_oid[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01};
    static const BYTE ec_oid[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01};
    DER all = {input, input_size}, info, version, alg, oid, key, params = {};
    if (!der_expect(&all, 0x30, &info) || !der_expect(&info, 0x02, &version) || !der_expect(&info, 0x30, &alg) ||
        !der_expect(&alg, 0x06, &oid) || !der_expect(&info, 0x04, &key))
        return nullptr;
    BYTE tag;
    if (alg.left && der_next(&alg, &tag, &params) && tag != 0x06)
        params.left = 0;
    if (oid.left == sizeof(rsa_oid) && !memcmp(oid.p, rsa_oid, sizeof(rsa_oid))) {
        *algorithm = L"RSA";
        *type = L"RSAFULLPRIVATEBLOB";
        return rsa_blob(key, size);
    }
    if (oid.left == sizeof(ec_oid) && !memcmp(oid.p, ec_oid, sizeof(ec_oid))) {
        *type = L"ECCPRIVATEBLOB";
        return ec_blob(key, params, algorithm, size);
    }
    return nullptr;
}

typedef struct {
    ULONG cbBuffer;
    ULONG BufferType;
    PVOID pvBuffer;
} NCRYPT_BUFFER_;

typedef struct {
    ULONG ulVersion;
    ULONG cBuffers;
    NCRYPT_BUFFER_ *pBuffers;
} NCRYPT_BUFFER_DESC_;

/* the name an import asks for, NCRYPTBUFFER_PKCS_KEY_NAME in its parameter list. */
static LPCWSTR import_name(const void *params)
{
    const NCRYPT_BUFFER_DESC_ *desc = params;
    if (!desc || !desc->pBuffers)
        return nullptr;
    for (ULONG i = 0; i < desc->cBuffers; i++)
        if (desc->pBuffers[i].BufferType == 45 && desc->pBuffers[i].pvBuffer && desc->pBuffers[i].cbBuffer >= 2)
            return desc->pBuffers[i].pvBuffer;
    return nullptr;
}

/*
 * an EncryptedPrivateKeyInfo, decrypted with the password crypt32 hands in NCRYPTBUFFER_PKCS_SECRET: pbes2 with pbkdf2
 * and aes or triple des, or the pkcs #12 scheme of sha1 and triple des. the plain PrivateKeyInfo, or nothing.
 */
static BOOL oid_is(DER oid, const BYTE *want, SIZE_T size)
{
    return oid.left == size && !memcmp(oid.p, want, size);
}

static const MimeHashAlg *hmac_of(DER oid)
{
    static const BYTE sha1[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x02, 0x07};
    static const BYTE sha256[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x02, 0x09};
    static const BYTE sha384[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x02, 0x0A};
    static const BYTE sha512[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x02, 0x0B};
    if (oid_is(oid, sha1, sizeof(sha1)))
        return &mime_sha1;
    if (oid_is(oid, sha256, sizeof(sha256)))
        return &mime_sha256;
    if (oid_is(oid, sha384, sizeof(sha384)))
        return &mime_sha384;
    if (oid_is(oid, sha512, sizeof(sha512)))
        return &mime_sha512;
    return nullptr;
}

static ULONG64 der_number(DER v)
{
    ULONG64 n = 0;
    v = der_unsigned(v);
    for (SIZE_T i = 0; i < v.left && i < 8; i++)
        n = n << 8 | v.p[i];
    return n;
}

/* rfc 7292 b.2: the key or iv of an id, from the password as a big endian bmp string with its end. */
static void pkcs12_kdf(const WCHAR *password, DER salt, ULONG64 iterations, BYTE id, BYTE *out, SIZE_T size)
{
    enum { V = 64, U = 20 };
    SIZE_T plen = (wcslen(password) + 1) * 2;
    BYTE pass[512];
    if (plen > sizeof(pass))
        plen = sizeof(pass);
    for (SIZE_T i = 0; i < plen / 2; i++) {
        pass[2 * i] = (BYTE)(password[i] >> 8);
        pass[2 * i + 1] = (BYTE)password[i];
    }
    SIZE_T s_len = salt.left ? V * ((salt.left + V - 1) / V) : 0, p_len = V * ((plen + V - 1) / V);
    BYTE I[V * 10];
    if (s_len + p_len > sizeof(I))
        return;
    for (SIZE_T i = 0; i < s_len; i++)
        I[i] = salt.p[i % salt.left];
    for (SIZE_T i = 0; i < p_len; i++)
        I[s_len + i] = pass[i % plen];
    BYTE D[V], A[U], B[V];
    memset(D, id, V);
    for (SIZE_T done = 0; done < size;) {
        BYTE buffer[V + sizeof(I)];
        memcpy(buffer, D, V);
        memcpy(buffer + V, I, s_len + p_len);
        mime_hash(&mime_sha1, buffer, V + s_len + p_len, A);
        for (ULONG64 c = 1; c < iterations; c++)
            mime_hash(&mime_sha1, A, U, A);
        SIZE_T n = size - done < U ? size - done : U;
        memcpy(out + done, A, n);
        done += n;
        if (done >= size)
            break;
        for (SIZE_T i = 0; i < V; i++)
            B[i] = A[i % U];
        for (SIZE_T j = 0; j < (s_len + p_len) / V; j++) {
            unsigned carry = 1;
            for (SIZE_T k = V; k-- > 0;) {
                carry += I[j * V + k] + B[k];
                I[j * V + k] = (BYTE)carry;
                carry >>= 8;
            }
        }
    }
    SecureZeroMemory(pass, sizeof(pass));
    SecureZeroMemory(I, sizeof(I));
}

static BYTE *pkcs8_decrypt(const BYTE *input, DWORD input_size, const WCHAR *password, ULONG *plain_size)
{
    static const BYTE pbes2[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x05, 0x0D};
    static const BYTE pbkdf2[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x05, 0x0C};
    static const BYTE des3[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x03, 0x07};
    static const BYTE aes[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x01};
    static const BYTE pkcs12_des3[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x01, 0x03};
    DER all = {input, input_size}, info, alg, oid, params, data;
    if (!password || !der_expect(&all, 0x30, &info) || !der_expect(&info, 0x30, &alg) ||
        !der_expect(&alg, 0x06, &oid) || !der_expect(&alg, 0x30, &params) || !der_expect(&info, 0x04, &data) ||
        !data.left)
        return nullptr;
    BYTE key[32], iv[16];
    SIZE_T key_size = 0, block = 8;
    BOOL use_aes = FALSE;
    if (oid_is(oid, pbes2, sizeof(pbes2))) {
        DER kdf, kdf_oid, kdf_params, scheme, scheme_oid, salt, count, next, prf_oid;
        if (!der_expect(&params, 0x30, &kdf) || !der_expect(&kdf, 0x06, &kdf_oid) ||
            !oid_is(kdf_oid, pbkdf2, sizeof(pbkdf2)) || !der_expect(&kdf, 0x30, &kdf_params) ||
            !der_expect(&kdf_params, 0x04, &salt) || !der_expect(&kdf_params, 0x02, &count) ||
            !der_expect(&params, 0x30, &scheme) || !der_expect(&scheme, 0x06, &scheme_oid))
            return nullptr;
        const MimeHashAlg *prf = &mime_sha1;
        BYTE tag;
        while (kdf_params.left && der_next(&kdf_params, &tag, &next)) {
            if (tag == 0x30 && der_expect(&next, 0x06, &prf_oid) && !(prf = hmac_of(prf_oid)))
                return nullptr;
        }
        DER iv_der;
        if (!der_expect(&scheme, 0x04, &iv_der))
            return nullptr;
        if (oid_is(scheme_oid, des3, sizeof(des3)) && iv_der.left == 8)
            key_size = 24;
        else if (scheme_oid.left == sizeof(aes) + 1 && !memcmp(scheme_oid.p, aes, sizeof(aes)) && iv_der.left == 16) {
            BYTE last = scheme_oid.p[sizeof(aes)];
            key_size = last == 0x02 ? 16 : last == 0x16 ? 24 : last == 0x2A ? 32 : 0;
            use_aes = TRUE;
            block = 16;
        }
        if (!key_size)
            return nullptr;
        memcpy(iv, iv_der.p, iv_der.left);
        char utf8[512];
        int n = WideCharToMultiByte(CP_UTF8, 0, password, -1, utf8, sizeof(utf8), nullptr, nullptr);
        if (n <= 0)
            return nullptr;
        mime_pbkdf2(prf, utf8, (size_t)(n - 1), salt.p, salt.left, der_number(count), key, key_size);
        SecureZeroMemory(utf8, sizeof(utf8));
    } else if (oid_is(oid, pkcs12_des3, sizeof(pkcs12_des3))) {
        DER salt, count;
        if (!der_expect(&params, 0x04, &salt) || !der_expect(&params, 0x02, &count))
            return nullptr;
        key_size = 24;
        pkcs12_kdf(password, salt, der_number(count), 1, key, 24);
        pkcs12_kdf(password, salt, der_number(count), 2, iv, 8);
    } else
        return nullptr;
    if (data.left % block)
        return nullptr;
    BYTE *plain = HeapAlloc(GetProcessHeap(), 0, data.left);
    if (!plain)
        return nullptr;
    if (use_aes) {
        MimeAes context;
        mime_aes_init(&context, key, key_size);
        mime_cbc_decrypt(&mime_cipher_aes, &context, iv, data.p, plain, data.left);
        SecureZeroMemory(&context, sizeof(context));
    } else {
        MimeDes3 context;
        mime_des3_init(&context, key, key_size);
        mime_cbc_decrypt(&mime_cipher_des3, &context, iv, data.p, plain, data.left);
        SecureZeroMemory(&context, sizeof(context));
    }
    SecureZeroMemory(key, sizeof(key));
    BYTE pad = plain[data.left - 1];
    BOOL ok = pad && pad <= block;
    for (SIZE_T i = 0; ok && i < pad; i++)
        ok = plain[data.left - 1 - i] == pad;
    if (!ok) {
        SecureZeroMemory(plain, data.left);
        HeapFree(GetProcessHeap(), 0, plain);
        return nullptr;
    }
    *plain_size = (ULONG)(data.left - pad);
    return plain;
}

/* the password an import of an encrypted key gives, NCRYPTBUFFER_PKCS_SECRET. */
static const WCHAR *import_secret(const void *params)
{
    const NCRYPT_BUFFER_DESC_ *desc = params;
    if (!desc || !desc->pBuffers)
        return nullptr;
    for (ULONG i = 0; i < desc->cBuffers; i++)
        if (desc->pBuffers[i].BufferType == 46 && desc->pBuffers[i].pvBuffer)
            return desc->pBuffers[i].pvBuffer;
    return nullptr;
}

static SECURITY_STATUS pcp_import_persistent_key(
  PROVIDER *provider,
  NCRYPT_KEY_HANDLE unwrap,
  void *params,
  NCRYPT_KEY_HANDLE *out,
  const BYTE *input,
  DWORD size,
  DWORD flags
)
{
  if (!provider->platform || !provider->tbs_ctx) {
    return NTE_NOT_SUPPORTED;
  }
  if (unwrap && !find_object(unwrap, KEY_MAGIC)) {
    return NTE_INVALID_HANDLE;
  }
  if (flags & ~(NCRYPT_MACHINE_KEY_FLAG | NCRYPT_SILENT_FLAG |
                NCRYPT_OVERWRITE_KEY_FLAG | NCRYPT_DO_NOT_FINALIZE_FLAG_ |
                NCRYPT_NO_KEY_VALIDATION)) {
    return NTE_BAD_FLAGS;
  }
  if (size < sizeof(PCP_PERSISTENT_KEY_BLOB_HEADER)) {
    return NTE_INVALID_PARAMETER;
  }

  PCP_PERSISTENT_KEY_BLOB_HEADER hdr;
  memcpy(&hdr, input, sizeof(hdr));
  if (hdr.magic != NCRYPT_TPM_PERSISTENT_KEY_BLOB_MAGIC ||
      hdr.cbHeader < sizeof(PCP_PERSISTENT_KEY_BLOB_HEADER) ||
      !hdr.tpmHandle) {
    return NTE_INVALID_PARAMETER;
  }

  LPCWSTR name = import_name(params);
  if (name && !(flags & NCRYPT_OVERWRITE_KEY_FLAG)) {
    WCHAR path[MAX_PATH];
    if (key_path_ex(name, flags & NCRYPT_MACHINE_KEY_FLAG, TRUE, path) &&
        GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
      return NTE_EXISTS;
    }
  }

  BYTE *pub = nullptr;
  DWORD pub_len = 0;
  BYTE name_buf[66];
  DWORD name_len = 0;
  SECURITY_STATUS status = pcp_tpm_read_public(
    provider->tbs_ctx, hdr.tpmHandle, &pub, &pub_len, name_buf, &name_len
  );
  if (status) {
    return status;
  }

  LPCWSTR algorithm = nullptr;
  DWORD bits = 0;
  DWORD usage_policy = 0;
  if (!pcp_parse_tpm_pub_meta(pub, pub_len, &algorithm, &bits, &usage_policy)) {
    HeapFree(GetProcessHeap(), 0, pub);
    return NTE_NOT_SUPPORTED;
  }

  KEY *key = new_object(KEY_MAGIC, sizeof(*key));
  if (!key) {
    HeapFree(GetProcessHeap(), 0, pub);
    return NTE_NO_MEMORY;
  }
  attach_provider(key, provider);
  key->flags = flags & NCRYPT_MACHINE_KEY_FLAG;
  memcpy(key->algorithm, algorithm, (wcslen(algorithm) + 1) * sizeof(WCHAR));
  key->length = bits;
  key->key_usage = 0;
  key->export_policy = 0;
  key->pcp_usage_policy = usage_policy;
  key->pcp_handle = hdr.tpmHandle;
  key->pcp_persistent = TRUE;
  key->tpm_pub = pub;
  key->tpm_pub_len = pub_len;
  if (name_len) {
    memcpy(key->tpm_name, name_buf, name_len);
    key->tpm_name_len = name_len;
  }

  status = pcp_import_public_bcrypt(key);
  if (!status && name) {
    SIZE_T bytes = (wcslen(name) + 1) * sizeof(WCHAR);
    key->name = HeapAlloc(GetProcessHeap(), 0, bytes);
    if (key->name) {
      memcpy(key->name, name, bytes);
    }
    else {
      status = NTE_NO_MEMORY;
    }
  }
  if (status) {
    close_key(key);
    return status;
  }

  key->imported = TRUE;
  key->finalized = !(flags & NCRYPT_DO_NOT_FINALIZE_FLAG_);
  if (key->finalized && key->name) {
    status = save_key(key);
    if (status) {
      close_key(key);
      return status;
    }
  }
  *out = (NCRYPT_KEY_HANDLE)key;
  return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptImportKey(NCRYPT_PROV_HANDLE handle, NCRYPT_KEY_HANDLE unwrap, LPCWSTR type,
                                       void *params, NCRYPT_KEY_HANDLE *out, PBYTE input, DWORD size, DWORD flags)
{
    PROVIDER *provider = find_object(handle, PROVIDER_MAGIC);
    if (!provider)
        return NTE_INVALID_HANDLE;
    if (!out || !type || !input)
        return NTE_INVALID_PARAMETER;
    *out = 0;
    if (!wcscmp(type, L"PcpTpmPersistentKeyBlob"))
        return pcp_import_persistent_key(provider, unwrap, params, out, input, size, flags);
    if (unwrap)
        return NTE_NOT_SUPPORTED;
    LPCWSTR algorithm = nullptr;
    BYTE *converted = nullptr;
    ULONG converted_size = 0;
    if (!wcscmp(type, L"PKCS8_PRIVATEKEY")) {
        LPCWSTR blob_type = nullptr;
        ULONG plain_size = 0;
        BYTE *plain = pkcs8_decrypt(input, size, import_secret(params), &plain_size);
        converted = pkcs8_blob(plain ? plain : input, plain ? plain_size : size, &algorithm, &blob_type, &converted_size);
        if (plain) {
            SecureZeroMemory(plain, plain_size);
            HeapFree(GetProcessHeap(), 0, plain);
        }
        if (!converted)
            return NTE_BAD_DATA_;
        input = converted;
        size = converted_size;
        type = blob_type;
    }
    /* the legacy blobs of the legacy store and the generic ones are told apart by their magic. */
    BOOL legacy_rsa = !wcscmp(type, L"CAPIPUBLICBLOB") || !wcscmp(type, L"CAPIPRIVATEBLOB");
    BOOL generic = !wcscmp(type, L"PUBLICBLOB") || !wcscmp(type, L"PRIVATEBLOB");
    if (!wcsncmp(type, L"RSA", 3) || legacy_rsa)
        algorithm = L"RSA";
    else if (generic && size >= 4) {
        DWORD magic = *(const DWORD *)input;
        if (magic == 0x31415352 || magic == 0x32415352 || magic == 0x33415352)
            algorithm = L"RSA";
    } else if (!wcsncmp(type, L"ECC", 3) && size >= 8) {
        DWORD magic = *(const DWORD *)input;
        BOOL dh = magic == 0x314B4345 || magic == 0x324B4345 || magic == 0x334B4345 || magic == 0x344B4345 ||
                  magic == 0x354B4345 || magic == 0x364B4345;
        DWORD bytes = ((const DWORD *)input)[1];
        if (bytes == 32)
            algorithm = dh ? L"ECDH_P256" : L"ECDSA_P256";
        else if (bytes == 48)
            algorithm = dh ? L"ECDH_P384" : L"ECDSA_P384";
        else
            algorithm = dh ? L"ECDH_P521" : L"ECDSA_P521";
    }
    if (!algorithm) {
        HeapFree(GetProcessHeap(), 0, converted);
        return NTE_NOT_SUPPORTED;
    }
    KEY *key = new_object(KEY_MAGIC, sizeof(*key));
    if (!key) {
        HeapFree(GetProcessHeap(), 0, converted);
        return NTE_NO_MEMORY;
    }
    attach_provider(key, provider);
    key->flags = flags & NCRYPT_MACHINE_KEY_FLAG;
    memcpy(key->algorithm, algorithm, (wcslen(algorithm) + 1) * sizeof(WCHAR));
    SECURITY_STATUS status = open_algorithm(algorithm, &key->alg);
    if (!status)
        status = g_bcrypt.import_pair ? normalize(g_bcrypt.import_pair(key->alg, nullptr, type, &key->key, input,
                                                                        size, 0))
                                      : NTE_NOT_SUPPORTED;
    if (converted) {
        SecureZeroMemory(converted, converted_size);
        HeapFree(GetProcessHeap(), 0, converted);
    }
    /* a named import persists, now or when the caller finalizes it after setting its properties. */
    LPCWSTR name = import_name(params);
    if (!status && name) {
        SIZE_T bytes = (wcslen(name) + 1) * sizeof(WCHAR);
        key->name = HeapAlloc(GetProcessHeap(), 0, bytes);
        if (key->name)
            memcpy(key->name, name, bytes);
        else
            status = NTE_NO_MEMORY;
        WCHAR path[MAX_PATH];
        if (!status && !(flags & NCRYPT_OVERWRITE_KEY_FLAG) &&
            key_path_ex(name, key->flags, provider->platform, path) &&
            GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
            status = NTE_EXISTS;
    }
    if (!status) {
        int index = find_algorithm(algorithm);
        key->length = index >= 0 ? g_algorithms[index].length : 0;
        if (!wcscmp(algorithm, L"RSA") && size >= 8)
            key->length = ((const ULONG *)input)[1];
        key->key_usage = 3;
    }
    if (status) {
        close_key(key);
        return status;
    }
    key->imported = TRUE;
    key->finalized = !(flags & NCRYPT_DO_NOT_FINALIZE_FLAG_);
    if (key->finalized && key->name)
        status = save_key(key);
    if (status) {
        close_key(key);
        return status;
    }
    *out = (NCRYPT_KEY_HANDLE)key;
    return ERROR_SUCCESS;
}

/*
 * a key of an elliptic curve from a pfx or pkcs #8 is an ecdh key of the software provider, which signs as well: its
 * pair signs as the ecdsa key of the same curve.
 */
static SECURITY_STATUS ecdh_sign(KEY *key, PBYTE hash, DWORD hash_size, PBYTE signature, DWORD size, ULONG *done)
{
    ULONG length = 0;
    LONG status = g_bcrypt.export_key(key->key, nullptr, L"ECCPRIVATEBLOB", nullptr, 0, &length, 0);
    if (status)
        return normalize(status);
    BYTE *blob = HeapAlloc(GetProcessHeap(), 0, length);
    if (!blob)
        return NTE_NO_MEMORY;
    status = g_bcrypt.export_key(key->key, nullptr, L"ECCPRIVATEBLOB", blob, length, &length, 0);
    BCRYPT_HANDLE alg = nullptr, pair = nullptr;
    if (!status) {
        /* ECKn becomes ECSn, the same curve. */
        blob[2] = 'S';
        status = open_algorithm(key->algorithm[6] == '2' ? L"ECDSA_P256" : key->algorithm[6] == '3' ? L"ECDSA_P384"
                                                                                                      : L"ECDSA_P521",
                                &alg);
    }
    if (!status)
        status = g_bcrypt.import_pair(alg, nullptr, L"ECCPRIVATEBLOB", &pair, blob, length, 0);
    if (!status)
        status = g_bcrypt.sign(pair, nullptr, hash, hash_size, signature, size, done, 0);
    if (pair)
        g_bcrypt.destroy(pair);
    if (alg && g_bcrypt.close)
        g_bcrypt.close(alg, 0);
    SecureZeroMemory(blob, length);
    HeapFree(GetProcessHeap(), 0, blob);
    return normalize(status);
}

SECURITY_STATUS WINAPI NCryptSignHash(NCRYPT_KEY_HANDLE handle, void *padding, PBYTE hash, DWORD hash_size,
                                      PBYTE signature, DWORD size, DWORD *result, DWORD flags)
{
    SECURITY_STATUS status;
    KEY *key = usable_key(handle, &status);
    if (!key)
        return status;
    if (!hash || !result)
        return NTE_INVALID_PARAMETER;
    if (!g_bcrypt.sign)
        return NTE_NOT_SUPPORTED;
    ULONG done = 0;
    if (key->platform && key->pcp_handle && key->provider &&
        key->provider->tbs_ctx) {
      status = pcp_tpm_sign(
        key, padding, hash, hash_size, signature, size, &done, flags
      );
    }
    else if (!wcsncmp(key->algorithm, L"ECDH_", 5)) {
      status = flags ? NTE_INVALID_PARAMETER
                     : ecdh_sign(key, hash, hash_size, signature, size, &done);
    }
    else {
      status = normalize(g_bcrypt.sign(
        key->key, padding, hash, hash_size, signature, size, &done, flags
      ));
    }
    *result = done;
    return status;
}

SECURITY_STATUS WINAPI NCryptVerifySignature(NCRYPT_KEY_HANDLE handle, void *padding, PBYTE hash, DWORD hash_size,
                                             PBYTE signature, DWORD size, DWORD flags)
{
    SECURITY_STATUS status;
    KEY *key = usable_key(handle, &status);
    if (!key)
        return status;
    if (!hash || !signature)
        return NTE_INVALID_PARAMETER;
    if (!g_bcrypt.verify)
        return NTE_NOT_SUPPORTED;
    return normalize(g_bcrypt.verify(key->key, padding, hash, hash_size, signature, size, flags));
}

SECURITY_STATUS WINAPI NCryptEncrypt(NCRYPT_KEY_HANDLE handle, PBYTE input, DWORD size, void *padding, PBYTE output,
                                     DWORD capacity, DWORD *result, DWORD flags)
{
    SECURITY_STATUS status;
    KEY *key = usable_key(handle, &status);
    if (!key)
        return status;
    if (!result)
        return NTE_INVALID_PARAMETER;
    if (!g_bcrypt.encrypt)
        return NTE_NOT_SUPPORTED;
    ULONG done = 0;
    status = normalize(g_bcrypt.encrypt(key->key, input, size, padding, nullptr, 0, output, capacity, &done, flags));
    *result = done;
    return status;
}

SECURITY_STATUS WINAPI NCryptDecrypt(NCRYPT_KEY_HANDLE handle, PBYTE input, DWORD size, void *padding, PBYTE output,
                                     DWORD capacity, DWORD *result, DWORD flags)
{
    SECURITY_STATUS status;
    KEY *key = usable_key(handle, &status);
    if (!key)
        return status;
    if (!result)
        return NTE_INVALID_PARAMETER;
    ULONG done = 0;
    if (key->platform && key->pcp_handle && key->provider &&
        key->provider->tbs_ctx && !wcscmp(key->algorithm, L"RSA")) {
      status = pcp_tpm_rsa_decrypt(
        key, input, size, padding, output, capacity, &done, flags
      );
    }
    else {
      if (!g_bcrypt.decrypt) {
        return NTE_NOT_SUPPORTED;
      }
      status = normalize(g_bcrypt.decrypt(
        key->key, input, size, padding, nullptr, 0, output, capacity, &done,
        flags
      ));
    }
    *result = done;
    return status;
}

SECURITY_STATUS WINAPI NCryptSecretAgreement(NCRYPT_KEY_HANDLE private_handle, NCRYPT_KEY_HANDLE public_handle,
                                             NCRYPT_SECRET_HANDLE *out, DWORD flags)
{
    SECURITY_STATUS status;
    if (!out)
        return NTE_INVALID_PARAMETER;
    *out = 0;
    KEY *mine = usable_key(private_handle, &status);
    if (!mine)
        return status;
    KEY *theirs = usable_key(public_handle, &status);
    if (!theirs)
        return status;
    if (!g_bcrypt.agree)
        return NTE_NOT_SUPPORTED;
    SECRET *secret = new_object(SECRET_MAGIC, sizeof(*secret));
    if (!secret)
        return NTE_NO_MEMORY;
    status = normalize(g_bcrypt.agree(mine->key, theirs->key, &secret->secret, 0));
    if (status) {
        free_object(&secret->header);
        return status;
    }
    *out = (NCRYPT_SECRET_HANDLE)secret;
    return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptDeriveKey(NCRYPT_SECRET_HANDLE handle, LPCWSTR kdf, void *params, PBYTE output,
                                       DWORD size, DWORD *result, ULONG flags)
{
    SECRET *secret = find_object(handle, SECRET_MAGIC);
    if (!secret)
        return NTE_INVALID_HANDLE;
    if (!kdf || !result)
        return NTE_INVALID_PARAMETER;
    if (!g_bcrypt.derive)
        return NTE_NOT_SUPPORTED;
    ULONG done = 0;
    SECURITY_STATUS status = normalize(g_bcrypt.derive(secret->secret, kdf, params, output, size, &done, flags));
    *result = done;
    return status;
}

typedef struct {
  ULONG Magic;
  ULONG Platform;
  ULONG HeaderSize;
  ULONG cbKeyAttest;
  ULONG cbSignature;
  ULONG cbKeyBlob;
} PCP_KEY_ATTESTATION_HEADER;

static const BYTE *claim_nonce(const void *params, DWORD *out_len)
{
  *out_len = 0;
  const NCRYPT_BUFFER_DESC_ *desc = params;
  if (!desc || !desc->pBuffers) {
    return nullptr;
  }
  for (ULONG i = 0; i < desc->cBuffers; i++) {
    if (desc->pBuffers[i].BufferType == 50u && desc->pBuffers[i].pvBuffer &&
        desc->pBuffers[i].cbBuffer <= 32u) {
      *out_len = desc->pBuffers[i].cbBuffer;
      return (const BYTE *)desc->pBuffers[i].pvBuffer;
    }
  }
  return nullptr;
}

#define CLAIM_AUTHORITY_ONLY 0x1u
#define CLAIM_SUBJECT_ONLY 0x2u
#define CLAIM_AUTHORITY_AND_SUBJECT 0x3u
#define CLAIM_WEB_AUTH_SUBJECT_ONLY 0x102u
#define CLAIM_PLATFORM 0x10000u
#define PCP_IDENTITY_KEY 0x8u
#define PCP_E_KEY_USAGE_POLICY ((SECURITY_STATUS)0x80290416)

/* the provider reports the policy with bit 16 set, callers write it without. */
static BOOL is_identity_key(const KEY *key)
{
  return key && (key->pcp_usage_policy & 0xFFFFu) == PCP_IDENTITY_KEY;
}

SECURITY_STATUS WINAPI NCryptCreateClaim(
  NCRYPT_KEY_HANDLE subject,
  NCRYPT_KEY_HANDLE authority,
  DWORD type,
  void *params,
  PBYTE output,
  DWORD size,
  DWORD *result,
  DWORD flags
)
{
  (void)flags;
  SECURITY_STATUS status = ERROR_SUCCESS;
  KEY *subj = usable_key(subject, &status);
  if (!subj) {
    return status;
  }
  if (!result) {
    return NTE_INVALID_PARAMETER;
  }
  if (!subj->platform) {
    return NTE_NOT_SUPPORTED;
  }

  BOOL needs_identity = FALSE;
  switch (type) {
    case CLAIM_AUTHORITY_ONLY:
    case CLAIM_AUTHORITY_AND_SUBJECT:
      needs_identity = TRUE;
      break;
    case CLAIM_SUBJECT_ONLY:
    case CLAIM_WEB_AUTH_SUBJECT_ONLY:
    case 0x103u:
      break;
    /* it attests the boot registers with a quote, not a key. */
    case CLAIM_PLATFORM:
      return NTE_NOT_SUPPORTED;
    default:
      return NTE_INVALID_PARAMETER;
  }

  KEY *issuer = nullptr;
  if (authority) {
    issuer = usable_key(authority, &status);
    if (!issuer) {
      return status;
    }
  }
  if (needs_identity && !is_identity_key(issuer)) {
    return PCP_E_KEY_USAGE_POLICY;
  }
  KEY *signer = issuer ? issuer : subj;

  if (subj->pcp_handle && subj->tpm_pub && subj->tpm_pub_len &&
      subj->provider && subj->provider->tbs_ctx && signer->pcp_handle) {
    DWORD nonce_len = 0;
    const BYTE *nonce = claim_nonce(params, &nonce_len);
    BOOL is_rsa_signer = !wcscmp(signer->algorithm, L"RSA");
    BOOL is_p384_signer = !wcscmp(signer->algorithm, L"ECDSA_P384") ||
                          !wcscmp(signer->algorithm, L"ECDH_P384");
    UINT16 scheme = is_rsa_signer ? TPM_ALG_RSASSA : TPM_ALG_ECDSA;
    UINT16 pub_scheme = TPM_ALG_NULL;
    BOOL fixed_scheme = pcp_tpm_pub_scheme(
      signer->tpm_pub, signer->tpm_pub_len, &pub_scheme
    ) && pub_scheme != TPM_ALG_NULL;

    BYTE resp[2048];
    UINT32 rlen = sizeof(resp);
    BOOL ok = FALSE;
    if (fixed_scheme) {
      ok = pcp_tpm_certify_try(
        subj, signer, nonce, nonce_len, TPM_ALG_NULL, 0, resp, &rlen
      );
      if (!ok) {
        rlen = sizeof(resp);
        ok = pcp_tpm_certify_try(
          subj, signer, nonce, nonce_len, scheme, TPM_ALG_SHA256, resp, &rlen
        );
      }
    }
    else {
      ok = pcp_tpm_certify_try(
        subj, signer, nonce, nonce_len, scheme, TPM_ALG_SHA256, resp, &rlen
      );
      if (!ok) {
        rlen = sizeof(resp);
        ok = pcp_tpm_certify_try(
          subj, signer, nonce, nonce_len, TPM_ALG_NULL, 0, resp, &rlen
        );
      }
      if (!ok && is_p384_signer) {
        rlen = sizeof(resp);
        ok = pcp_tpm_certify_try(
          subj, signer, nonce, nonce_len, scheme, TPM_ALG_SHA384, resp, &rlen
        );
      }
    }
    if (!ok) {
      return NTE_FAIL;
    }
    UINT32 param_sz = pcp_be32(resp + 10);
    if (14u + param_sz > rlen || param_sz < 20) {
      return NTE_FAIL;
    }
    UINT16 attest_len = pcp_be16(resp + 14);
    if (attest_len < 14 || 2u + attest_len >= param_sz) {
      return NTE_FAIL;
    }
    const BYTE *attest_ptr = resp + 16;
    if (pcp_be32(attest_ptr) != TPM_GENERATED_VALUE) {
      return NTE_FAIL;
    }
    const BYTE *sig_ptr = attest_ptr + attest_len;
    DWORD sig_len = (14u + param_sz) - (16u + attest_len);
    DWORD pub_blob_len = 2u + subj->tpm_pub_len;
    ULONG total = (ULONG)sizeof(PCP_KEY_ATTESTATION_HEADER) + attest_len +
                  sig_len + pub_blob_len;
    *result = total;
    if (!output) {
      return ERROR_SUCCESS;
    }
    if (size < total) {
      return NTE_BUFFER_TOO_SMALL;
    }

    PCP_KEY_ATTESTATION_HEADER hdr = {
      0x41414B50u,
      2u,
      (ULONG)sizeof(PCP_KEY_ATTESTATION_HEADER),
      attest_len,
      sig_len,
      pub_blob_len,
    };
    BYTE *at = output;
    memcpy(at, &hdr, sizeof(hdr));
    at += sizeof(hdr);
    memcpy(at, attest_ptr, attest_len);
    at += attest_len;
    memcpy(at, sig_ptr, sig_len);
    at += sig_len;
    pcp_put_be16(at, (UINT16)subj->tpm_pub_len);
    memcpy(at + 2, subj->tpm_pub, subj->tpm_pub_len);
    return ERROR_SUCCESS;
  }

  LPCWSTR pub_type = !wcscmp(subj->algorithm, L"RSA")
                       ? L"RSAPUBLICBLOB"
                       : L"ECCPUBLICBLOB";
  ULONG pub_len = 0;
  if (!g_bcrypt.export_key || !g_bcrypt.sign) {
    return NTE_NOT_SUPPORTED;
  }
  status = normalize(g_bcrypt.export_key(
    subj->key, nullptr, pub_type, nullptr, 0, &pub_len, 0
  ));
  if (status) {
    return status;
  }

  BYTE *pub = HeapAlloc(GetProcessHeap(), 0, pub_len);
  if (!pub) {
    return NTE_NO_MEMORY;
  }
  status = normalize(g_bcrypt.export_key(
    subj->key, nullptr, pub_type, pub, pub_len, &pub_len, 0
  ));
  if (status) {
    HeapFree(GetProcessHeap(), 0, pub);
    return status;
  }

  BYTE pub_area[640];
  DWORD pub_area_len = 0;
  if (!pcp_bcrypt_pub_to_tpm(
        pub, pub_len, subj->algorithm, subj->key_usage, pub_area,
        sizeof(pub_area), &pub_area_len
      )) {
    HeapFree(GetProcessHeap(), 0, pub);
    return NTE_FAIL;
  }

  BYTE signer_pub_area[640];
  DWORD signer_pub_area_len = 0;
  if (signer == subj) {
    memcpy(signer_pub_area, pub_area, pub_area_len);
    signer_pub_area_len = pub_area_len;
  }
  else {
    LPCWSTR spub_type = !wcscmp(signer->algorithm, L"RSA")
                          ? L"RSAPUBLICBLOB"
                          : L"ECCPUBLICBLOB";
    ULONG spub_len = 0;
    status = normalize(g_bcrypt.export_key(
      signer->key, nullptr, spub_type, nullptr, 0, &spub_len, 0
    ));
    BYTE *spub = !status ? HeapAlloc(GetProcessHeap(), 0, spub_len) : nullptr;
    if (!status && !spub) {
      status = NTE_NO_MEMORY;
    }
    if (!status) {
      status = normalize(g_bcrypt.export_key(
        signer->key, nullptr, spub_type, spub, spub_len, &spub_len, 0
      ));
    }
    BOOL spub_ok = !status && pcp_bcrypt_pub_to_tpm(
      spub, spub_len, signer->algorithm, signer->key_usage, signer_pub_area,
      sizeof(signer_pub_area), &signer_pub_area_len
    );
    HeapFree(GetProcessHeap(), 0, spub);
    if (!spub_ok) {
      HeapFree(GetProcessHeap(), 0, pub);
      return status ? status : NTE_FAIL;
    }
  }
  HeapFree(GetProcessHeap(), 0, pub);

  BYTE subj_name[34];
  pcp_put_be16(subj_name, TPM_ALG_SHA256);
  mime_hash(&mime_sha256, pub_area, pub_area_len, subj_name + 2);

  BYTE signer_name[34];
  pcp_put_be16(signer_name, TPM_ALG_SHA256);
  mime_hash(
    &mime_sha256, signer_pub_area, signer_pub_area_len, signer_name + 2
  );

  BYTE qcat[68];
  memcpy(qcat, signer_name, 34);
  memcpy(qcat + 34, subj_name, 34);
  BYTE subj_qname[34];
  pcp_put_be16(subj_qname, TPM_ALG_SHA256);
  mime_hash(&mime_sha256, qcat, sizeof(qcat), subj_qname + 2);

  DWORD nonce_len = 0;
  const BYTE *nonce = claim_nonce(params, &nonce_len);
  ULONGLONG ticks = GetTickCount64();

  BYTE attest[256];
  TPM_WR aw = {attest, 0, sizeof(attest), FALSE};
  tpm_wr_u32(&aw, TPM_GENERATED_VALUE);
  tpm_wr_u16(&aw, TPM_ST_ATTEST_CERTIFY);
  tpm_wr_u16(&aw, 34u);
  tpm_wr_bytes(&aw, signer_name, 34u);
  tpm_wr_u16(&aw, (UINT16)nonce_len);
  if (nonce_len) {
    tpm_wr_bytes(&aw, nonce, nonce_len);
  }
  tpm_wr_u32(&aw, (UINT32)(ticks >> 32));
  tpm_wr_u32(&aw, (UINT32)ticks);
  tpm_wr_u32(&aw, 1u);
  tpm_wr_u32(&aw, 0u);
  tpm_wr_u8(&aw, 1u);
  tpm_wr_u32(&aw, 0x00020000u);
  tpm_wr_u32(&aw, 0u);
  tpm_wr_u16(&aw, 34u);
  tpm_wr_bytes(&aw, subj_name, 34u);
  tpm_wr_u16(&aw, 34u);
  tpm_wr_bytes(&aw, subj_qname, 34u);
  if (aw.fail) {
    return NTE_FAIL;
  }

  BYTE digest[32];
  mime_hash(&mime_sha256, attest, aw.len, digest);

  ULONG raw_sig_len = 0;
  BYTE *raw_sig = nullptr;
  struct {
    LPCWSTR alg_id;
  } pkcs1 = {L"SHA256"};
  BOOL is_rsa_signer = !wcscmp(signer->algorithm, L"RSA");
  void *pad = is_rsa_signer ? (void *)&pkcs1 : nullptr;
  ULONG sign_flags = is_rsa_signer ? BCRYPT_PAD_PKCS1_ : 0u;
  status = normalize(g_bcrypt.sign(
    signer->key, pad, digest, sizeof(digest), nullptr, 0, &raw_sig_len,
    sign_flags
  ));
  if (!status && raw_sig_len) {
    raw_sig = HeapAlloc(GetProcessHeap(), 0, raw_sig_len);
    if (!raw_sig) {
      status = NTE_NO_MEMORY;
    }
    else {
      status = normalize(g_bcrypt.sign(
        signer->key, pad, digest, sizeof(digest), raw_sig, raw_sig_len,
        &raw_sig_len, sign_flags
      ));
    }
  }
  if (status) {
    HeapFree(GetProcessHeap(), 0, raw_sig);
    return status;
  }

  BYTE tpm_sig[640];
  TPM_WR sw = {tpm_sig, 0, sizeof(tpm_sig), FALSE};
  if (is_rsa_signer) {
    tpm_wr_u16(&sw, TPM_ALG_RSASSA);
    tpm_wr_u16(&sw, TPM_ALG_SHA256);
    tpm_wr_u16(&sw, (UINT16)raw_sig_len);
    tpm_wr_bytes(&sw, raw_sig, raw_sig_len);
  }
  else {
    DWORD coord = raw_sig_len / 2u;
    if (!coord || raw_sig_len != coord * 2u) {
      HeapFree(GetProcessHeap(), 0, raw_sig);
      return NTE_FAIL;
    }
    tpm_wr_u16(&sw, TPM_ALG_ECDSA);
    tpm_wr_u16(&sw, TPM_ALG_SHA256);
    tpm_wr_u16(&sw, (UINT16)coord);
    tpm_wr_bytes(&sw, raw_sig, coord);
    tpm_wr_u16(&sw, (UINT16)coord);
    tpm_wr_bytes(&sw, raw_sig + coord, coord);
  }
  HeapFree(GetProcessHeap(), 0, raw_sig);
  if (sw.fail) {
    return NTE_FAIL;
  }

  DWORD pub_blob_len = 2u + pub_area_len;
  ULONG total = (ULONG)sizeof(PCP_KEY_ATTESTATION_HEADER) + aw.len + sw.len +
                pub_blob_len;
  *result = total;
  if (!output) {
    return ERROR_SUCCESS;
  }
  if (size < total) {
    return NTE_BUFFER_TOO_SMALL;
  }

  PCP_KEY_ATTESTATION_HEADER hdr = {
    0x41414B50u,
    2u,
    (ULONG)sizeof(PCP_KEY_ATTESTATION_HEADER),
    aw.len,
    sw.len,
    pub_blob_len,
  };
  BYTE *at = output;
  memcpy(at, &hdr, sizeof(hdr));
  at += sizeof(hdr);
  memcpy(at, attest, aw.len);
  at += aw.len;
  memcpy(at, tpm_sig, sw.len);
  at += sw.len;
  pcp_put_be16(at, (UINT16)pub_area_len);
  memcpy(at + 2, pub_area, pub_area_len);
  return ERROR_SUCCESS;
}

static BOOL read_tpm2b(
  const BYTE **p,
  const BYTE *end,
  const BYTE **out_ptr,
  UINT16 *out_len
)
{
  if (*p + 2 > end) {
    return FALSE;
  }
  UINT16 len = pcp_be16(*p);
  *p += 2;
  if (*p + len > end) {
    return FALSE;
  }
  *out_ptr = *p;
  *out_len = len;
  *p += len;
  return TRUE;
}

SECURITY_STATUS WINAPI NCryptVerifyClaim(
  NCRYPT_KEY_HANDLE subject,
  NCRYPT_KEY_HANDLE authority,
  DWORD type,
  void *params,
  PBYTE claim,
  DWORD size,
  void *output,
  DWORD flags
)
{
  (void)flags;
  SECURITY_STATUS status = ERROR_SUCCESS;
  KEY *subj = usable_key(subject, &status);
  if (!subj) {
    return status;
  }
  KEY *signer = subj;
  if (authority) {
    signer = usable_key(authority, &status);
    if (!signer) {
      return status;
    }
  }
  if (!claim || size < sizeof(PCP_KEY_ATTESTATION_HEADER)) {
    return NTE_INVALID_PARAMETER;
  }
  if (type != 1 && type != 2 && type != 4) {
    return NTE_INVALID_PARAMETER;
  }
  if (!g_bcrypt.verify || !g_bcrypt.export_key) {
    return NTE_NOT_SUPPORTED;
  }

  PCP_KEY_ATTESTATION_HEADER hdr;
  memcpy(&hdr, claim, sizeof(hdr));
  if (hdr.Magic != 0x41414B50u ||
      hdr.HeaderSize < sizeof(PCP_KEY_ATTESTATION_HEADER) ||
      hdr.HeaderSize > size) {
    return NTE_BAD_DATA_;
  }
  ULONGLONG need = (ULONGLONG)hdr.HeaderSize + hdr.cbKeyAttest +
                   hdr.cbSignature + hdr.cbKeyBlob;
  if (need > size || !hdr.cbKeyAttest || !hdr.cbSignature || !hdr.cbKeyBlob) {
    return NTE_BAD_DATA_;
  }

  const BYTE *attest = claim + hdr.HeaderSize;
  const BYTE *sig_buf = attest + hdr.cbKeyAttest;
  const BYTE *pub_buf = sig_buf + hdr.cbSignature;

  if (hdr.cbKeyAttest < 14 || pcp_be32(attest) != TPM_GENERATED_VALUE ||
      pcp_be16(attest + 4) != TPM_ST_ATTEST_CERTIFY) {
    return NTE_BAD_DATA_;
  }

  const BYTE *p = attest + 6;
  const BYTE *end = attest + hdr.cbKeyAttest;
  const BYTE *qsigner = nullptr;
  const BYTE *extra = nullptr;
  const BYTE *cert_name = nullptr;
  const BYTE *cert_qname = nullptr;
  UINT16 qsigner_len = 0;
  UINT16 extra_len = 0;
  UINT16 cert_name_len = 0;
  UINT16 cert_qname_len = 0;

  if (!read_tpm2b(&p, end, &qsigner, &qsigner_len) ||
      !read_tpm2b(&p, end, &extra, &extra_len) || p + 25 > end) {
    return NTE_BAD_DATA_;
  }
  p += 25;
  if (!read_tpm2b(&p, end, &cert_name, &cert_name_len) ||
      !read_tpm2b(&p, end, &cert_qname, &cert_qname_len)) {
    return NTE_BAD_DATA_;
  }

  DWORD nonce_len = 0;
  const BYTE *nonce = claim_nonce(params, &nonce_len);
  if (nonce_len && (extra_len != nonce_len || memcmp(extra, nonce, nonce_len))) {
    return NTE_BAD_DATA_;
  }

  if (hdr.cbKeyBlob < 14) {
    return NTE_BAD_DATA_;
  }
  UINT16 pub_area_len = pcp_be16(pub_buf);
  if (2u + pub_area_len != hdr.cbKeyBlob || pub_area_len < 12) {
    return NTE_BAD_DATA_;
  }
  const BYTE *pub_area = pub_buf + 2;
  UINT16 name_alg = pcp_be16(pub_area + 2);
  const MimeHashAlg *name_hash = pcp_mime_hash_for_tpm(name_alg, nullptr);
  if (!name_hash || cert_name_len != 2u + name_hash->digest_size ||
      pcp_be16(cert_name) != name_alg) {
    return NTE_BAD_DATA_;
  }
  BYTE name_digest[64];
  mime_hash(name_hash, pub_area, pub_area_len, name_digest);
  if (memcmp(cert_name + 2, name_digest, name_hash->digest_size) != 0) {
    return NTE_BAD_DATA_;
  }

  BYTE *claim_pub = nullptr;
  DWORD claim_pub_len = 0;
  LPCWSTR pub_type = nullptr;
  if (!pcp_tpm_pub_to_bcrypt(
        pub_area, pub_area_len, subj->algorithm, &claim_pub, &claim_pub_len,
        &pub_type, nullptr
      )) {
    return NTE_BAD_DATA_;
  }
  ULONG subj_pub_len = 0;
  status = normalize(g_bcrypt.export_key(
    subj->key, nullptr, pub_type, nullptr, 0, &subj_pub_len, 0
  ));
  BYTE *subj_pub = !status ? HeapAlloc(GetProcessHeap(), 0, subj_pub_len)
                           : nullptr;
  if (!status && !subj_pub) {
    status = NTE_NO_MEMORY;
  }
  if (!status) {
    status = normalize(g_bcrypt.export_key(
      subj->key, nullptr, pub_type, subj_pub, subj_pub_len, &subj_pub_len, 0
    ));
  }
  BOOL pub_match = !status && subj_pub_len == claim_pub_len &&
                   memcmp(subj_pub, claim_pub, claim_pub_len) == 0;
  HeapFree(GetProcessHeap(), 0, claim_pub);
  HeapFree(GetProcessHeap(), 0, subj_pub);
  if (!pub_match) {
    return status ? status : NTE_BAD_DATA_;
  }

  if (hdr.cbSignature < 6) {
    return NTE_BAD_SIGNATURE_;
  }
  UINT16 sig_alg = pcp_be16(sig_buf);
  UINT16 sig_hash_alg = pcp_be16(sig_buf + 2);
  LPCWSTR sig_hash_name = nullptr;
  const MimeHashAlg *sig_hash = pcp_mime_hash_for_tpm(
    sig_hash_alg, &sig_hash_name
  );
  if (!sig_hash) {
    return NTE_BAD_SIGNATURE_;
  }
  BYTE attest_digest[64];
  mime_hash(sig_hash, attest, hdr.cbKeyAttest, attest_digest);

  const BYTE *sp = sig_buf + 4;
  const BYTE *send = sig_buf + hdr.cbSignature;
  if (sig_alg == TPM_ALG_RSASSA || sig_alg == TPM_ALG_RSAPSS) {
    const BYTE *raw_sig = nullptr;
    UINT16 raw_sig_len = 0;
    if (!read_tpm2b(&sp, send, &raw_sig, &raw_sig_len) || !raw_sig_len) {
      return NTE_BAD_SIGNATURE_;
    }
    if (sig_alg == TPM_ALG_RSASSA) {
      struct {
        LPCWSTR alg_id;
      } pkcs1 = {sig_hash_name};
      status = normalize(g_bcrypt.verify(
        signer->key, &pkcs1, attest_digest, (ULONG)sig_hash->digest_size,
        (PBYTE)raw_sig, raw_sig_len, BCRYPT_PAD_PKCS1_
      ));
    }
    else {
      struct {
        LPCWSTR alg_id;
        ULONG salt;
      } pss = {sig_hash_name, (ULONG)sig_hash->digest_size};
      status = normalize(g_bcrypt.verify(
        signer->key, &pss, attest_digest, (ULONG)sig_hash->digest_size,
        (PBYTE)raw_sig, raw_sig_len, BCRYPT_PAD_PSS_
      ));
    }
  }
  else if (sig_alg == TPM_ALG_ECDSA) {
    const BYTE *r_ptr = nullptr;
    const BYTE *s_ptr = nullptr;
    UINT16 r_len = 0;
    UINT16 s_len = 0;
    if (!read_tpm2b(&sp, send, &r_ptr, &r_len) ||
        !read_tpm2b(&sp, send, &s_ptr, &s_len)) {
      return NTE_BAD_SIGNATURE_;
    }
    DWORD coord = (!wcscmp(signer->algorithm, L"ECDSA_P384") ||
                   !wcscmp(signer->algorithm, L"ECDH_P384"))
                    ? 48u
                    : 32u;
    if (r_len > coord || s_len > coord) {
      return NTE_BAD_SIGNATURE_;
    }
    BYTE raw_sig[96];
    memset(raw_sig, 0, coord * 2u);
    memcpy(raw_sig + (coord - r_len), r_ptr, r_len);
    memcpy(raw_sig + coord + (coord - s_len), s_ptr, s_len);
    status = normalize(g_bcrypt.verify(
      signer->key, nullptr, attest_digest, (ULONG)sig_hash->digest_size,
      raw_sig, coord * 2u, 0
    ));
  }
  else {
    return NTE_BAD_SIGNATURE_;
  }

  if (status) {
    return NTE_BAD_SIGNATURE_;
  }
  if (output) {
    NCRYPT_BUFFER_DESC_ *out_desc = (NCRYPT_BUFFER_DESC_ *)output;
    out_desc->ulVersion = 0;
    out_desc->cBuffers = 0;
    out_desc->pBuffers = nullptr;
  }
  return ERROR_SUCCESS;
}

SECURITY_STATUS WINAPI NCryptNotifyChangeKey(NCRYPT_PROV_HANDLE handle, HANDLE *event, DWORD flags)
{
    if (!find_object(handle, PROVIDER_MAGIC))
        return NTE_INVALID_HANDLE;
    return NTE_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ algorithms of the provider */

typedef struct {
    LPWSTR name;
    DWORD class_, operations, flags;
} ALGORITHM_NAME;

/* the algorithms the provider makes keys of, with the classes and operations Windows lists them with. */
static const struct {
    LPCWSTR name;
    DWORD class_, operations;
} g_listed[] = {
    {L"RSA", 3, 0x14}, {L"DH", 4, 0x8}, {L"DSA", 5, 0x10}, {L"ECDH_P256", 4, 0x8}, {L"ECDH_P384", 4, 0x8},
    {L"ECDH_P521", 4, 0x8}, {L"ECDSA_P256", 5, 0x10}, {L"ECDSA_P384", 5, 0x10}, {L"ECDSA_P521", 5, 0x10},
};

SECURITY_STATUS WINAPI NCryptEnumAlgorithms(NCRYPT_PROV_HANDLE handle, DWORD operations, DWORD *count,
                                            ALGORITHM_NAME **list, DWORD flags)
{
    if (!find_object(handle, PROVIDER_MAGIC))
        return NTE_INVALID_HANDLE;
    if (!count || !list)
        return NTE_INVALID_PARAMETER;
    *count = 0;
    *list = nullptr;
    if (flags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;
    UINT selected = 0;
    SIZE_T size = 0;
    for (UINT i = 0; i < sizeof(g_listed) / sizeof(g_listed[0]); i++)
        if (!operations || (operations & g_listed[i].operations)) {
            size += sizeof(ALGORITHM_NAME) + (wcslen(g_listed[i].name) + 1) * sizeof(WCHAR);
            selected++;
        }
    if (!selected)
        return operations ? NTE_NOT_SUPPORTED : ERROR_SUCCESS;
    ALGORITHM_NAME *names = HeapAlloc(GetProcessHeap(), 0, size);
    if (!names)
        return NTE_NO_MEMORY;
    WCHAR *strings = (WCHAR *)(names + selected);
    UINT next = 0;
    for (UINT i = 0; i < sizeof(g_listed) / sizeof(g_listed[0]); i++) {
        if (operations && !(operations & g_listed[i].operations))
            continue;
        SIZE_T length = wcslen(g_listed[i].name) + 1;
        memcpy(strings, g_listed[i].name, length * sizeof(WCHAR));
        names[next].name = strings;
        names[next].class_ = g_listed[i].class_;
        /* a key agreement can sign as well, as the provider lists it. */
        names[next].operations = g_listed[i].operations == 0x8 ? 0x18 : g_listed[i].operations;
        names[next].flags = 0;
        strings += length;
        next++;
    }
    *count = selected;
    *list = names;
    return ERROR_SUCCESS;
}

/* the key encapsulation and the derivation from a key are not in the provider, which has no such interface. */
SECURITY_STATUS WINAPI NCryptEncapsulate(NCRYPT_KEY_HANDLE key, ULONG_PTR a2, ULONG_PTR a3, ULONG_PTR a4, ULONG_PTR a5,
                                         ULONG_PTR a6, ULONG_PTR a7, ULONG_PTR flags)
{
    if (!a4 || !a7)
        return NTE_INVALID_PARAMETER;
    if (!find_object(key, KEY_MAGIC))
        return NTE_INVALID_HANDLE;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS WINAPI NCryptDecapsulate(NCRYPT_KEY_HANDLE key, ULONG_PTR a2, ULONG_PTR a3, ULONG_PTR a4, ULONG_PTR a5,
                                         ULONG_PTR a6, ULONG_PTR flags)
{
    if (!a6)
        return NTE_INVALID_PARAMETER;
    if (!find_object(key, KEY_MAGIC))
        return NTE_INVALID_HANDLE;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS WINAPI NCryptKeyDerivation(NCRYPT_KEY_HANDLE key, ULONG_PTR parameters, PBYTE output, DWORD size,
                                           DWORD *result, DWORD flags)
{
    if (!result || !output || !size)
        return NTE_INVALID_PARAMETER;
    if (!find_object(key, KEY_MAGIC))
        return NTE_INVALID_HANDLE;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS WINAPI NCryptSetAuditingInterface(void *audit)
{
    return ERROR_SUCCESS;
}
