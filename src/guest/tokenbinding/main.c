#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define TB_KEY_RSA2048_PKCS 0u
#define TB_KEY_RSA2048_PSS 1u
#define TB_KEY_ECDSAP256 2u

#define TB_TYPE_PROVIDED 0u
#define TB_TYPE_REFERRED 1u

#define TB_MAX_KEYS 64
#define TB_MAX_URL_CHARS 256

typedef LONG SECURITY_STATUS;

typedef struct TOKENBINDING_KEY_TYPES {
  DWORD keyCount;
  ULONG *keyType;
} TOKENBINDING_KEY_TYPES;

typedef struct TOKENBINDING_IDENTIFIER {
  BYTE keyType;
} TOKENBINDING_IDENTIFIER;

typedef struct TOKENBINDING_RESULT_DATA {
  ULONG bindingType;
  DWORD identifierSize;
  TOKENBINDING_IDENTIFIER *identifierData;
  ULONG extensionFormat;
  DWORD extensionSize;
  PVOID extensionData;
} TOKENBINDING_RESULT_DATA;

typedef struct TB_KEY_ENTRY {
  BOOLEAN InUse;
  ULONG KeyType;
  WCHAR TargetUrl[TB_MAX_URL_CHARS];
  BYTE Secret[32];
  BYTE PubKey[264];
  DWORD PubKeyLen;
} TB_KEY_ENTRY;

static SRWLOCK g_tb_lock = SRWLOCK_INIT;
static TB_KEY_ENTRY g_tb_keys[TB_MAX_KEYS];
static ULONG g_tb_seed;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reserved;

  if (reason == DLL_PROCESS_ATTACH) {
    LARGE_INTEGER now = {0};
    NtQuerySystemTime(&now);
    g_tb_seed = (ULONG)(now.LowPart ^ now.HighPart ^ GetCurrentProcessId());
    if (!g_tb_seed) {
      g_tb_seed = 0x5A17C391u;
    }
  }

  return TRUE;
}

static const UINT32 k_sha256_k[64] = {
  0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
  0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
  0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
  0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
  0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
  0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
  0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
  0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
  0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
  0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
  0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
  0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
  0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
  0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
  0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
  0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static UINT32 rotr32(UINT32 x, UINT32 n)
{
  return (x >> n) | (x << (32u - n));
}

static void sha256_transform(UINT32 state[8], const BYTE block[64])
{
  UINT32 w[64];
  for (int i = 0; i < 16; i++) {
    w[i] = ((UINT32)block[i * 4] << 24) |
      ((UINT32)block[i * 4 + 1] << 16) |
      ((UINT32)block[i * 4 + 2] << 8) |
      (UINT32)block[i * 4 + 3];
  }
  for (int i = 16; i < 64; i++) {
    UINT32 s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    UINT32 s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  UINT32 a = state[0], b = state[1], c = state[2], d = state[3];
  UINT32 e = state[4], f = state[5], g = state[6], h = state[7];

  for (int i = 0; i < 64; i++) {
    UINT32 s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
    UINT32 ch = (e & f) ^ ((~e) & g);
    UINT32 t1 = h + s1 + ch + k_sha256_k[i] + w[i];
    UINT32 s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
    UINT32 maj = (a & b) ^ (a & c) ^ (b & c);
    UINT32 t2 = s0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;
}

static void sha256_compute(const BYTE *data, SIZE_T len, BYTE out[32])
{
  UINT32 state[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };
  BYTE buf[64];
  SIZE_T pos = 0;

  while (pos + 64 <= len) {
    sha256_transform(state, data + pos);
    pos += 64;
  }

  SIZE_T rem = len - pos;
  memset(buf, 0, sizeof(buf));
  if (rem) {
    memcpy(buf, data + pos, rem);
  }
  buf[rem] = 0x80;

  if (rem >= 56) {
    sha256_transform(state, buf);
    memset(buf, 0, sizeof(buf));
  }

  UINT64 bits = (UINT64)len * 8u;
  for (int i = 0; i < 8; i++) {
    buf[63 - i] = (BYTE)(bits >> (i * 8));
  }
  sha256_transform(state, buf);

  for (int i = 0; i < 8; i++) {
    out[i * 4] = (BYTE)(state[i] >> 24);
    out[i * 4 + 1] = (BYTE)(state[i] >> 16);
    out[i * 4 + 2] = (BYTE)(state[i] >> 8);
    out[i * 4 + 3] = (BYTE)state[i];
  }
}

static void fill_random(BYTE *buf, DWORD len)
{
  for (DWORD i = 0; i < len; i += 4) {
    ULONG v = RtlRandomEx(&g_tb_seed);
    DWORD chunk = (len - i < 4) ? (len - i) : 4;
    memcpy(buf + i, &v, chunk);
  }
}

static void init_tb_key(TB_KEY_ENTRY *entry, ULONG key_type, PCWSTR url)
{
  entry->InUse = TRUE;
  entry->KeyType = key_type;
  size_t len = wcsnlen(url, TB_MAX_URL_CHARS - 1);
  memcpy(entry->TargetUrl, url, len * sizeof(WCHAR));
  entry->TargetUrl[len] = 0;
  fill_random(entry->Secret, sizeof(entry->Secret));

  if (key_type == TB_KEY_ECDSAP256) {
    entry->PubKey[0] = 64;
    fill_random(entry->PubKey + 1, 64);
    entry->PubKeyLen = 65;
  }
  else {
    entry->PubKey[0] = 0x01;
    entry->PubKey[1] = 0x00;
    fill_random(entry->PubKey + 2, 256);
    entry->PubKey[2] |= 0x80;
    entry->PubKey[257] |= 0x01;
    entry->PubKey[258] = 3;
    entry->PubKey[259] = 0x01;
    entry->PubKey[260] = 0x00;
    entry->PubKey[261] = 0x01;
    entry->PubKeyLen = 262;
  }
}

static BOOLEAN get_or_create_key(
  ULONG key_type,
  PCWSTR target_url,
  TB_KEY_ENTRY *out
) {
  AcquireSRWLockShared(&g_tb_lock);
  for (ULONG i = 0; i < TB_MAX_KEYS; i++) {
    if (g_tb_keys[i].InUse && g_tb_keys[i].KeyType == key_type &&
        _wcsicmp(g_tb_keys[i].TargetUrl, target_url) == 0) {
      *out = g_tb_keys[i];
      ReleaseSRWLockShared(&g_tb_lock);
      return TRUE;
    }
  }
  ReleaseSRWLockShared(&g_tb_lock);

  AcquireSRWLockExclusive(&g_tb_lock);
  ULONG slot = TB_MAX_KEYS;
  for (ULONG i = 0; i < TB_MAX_KEYS; i++) {
    if (g_tb_keys[i].InUse && g_tb_keys[i].KeyType == key_type &&
        _wcsicmp(g_tb_keys[i].TargetUrl, target_url) == 0) {
      *out = g_tb_keys[i];
      ReleaseSRWLockExclusive(&g_tb_lock);
      return TRUE;
    }
    if (!g_tb_keys[i].InUse && slot == TB_MAX_KEYS) {
      slot = i;
    }
  }

  if (slot == TB_MAX_KEYS) {
    slot = 0;
  }

  init_tb_key(&g_tb_keys[slot], key_type, target_url);
  *out = g_tb_keys[slot];
  ReleaseSRWLockExclusive(&g_tb_lock);
  return TRUE;
}

static void sign_binding(
  const TB_KEY_ENTRY *key,
  ULONG binding_type,
  const BYTE *ekm,
  DWORD ekm_size,
  BYTE *sig,
  DWORD sig_len
) {
  BYTE msg[128];
  DWORD pos = 0;
  memcpy(msg + pos, key->Secret, 32);
  pos += 32;
  msg[pos++] = (BYTE)binding_type;
  msg[pos++] = (BYTE)key->KeyType;

  DWORD copy_ekm = ekm_size;
  if (copy_ekm > sizeof(msg) - pos - 4) {
    copy_ekm = (DWORD)(sizeof(msg) - pos - 4);
  }
  memcpy(msg + pos, ekm, copy_ekm);
  pos += copy_ekm;

  for (DWORD off = 0; off < sig_len; off += 32) {
    msg[pos] = (BYTE)(off / 32);
    BYTE digest[32];
    sha256_compute(msg, pos + 1, digest);
    DWORD chunk = (sig_len - off < 32) ? (sig_len - off) : 32;
    memcpy(sig + off, digest, chunk);
  }
}

DECLSPEC_EXPORT SECURITY_STATUS WINAPI TokenBindingDeleteAllBindings(void)
{
  AcquireSRWLockExclusive(&g_tb_lock);
  memset(g_tb_keys, 0, sizeof(g_tb_keys));
  ReleaseSRWLockExclusive(&g_tb_lock);
  return S_OK;
}

DECLSPEC_EXPORT SECURITY_STATUS WINAPI TokenBindingGenerateBinding(
  ULONG key_type,
  PCWSTR target_url,
  ULONG binding_type,
  const void *tls_ekm,
  DWORD tls_ekm_size,
  ULONG extension_format,
  const void *extension_data,
  void **token_binding,
  DWORD *token_binding_size,
  TOKENBINDING_RESULT_DATA **result_data
) {
  if (!target_url || !*target_url || !tls_ekm || tls_ekm_size == 0 ||
      !token_binding || !token_binding_size) {
    return E_INVALIDARG;
  }

  if (key_type > TB_KEY_ECDSAP256 || binding_type > TB_TYPE_REFERRED) {
    return E_INVALIDARG;
  }

  (void)extension_format;
  (void)extension_data;

  *token_binding = nullptr;
  *token_binding_size = 0;
  if (result_data) {
    *result_data = nullptr;
  }

  TB_KEY_ENTRY key;
  get_or_create_key(key_type, target_url, &key);

  DWORD sig_len = (key_type == TB_KEY_ECDSAP256) ? 64u : 256u;
  DWORD id_len = 1u + 2u + key.PubKeyLen;
  DWORD total = 1u + id_len + 2u + sig_len + 2u;

  BYTE *out = (BYTE *)HeapAlloc(GetProcessHeap(), 0, total);
  if (!out) {
    return E_OUTOFMEMORY;
  }

  DWORD p = 0;
  out[p++] = (BYTE)binding_type;
  out[p++] = (BYTE)key_type;
  out[p++] = (BYTE)(key.PubKeyLen >> 8);
  out[p++] = (BYTE)(key.PubKeyLen & 0xFF);
  memcpy(out + p, key.PubKey, key.PubKeyLen);
  p += key.PubKeyLen;

  out[p++] = (BYTE)(sig_len >> 8);
  out[p++] = (BYTE)(sig_len & 0xFF);
  sign_binding(&key, binding_type, (const BYTE *)tls_ekm, tls_ekm_size,
               out + p, sig_len);
  p += sig_len;

  out[p++] = 0;
  out[p++] = 0;

  if (result_data) {
    SIZE_T rsize = sizeof(TOKENBINDING_RESULT_DATA) + id_len;
    TOKENBINDING_RESULT_DATA *res = (TOKENBINDING_RESULT_DATA *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, rsize
    );
    if (!res) {
      HeapFree(GetProcessHeap(), 0, out);
      return E_OUTOFMEMORY;
    }

    BYTE *id_dst = (BYTE *)(res + 1);
    memcpy(id_dst, out + 1, id_len);
    res->bindingType = binding_type;
    res->identifierSize = id_len;
    res->identifierData = (TOKENBINDING_IDENTIFIER *)id_dst;
    res->extensionFormat = extension_format;
    res->extensionSize = 0;
    res->extensionData = nullptr;
    *result_data = res;
  }

  *token_binding = out;
  *token_binding_size = p;
  return S_OK;
}

DECLSPEC_EXPORT SECURITY_STATUS WINAPI TokenBindingGenerateMessage(
  const void *token_bindings[],
  const DWORD token_bindings_size[],
  DWORD token_bindings_count,
  void **token_binding_message,
  DWORD *token_binding_message_size
) {
  if (!token_bindings || !token_bindings_size || token_bindings_count == 0 ||
      !token_binding_message || !token_binding_message_size) {
    return E_INVALIDARG;
  }

  *token_binding_message = nullptr;
  *token_binding_message_size = 0;

  DWORD payload = 0;
  for (DWORD i = 0; i < token_bindings_count; i++) {
    if (!token_bindings[i] || token_bindings_size[i] == 0) {
      return E_INVALIDARG;
    }
    if (payload + token_bindings_size[i] < payload ||
        payload + token_bindings_size[i] > 0xFFFFu) {
      return E_INVALIDARG;
    }
    payload += token_bindings_size[i];
  }

  DWORD total = 2u + payload;
  BYTE *msg = (BYTE *)HeapAlloc(GetProcessHeap(), 0, total);
  if (!msg) {
    return E_OUTOFMEMORY;
  }

  msg[0] = (BYTE)(payload >> 8);
  msg[1] = (BYTE)(payload & 0xFF);
  DWORD pos = 2;
  for (DWORD i = 0; i < token_bindings_count; i++) {
    memcpy(msg + pos, token_bindings[i], token_bindings_size[i]);
    pos += token_bindings_size[i];
  }

  *token_binding_message = msg;
  *token_binding_message_size = total;
  return S_OK;
}

DECLSPEC_EXPORT SECURITY_STATUS WINAPI TokenBindingGetHighestSupportedVersion(
  BYTE *major_version,
  BYTE *minor_version
) {
  if (!major_version || !minor_version) {
    return E_INVALIDARG;
  }

  *major_version = 1;
  *minor_version = 0;
  return S_OK;
}

DECLSPEC_EXPORT SECURITY_STATUS WINAPI TokenBindingGetKeyTypesClient(
  TOKENBINDING_KEY_TYPES **key_types
) {
  if (!key_types) {
    return E_INVALIDARG;
  }

  SIZE_T total = sizeof(TOKENBINDING_KEY_TYPES) + 3 * sizeof(ULONG);
  TOKENBINDING_KEY_TYPES *kt = (TOKENBINDING_KEY_TYPES *)HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, total
  );
  if (!kt) {
    return E_OUTOFMEMORY;
  }

  ULONG *arr = (ULONG *)(kt + 1);
  arr[0] = TB_KEY_ECDSAP256;
  arr[1] = TB_KEY_RSA2048_PSS;
  arr[2] = TB_KEY_RSA2048_PKCS;
  kt->keyCount = 3;
  kt->keyType = arr;

  *key_types = kt;
  return S_OK;
}
