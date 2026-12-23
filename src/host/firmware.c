#include "firmware.h"
#include "mime_host.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FIRMWARE_ACPI_MAX 128
#define FIRMWARE_TABLE_MAX 0x200000
#define FIRMWARE_DMI_MAX 0x10000

#define TCG_EV_NO_ACTION 0x00000003u
#define TCG_EV_SEPARATOR 0x00000004u
#define TCG_EV_EVENT_TAG 0x00000006u
#define TCG_EV_IPL 0x0000000Du
#define TCG_EV_EFI_BOOT_APP 0x80000003u
#define TCG_EV_EFI_GPT_EVENT 0x80000006u
#define TCG_EV_EFI_ACTION 0x80000007u

#define SIPA_INFORMATION 0x00020001u
#define SIPA_BOOTCOUNTER 0x00060002u
#define SIPA_EVENTCOUNTER 0x00060003u
#define SIPA_FILEPATH 0x00060007u
#define SIPA_OSKERNELDEBUG 0x00070001u
#define SIPA_CODEINTEGRITY 0x00070002u
#define SIPA_TESTSIGNING 0x00070003u
#define SIPA_TRUSTPOINT_OK 0x40000004u
#define SIPA_TRUSTBOUNDARY 0x40010001u
#define SIPA_TRUSTPOINT_AGG 0x40010002u

static uint16_t le16_at(const uint8_t *p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32_at(const uint8_t *p) {
  uint32_t v = 0;
  memcpy(&v, p, sizeof(v));
  return v;
}

static uint64_t le64_at(const uint8_t *p) {
  uint64_t v = 0;
  memcpy(&v, p, sizeof(v));
  return v;
}

static void put_le16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v) {
  memcpy(p, &v, sizeof(v));
}

static void put_le64(uint8_t *p, uint64_t v) {
  memcpy(p, &v, sizeof(v));
}

static uint32_t rotr32(uint32_t v, unsigned n) {
  return (v >> n) | (v << (32u - n));
}

static uint32_t rotl32(uint32_t v, unsigned n) {
  return (v << n) | (v >> (32u - n));
}

static uint64_t rotr64(uint64_t v, unsigned n) {
  return (v >> n) | (v << (64u - n));
}

static void sha512_hash_core(const uint8_t *data, size_t len, uint8_t *out,
                             bool is384) {
  static const uint64_t k[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full,
    0xe9b5dba58189dbbcull, 0x3956c25bf348b538ull, 0x59f111f1b605d019ull,
    0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull, 0xd807aa98a3030242ull,
    0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull,
    0xc19bf174cf692694ull, 0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull,
    0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull, 0x2de92c6f592b0275ull,
    0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full,
    0xbf597fc7beef0ee4ull, 0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull,
    0x06ca6351e003826full, 0x142929670a0e6e70ull, 0x27b70a8546d22ffcull,
    0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull,
    0x92722c851482353bull, 0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull,
    0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull, 0xd192e819d6ef5218ull,
    0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull,
    0x34b0bcb5e19b48a8ull, 0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull,
    0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull, 0x748f82ee5defb2fcull,
    0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull,
    0xc67178f2e372532bull, 0xca273eceea26619cull, 0xd186b8c721c0c207ull,
    0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull, 0x06f067aa72176fbaull,
    0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull,
    0x431d67c49c100d4cull, 0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull,
    0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull,
  };
  uint64_t h[8];
  if (is384) {
    h[0] = 0xcbbb9d5dc1059ed8ull;
    h[1] = 0x629a292a367cd507ull;
    h[2] = 0x9159015a3070dd17ull;
    h[3] = 0x152fecd8f70e5939ull;
    h[4] = 0x67332667ffc00b31ull;
    h[5] = 0x8eb44a8768581511ull;
    h[6] = 0xdb0c2e0d64f98fa7ull;
    h[7] = 0x47b5481dbefa4fa4ull;
  }
  else {
    h[0] = 0x6a09e667f3bcc908ull;
    h[1] = 0xbb67ae8584caa73bull;
    h[2] = 0x3c6ef372fe94f82bull;
    h[3] = 0xa54ff53a5f1d36f1ull;
    h[4] = 0x510e527fade682d1ull;
    h[5] = 0x9b05688c2b3e6c1full;
    h[6] = 0x1f83d9abfb41bd6bull;
    h[7] = 0x5be0cd19137e2179ull;
  }
  size_t total = ((len + 17u + 127u) / 128u) * 128u;
  uint64_t bits_lo = (uint64_t)len * 8ull;
  uint64_t bits_hi = (uint64_t)len >> 61;
  for (size_t off = 0; off < total; off += 128u) {
    uint8_t blk[128] = {};
    for (size_t i = 0; i < 128u; i++) {
      size_t idx = off + i;
      if (idx < len)
        blk[i] = data[idx];
      else if (idx == len)
        blk[i] = 0x80u;
      else if (idx >= total - 16u && idx < total - 8u)
        blk[i] = (uint8_t)(bits_hi >> (56u - (idx - (total - 16u)) * 8u));
      else if (idx >= total - 8u)
        blk[i] = (uint8_t)(bits_lo >> (56u - (idx - (total - 8u)) * 8u));
    }
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint64_t)blk[i * 8] << 56) |
             ((uint64_t)blk[i * 8 + 1] << 48) |
             ((uint64_t)blk[i * 8 + 2] << 40) |
             ((uint64_t)blk[i * 8 + 3] << 32) |
             ((uint64_t)blk[i * 8 + 4] << 24) |
             ((uint64_t)blk[i * 8 + 5] << 16) |
             ((uint64_t)blk[i * 8 + 6] << 8) | blk[i * 8 + 7];
    }
    for (int i = 16; i < 80; i++) {
      uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^
                    (w[i - 15] >> 7);
      uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^
                    (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint64_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
      uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
      uint64_t ch = (e & f) ^ (~e & g);
      uint64_t t1 = hh + s1 + ch + k[i] + w[i];
      uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
      uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint64_t t2 = s0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  int words = is384 ? 6 : 8;
  for (int i = 0; i < words; i++) {
    out[i * 8] = (uint8_t)(h[i] >> 56);
    out[i * 8 + 1] = (uint8_t)(h[i] >> 48);
    out[i * 8 + 2] = (uint8_t)(h[i] >> 40);
    out[i * 8 + 3] = (uint8_t)(h[i] >> 32);
    out[i * 8 + 4] = (uint8_t)(h[i] >> 24);
    out[i * 8 + 5] = (uint8_t)(h[i] >> 16);
    out[i * 8 + 6] = (uint8_t)(h[i] >> 8);
    out[i * 8 + 7] = (uint8_t)h[i];
  }
}

static void sha256_hash(const uint8_t *data, size_t len, uint8_t out[32]) {
  static const uint32_t k[64] = {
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
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
  };
  uint32_t h[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  };
  size_t total = ((len + 9u + 63u) / 64u) * 64u;
  uint64_t bits = (uint64_t)len * 8ull;
  for (size_t off = 0; off < total; off += 64u) {
    uint8_t blk[64] = {};
    for (size_t i = 0; i < 64u; i++) {
      size_t idx = off + i;
      if (idx < len)
        blk[i] = data[idx];
      else if (idx == len)
        blk[i] = 0x80u;
      else if (idx >= total - 8u)
        blk[i] = (uint8_t)(bits >> (56u - (idx - (total - 8u)) * 8u));
    }
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint32_t)blk[i * 4] << 24) |
             ((uint32_t)blk[i * 4 + 1] << 16) |
             ((uint32_t)blk[i * 4 + 2] << 8) | blk[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^
                    (w[i - 15] >> 3);
      uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^
                    (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + s1 + ch + k[i] + w[i];
      uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = s0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  for (int i = 0; i < 8; i++) {
    out[i * 4] = (uint8_t)(h[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
    out[i * 4 + 3] = (uint8_t)h[i];
  }
}

static void sha1_hash(const uint8_t *data, size_t len, uint8_t out[20]) {
  uint32_t h[5] = {
    0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u,
  };
  size_t total = ((len + 9u + 63u) / 64u) * 64u;
  uint64_t bits = (uint64_t)len * 8ull;
  for (size_t off = 0; off < total; off += 64u) {
    uint8_t blk[64] = {};
    for (size_t i = 0; i < 64u; i++) {
      size_t idx = off + i;
      if (idx < len)
        blk[i] = data[idx];
      else if (idx == len)
        blk[i] = 0x80u;
      else if (idx >= total - 8u)
        blk[i] = (uint8_t)(bits >> (56u - (idx - (total - 8u)) * 8u));
    }
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint32_t)blk[i * 4] << 24) |
             ((uint32_t)blk[i * 4 + 1] << 16) |
             ((uint32_t)blk[i * 4 + 2] << 8) | blk[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++)
      w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, kv;
      if (i < 20) {
        f = (b & c) | (~b & d);
        kv = 0x5a827999u;
      }
      else if (i < 40) {
        f = b ^ c ^ d;
        kv = 0x6ed9eba1u;
      }
      else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        kv = 0x8f1bbcdcu;
      }
      else {
        f = b ^ c ^ d;
        kv = 0xca62c1d6u;
      }
      uint32_t tmp = rotl32(a, 5) + f + e + kv + w[i];
      e = d;
      d = c;
      c = rotl32(b, 30);
      b = a;
      a = tmp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  for (int i = 0; i < 5; i++) {
    out[i * 4] = (uint8_t)(h[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
    out[i * 4 + 3] = (uint8_t)h[i];
  }
}

static bool ascii_ieq_n(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (!a[i] || tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
      return false;
  }
  return true;
}

void mime_firmware_normalize_connector(const char *src, char *dst, size_t cap) {
  if (!cap)
    return;
  dst[0] = 0;
  if (!src || !src[0])
    return;
  const char *p = src;
  if (ascii_ieq_n(p, "card", 4)) {
    const char *dash = strchr(p, '-');
    if (dash && dash[1])
      p = dash + 1;
  }
  static const struct {
    const char *match;
    const char *canon;
  } map[] = {
    {"displayport-", "DP-"},
    {"displayport", "DP-"},
    {"hdmi-a-", "HDMI-"},
    {"hdmi-b-", "HDMI-"},
    {"hdmi-a", "HDMI-"},
    {"hdmi-b", "HDMI-"},
    {"hdmi-", "HDMI-"},
    {"hdmi", "HDMI-"},
    {"dvi-d-", "DVI-"},
    {"dvi-i-", "DVI-"},
    {"dvi-a-", "DVI-"},
    {"dvi-", "DVI-"},
    {"dvi", "DVI-"},
    {"edp-", "eDP-"},
    {"edp", "eDP-"},
    {"dp-", "DP-"},
    {"dp", "DP-"},
    {"lvds-", "LVDS-"},
    {"lvds", "LVDS-"},
    {"vga-", "VGA-"},
    {"vga", "VGA-"},
    {"dsi-", "DSI-"},
    {"dsi", "DSI-"},
  };
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
    size_t mlen = strlen(map[i].match);
    if (!ascii_ieq_n(p, map[i].match, mlen))
      continue;
    const char *tail = p + mlen;
    while (*tail == '-')
      tail++;
    if (!*tail)
      break;
    snprintf(dst, cap, "%s%s", map[i].canon, tail);
    return;
  }
  mime_strlcpy(dst, p, cap);
}

static bool edid_block_valid(const uint8_t *block) {
  uint8_t sum = 0;
  for (uint32_t i = 0; i < 128; i++)
    sum = (uint8_t)(sum + block[i]);
  return sum == 0;
}

static void edid_block_seal(uint8_t *block) {
  uint8_t sum = 0;
  for (uint32_t i = 0; i < 127; i++)
    sum = (uint8_t)(sum + block[i]);
  block[127] = (uint8_t)(0u - sum);
}

/* hdmi 2.1 displays leave 1 in the base block and give the count here. */
static uint8_t *edid_extension_override(uint8_t *block) {
  bool cta = block[0] == 0x02u && block[1] >= 3u && block[2] >= 7u;
  bool eeodb = cta && block[4] >> 5 == 7u && (block[4] & 0x1Fu) >= 2u &&
               block[5] == 0x78u && block[6];
  return eeodb ? block + 6 : nullptr;
}

uint32_t mime_firmware_sanitize_edid(uint8_t raw[MIME_EDID_MAX],
                                     size_t length) {
  static const uint8_t head[8] = {
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00,
  };
  if (length > MIME_EDID_MAX)
    length = MIME_EDID_MAX;
  if (length < 128 || memcmp(raw, head, sizeof(head)) != 0 ||
      !edid_block_valid(raw))
    return 0;
  uint32_t blocks = 1;
  uint32_t want = 1u + raw[126];
  uint8_t *override = nullptr;
  while (blocks < want && (blocks + 1u) * 128u <= length &&
         edid_block_valid(raw + blocks * 128u)) {
    if (blocks == 1u) {
      override = edid_extension_override(raw + 128);
      if (override)
        want = 1u + *override;
    }
    blocks++;
  }
  uint8_t extensions = (uint8_t)(blocks - 1u);
  if (override && *override != extensions) {
    *override = extensions;
    edid_block_seal(raw + 128);
  }
  if (raw[126] > extensions) {
    raw[126] = extensions;
    edid_block_seal(raw);
  }
  return blocks * 128u;
}

typedef struct WbclAlg {
  uint16_t id;
  uint16_t size;
} WbclAlg;

static uint16_t wbcl_alg_size(const WbclAlg *algs, uint32_t count,
                              uint16_t id) {
  for (uint32_t i = 0; i < count; i++) {
    if (algs[i].id == id)
      return algs[i].size;
  }
  switch (id) {
    case 0x0004u:
      return 20u;
    case 0x000Bu:
      return 32u;
    case 0x000Cu:
      return 48u;
    case 0x000Du:
      return 64u;
    case 0x0012u:
      return 32u;
    default:
      return 0u;
  }
}

static bool wbcl_contains_ascii(const uint8_t *buf, size_t len,
                                const char *needle) {
  size_t nlen = strlen(needle);
  if (!nlen || nlen > len)
    return false;
  for (size_t i = 0; i + nlen <= len; i++) {
    size_t j = 0;
    while (j < nlen &&
           tolower((unsigned char)buf[i + j]) ==
             tolower((unsigned char)needle[j]))
      j++;
    if (j == nlen)
      return true;
  }
  return false;
}

static bool wbcl_contains_utf16(const uint8_t *buf, size_t len,
                                const char *needle) {
  size_t nlen = strlen(needle);
  if (!nlen || nlen * 2u > len)
    return false;
  for (size_t i = 0; i + nlen * 2u <= len; i++) {
    size_t j = 0;
    while (j < nlen && buf[i + j * 2u + 1u] == 0 &&
           tolower((unsigned char)buf[i + j * 2u]) ==
             tolower((unsigned char)needle[j]))
      j++;
    if (j == nlen)
      return true;
  }
  return false;
}

static bool wbcl_has_linux_marker(const uint8_t *data, size_t len) {
  static const char *const markers[] = {
    "grub", "systemd", "shim", "vmlinuz", "initramfs", "initrd",
    "moklist", "sbatlevel", "sbat", "archlinux", "ubuntu", "canonical",
    "fedora", "redhat", "debian", "suse", "opensuse", "/boot/", "linux",
    "refind", "limine", "nixos", "gentoo", "manjaro", "cachyos",
    "endeavouros", "bazzite", "nobara", "dracut", "mkinitcpio", "booster",
    "efistub", "uki", "plymouth", "loader.conf", "efi\\arch", "efi/arch",
    "efi\\nixos", "efi\\ubuntu", "efi\\fedora", "efi\\debian", "efi\\gentoo",
    "efi\\manjaro", "efi\\endeavouros", "efi\\cachyos", "efi\\systemd",
    "efi\\grub", "efi\\refind", "efi\\limine", "efi\\opensuse", "efi\\redhat",
    "efi\\kali", "efi\\pop", "pop_os", "steamos", "voidlinux", "alpine",
    "slackware", "garuda", "archiso", "kernel-install",
  };
  for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]); i++) {
    if (wbcl_contains_ascii(data, len, markers[i]) ||
        wbcl_contains_utf16(data, len, markers[i]))
      return true;
  }
  return false;
}

static bool wbcl_has_non_ms_efi_path(const uint8_t *data, size_t len) {
  bool has_efi_dir = wbcl_contains_ascii(data, len, "\\efi\\") ||
                     wbcl_contains_utf16(data, len, "\\efi\\") ||
                     wbcl_contains_ascii(data, len, "/efi/") ||
                     wbcl_contains_utf16(data, len, "/efi/");
  bool has_efi_ext = wbcl_contains_ascii(data, len, ".efi") ||
                     wbcl_contains_utf16(data, len, ".efi");
  if (!has_efi_dir && !has_efi_ext)
    return false;
  if (wbcl_contains_ascii(data, len, "\\efi\\microsoft\\") ||
      wbcl_contains_utf16(data, len, "\\efi\\microsoft\\") ||
      wbcl_contains_ascii(data, len, "/efi/microsoft/") ||
      wbcl_contains_utf16(data, len, "/efi/microsoft/") ||
      wbcl_contains_ascii(data, len, "bootmgfw.efi") ||
      wbcl_contains_utf16(data, len, "bootmgfw.efi") ||
      wbcl_contains_ascii(data, len, "winload.efi") ||
      wbcl_contains_utf16(data, len, "winload.efi") ||
      wbcl_contains_ascii(data, len, "bootmgr.efi") ||
      wbcl_contains_utf16(data, len, "bootmgr.efi") ||
      wbcl_contains_ascii(data, len, "memtest.efi") ||
      wbcl_contains_utf16(data, len, "memtest.efi"))
    return false;
  return true;
}

static size_t wbcl_build_image_event(const uint8_t *orig, size_t orig_len,
                                     const char *efi_path, uint8_t *dst,
                                     size_t dst_cap) {
  size_t path_chars = strlen(efi_path) + 1u;
  size_t fp_node_len = 4u + path_chars * 2u;
  size_t end_node_len = 4u;
  if (32u + fp_node_len + end_node_len > dst_cap)
    return 0;
  memset(dst, 0, 32u);
  size_t dp_off = 32u;
  if (orig && orig_len >= 32u) {
    memcpy(dst, orig, 24u);
    uint64_t orig_dp_len = le64_at(orig + 24u);
    if (orig_dp_len <= orig_len - 32u) {
      size_t pos = 0;
      while (pos + 4u <= (size_t)orig_dp_len) {
        uint8_t type = orig[32u + pos];
        uint8_t subtype = orig[32u + pos + 1u];
        uint16_t nlen = le16_at(orig + 32u + pos + 2u);
        if (nlen < 4u || nlen > (size_t)orig_dp_len - pos)
          break;
        if (type == 0x7Fu || (type == 0x04u && subtype == 0x04u))
          break;
        if (dp_off + nlen + fp_node_len + end_node_len > dst_cap)
          break;
        memcpy(dst + dp_off, orig + 32u + pos, nlen);
        dp_off += nlen;
        pos += nlen;
      }
    }
  }
  else {
    put_le64(dst + 0u, 0x000000007A000000ull);
    put_le64(dst + 8u, 0x00000000001A0000ull);
    put_le64(dst + 16u, 0x0000000010000000ull);
  }
  dst[dp_off] = 0x04u;
  dst[dp_off + 1u] = 0x04u;
  put_le16(dst + dp_off + 2u, (uint16_t)fp_node_len);
  dp_off += 4u;
  for (size_t i = 0; i < path_chars; i++)
    put_le16(dst + dp_off + i * 2u, (uint16_t)(unsigned char)efi_path[i]);
  dp_off += path_chars * 2u;
  dst[dp_off] = 0x7Fu;
  dst[dp_off + 1u] = 0xFFu;
  put_le16(dst + dp_off + 2u, 4u);
  dp_off += 4u;
  put_le64(dst + 24u, (uint64_t)(dp_off - 32u));
  return dp_off;
}

void mime_wbcl_hash(uint16_t alg_id, uint16_t alg_size, const uint8_t *data,
                    size_t len, uint8_t *out) {
  if (alg_id == 0x000Bu && alg_size == 32u) {
    sha256_hash(data, len, out);
    return;
  }
  if (alg_id == 0x0004u && alg_size == 20u) {
    sha1_hash(data, len, out);
    return;
  }
  if (alg_id == 0x000Cu && alg_size == 48u) {
    sha512_hash_core(data, len, out, true);
    return;
  }
  if (alg_id == 0x000Du && alg_size == 64u) {
    sha512_hash_core(data, len, out, false);
    return;
  }
  uint8_t h[64];
  sha512_hash_core(data, len, h, false);
  for (uint16_t i = 0; i < alg_size; i++)
    out[i] = h[i % 64u];
}

static void wbcl_compute_digest(uint16_t alg_id, uint16_t alg_size,
                                const uint8_t *data, size_t len,
                                uint8_t *out) {
  mime_wbcl_hash(alg_id, alg_size, data, len, out);
}

static bool wbcl_append_event2(uint8_t *out, size_t cap, size_t *out_len,
                               uint32_t pcr, uint32_t ev_type,
                               const WbclAlg *algs, uint32_t alg_count,
                               const uint8_t *digests_raw,
                               size_t digests_len, const uint8_t *ev_data,
                               size_t ev_len) {
  size_t need = 8u;
  if (digests_raw) {
    need += digests_len;
  }
  else {
    need += 4u;
    for (uint32_t i = 0; i < alg_count; i++)
      need += 2u + algs[i].size;
  }
  need += 4u + ev_len;
  if (need > cap - *out_len)
    return false;
  uint8_t *p = out + *out_len;
  put_le32(p, pcr);
  put_le32(p + 4u, ev_type);
  p += 8u;
  if (digests_raw) {
    memcpy(p, digests_raw, digests_len);
    p += digests_len;
  }
  else {
    put_le32(p, alg_count);
    p += 4u;
    for (uint32_t i = 0; i < alg_count; i++) {
      put_le16(p, algs[i].id);
      p += 2u;
      wbcl_compute_digest(algs[i].id, algs[i].size, ev_data, ev_len, p);
      p += algs[i].size;
    }
  }
  put_le32(p, (uint32_t)ev_len);
  p += 4u;
  if (ev_len)
    memcpy(p, ev_data, ev_len);
  *out_len += need;
  return true;
}

static size_t sipa_append_tlv(uint8_t *buf, size_t cap, size_t at,
                              uint32_t id, const void *data, uint32_t size) {
  if (8u + size > cap - at)
    return at;
  put_le32(buf + at, id);
  put_le32(buf + at + 4u, size);
  if (size)
    memcpy(buf + at + 8u, data, size);
  return at + 8u + size;
}

static size_t sipa_append_wpath(uint8_t *buf, size_t cap, size_t at,
                                uint32_t id, const char *path) {
  size_t chars = strlen(path) + 1u;
  uint32_t bytes = (uint32_t)(chars * 2u);
  if (8u + bytes > cap - at)
    return at;
  put_le32(buf + at, id);
  put_le32(buf + at + 4u, bytes);
  for (size_t i = 0; i < chars; i++)
    put_le16(buf + at + 8u + i * 2u, (uint16_t)(unsigned char)path[i]);
  return at + 8u + bytes;
}

static void wbcl_append_windows_events2(uint8_t *out, size_t cap,
                                        size_t *out_len, const WbclAlg *algs,
                                        uint32_t alg_count, bool saw_bootmgfw,
                                        bool saw_winload, bool saw_trustpoint) {
  uint8_t tmp[512];
  if (!saw_bootmgfw) {
    size_t n = wbcl_build_image_event(nullptr, 0,
                                      "\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
                                      tmp, sizeof(tmp));
    if (n) {
      wbcl_append_event2(out, cap, out_len, 4u, TCG_EV_EFI_BOOT_APP, algs,
                         alg_count, nullptr, 0, tmp, n);
    }
  }
  if (!saw_winload) {
    size_t n = wbcl_build_image_event(nullptr, 0,
                                      "\\Windows\\System32\\winload.efi",
                                      tmp, sizeof(tmp));
    if (n) {
      wbcl_append_event2(out, cap, out_len, 4u, TCG_EV_EFI_BOOT_APP, algs,
                         alg_count, nullptr, 0, tmp, n);
    }
  }
  if (!saw_trustpoint) {
    uint8_t tb[8];
    put_le32(tb, SIPA_TRUSTBOUNDARY);
    put_le32(tb + 4u, 0u);
    wbcl_append_event2(out, cap, out_len, 11u, TCG_EV_EVENT_TAG, algs,
                       alg_count, nullptr, 0, tb, sizeof(tb));

    uint8_t sub[256];
    size_t slen = 0;
    uint64_t one64 = 1ull;
    uint8_t zero8 = 0u, one8 = 1u;
    slen = sipa_append_tlv(sub, sizeof(sub), slen, SIPA_BOOTCOUNTER,
                           &one64, sizeof(one64));
    slen = sipa_append_tlv(sub, sizeof(sub), slen, SIPA_EVENTCOUNTER,
                           &one64, sizeof(one64));
    slen = sipa_append_tlv(sub, sizeof(sub), slen, SIPA_OSKERNELDEBUG,
                           &zero8, sizeof(zero8));
    slen = sipa_append_tlv(sub, sizeof(sub), slen, SIPA_CODEINTEGRITY,
                           &one8, sizeof(one8));
    slen = sipa_append_tlv(sub, sizeof(sub), slen, SIPA_TESTSIGNING,
                           &zero8, sizeof(zero8));
    slen = sipa_append_wpath(sub, sizeof(sub), slen, SIPA_FILEPATH,
                             "\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
    size_t n = sipa_append_tlv(tmp, sizeof(tmp), 0, SIPA_INFORMATION, sub,
                               (uint32_t)slen);
    wbcl_append_event2(out, cap, out_len, 11u, TCG_EV_EVENT_TAG, algs,
                       alg_count, nullptr, 0, tmp, n);

    slen = sipa_append_wpath(sub, sizeof(sub), 0, SIPA_FILEPATH,
                             "\\Windows\\System32\\winload.efi");
    n = sipa_append_tlv(tmp, sizeof(tmp), 0, SIPA_INFORMATION, sub,
                        (uint32_t)slen);
    wbcl_append_event2(out, cap, out_len, 11u, TCG_EV_EVENT_TAG, algs,
                       alg_count, nullptr, 0, tmp, n);

    uint8_t tp_ok[8];
    put_le32(tp_ok, SIPA_TRUSTPOINT_OK);
    put_le32(tp_ok + 4u, 0u);
    n = sipa_append_tlv(tmp, sizeof(tmp), 0, SIPA_TRUSTPOINT_AGG, tp_ok,
                        sizeof(tp_ok));
    wbcl_append_event2(out, cap, out_len, 11u, TCG_EV_EVENT_TAG, algs,
                       alg_count, nullptr, 0, tmp, n);
  }
}

static size_t sanitize_wbcl_legacy(uint8_t *buf, size_t len, size_t cap) {
  uint8_t *out = malloc(cap);
  if (!out)
    return len;
  size_t pos = 0, out_len = 0;
  bool saw_bootmgfw = false, saw_winload = false, saw_trustpoint = false;
  uint8_t tmp[512];
  while (pos + 32u <= len) {
    uint32_t pcr = le32_at(buf + pos);
    uint32_t ev_type = le32_at(buf + pos + 4u);
    uint32_t ev_size = le32_at(buf + pos + 28u);
    if (ev_size > len - (pos + 32u))
      break;
    const uint8_t *ev = buf + pos + 32u;
    size_t entry_len = 32u + ev_size;
    bool keep = false;
    bool rewrite_img = false;
    const char *img_path = nullptr;
    if (pcr <= 3u || pcr == 7u) {
      keep = true;
    }
    else if (pcr == 6u) {
      keep = !wbcl_has_linux_marker(ev, ev_size) &&
             !wbcl_has_non_ms_efi_path(ev, ev_size);
    }
    else if (pcr == 8u || pcr == 9u || pcr == 12u || pcr == 14u) {
      keep = false;
    }
    else if (pcr == 4u) {
      if (ev_type == TCG_EV_SEPARATOR) {
        keep = true;
      }
      else if (ev_type == TCG_EV_EFI_ACTION &&
               !wbcl_has_linux_marker(ev, ev_size) &&
               !wbcl_has_non_ms_efi_path(ev, ev_size)) {
        keep = true;
      }
      else if (ev_type == TCG_EV_EFI_BOOT_APP) {
        if (wbcl_contains_utf16(ev, ev_size, "bootmgfw.efi") &&
            !wbcl_has_linux_marker(ev, ev_size)) {
          saw_bootmgfw = true;
          keep = true;
        }
        else if (wbcl_contains_utf16(ev, ev_size, "winload.efi") &&
                 !wbcl_has_linux_marker(ev, ev_size)) {
          saw_winload = true;
          keep = true;
        }
        else if (!saw_bootmgfw) {
          saw_bootmgfw = true;
          rewrite_img = true;
          img_path = "\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
        }
        else if (!saw_winload) {
          saw_winload = true;
          rewrite_img = true;
          img_path = "\\Windows\\System32\\winload.efi";
        }
      }
    }
    else if (pcr == 5u) {
      if (ev_type == TCG_EV_EFI_GPT_EVENT || ev_type == TCG_EV_SEPARATOR ||
          (ev_type == TCG_EV_EFI_ACTION &&
           !wbcl_has_linux_marker(ev, ev_size) &&
           !wbcl_has_non_ms_efi_path(ev, ev_size))) {
        keep = true;
      }
    }
    else {
      if (pcr == 11u && ev_type == TCG_EV_EVENT_TAG && ev_size >= 8u &&
          le32_at(ev) == SIPA_TRUSTBOUNDARY) {
        saw_trustpoint = true;
        keep = true;
      }
      else if (ev_type != TCG_EV_IPL &&
               !wbcl_has_linux_marker(ev, ev_size) &&
               !wbcl_has_non_ms_efi_path(ev, ev_size)) {
        keep = true;
      }
    }
    if (rewrite_img && img_path) {
      size_t n = wbcl_build_image_event(ev, ev_size, img_path, tmp,
                                        sizeof(tmp));
      if (n && 32u + n <= cap - out_len) {
        put_le32(out + out_len, pcr);
        put_le32(out + out_len + 4u, ev_type);
        sha1_hash(tmp, n, out + out_len + 8u);
        put_le32(out + out_len + 28u, (uint32_t)n);
        memcpy(out + out_len + 32u, tmp, n);
        out_len += 32u + n;
      }
    }
    else if (keep && entry_len <= cap - out_len) {
      memcpy(out + out_len, buf + pos, entry_len);
      out_len += entry_len;
    }
    pos += entry_len;
  }
  if (!saw_trustpoint) {
    uint8_t tb[8];
    put_le32(tb, SIPA_TRUSTBOUNDARY);
    put_le32(tb + 4u, 0u);
    if (32u + sizeof(tb) <= cap - out_len) {
      put_le32(out + out_len, 11u);
      put_le32(out + out_len + 4u, TCG_EV_EVENT_TAG);
      sha1_hash(tb, sizeof(tb), out + out_len + 8u);
      put_le32(out + out_len + 28u, sizeof(tb));
      memcpy(out + out_len + 32u, tb, sizeof(tb));
      out_len += 32u + sizeof(tb);
    }
  }
  memcpy(buf, out, out_len);
  if (out_len < len)
    memset(buf + out_len, 0, len - out_len);
  free(out);
  return out_len;
}

size_t mime_firmware_sanitize_wbcl(uint8_t *buf, size_t len, size_t cap) {
  if (!buf || len < 32u || cap < len)
    return len;
  uint32_t first_type = le32_at(buf + 4u);
  uint32_t first_size = le32_at(buf + 28u);
  if (first_type != TCG_EV_NO_ACTION || first_size < 29u ||
      first_size > len - 32u ||
      memcmp(buf + 32u, "Spec ID Event03", 16) != 0)
    return sanitize_wbcl_legacy(buf, len, cap);

  const uint8_t *spec = buf + 32u;
  uint32_t num_algs = le32_at(spec + 24u);
  if (!num_algs || num_algs > 8u || 28u + num_algs * 4u > first_size)
    return len;
  WbclAlg algs[8];
  for (uint32_t i = 0; i < num_algs; i++) {
    algs[i].id = le16_at(spec + 28u + i * 4u);
    algs[i].size = le16_at(spec + 30u + i * 4u);
    if (!algs[i].size || algs[i].size > 128u)
      return len;
  }

  uint8_t *out = malloc(cap);
  if (!out)
    return len;
  size_t out_len = 32u + first_size;
  memcpy(out, buf, out_len);

  size_t pos = 32u + first_size;
  bool saw_bootmgfw = false, saw_winload = false, saw_trustpoint = false;
  uint8_t tmp[512];
  while (pos + 12u <= len) {
    uint32_t pcr = le32_at(buf + pos);
    uint32_t ev_type = le32_at(buf + pos + 4u);
    uint32_t dcount = le32_at(buf + pos + 8u);
    if (dcount > 16u)
      break;
    size_t dpos = pos + 12u;
    bool ok = true;
    for (uint32_t d = 0; d < dcount; d++) {
      if (2u > len - dpos) {
        ok = false;
        break;
      }
      uint16_t aid = le16_at(buf + dpos);
      uint16_t asz = wbcl_alg_size(algs, num_algs, aid);
      if (!asz || (size_t)(2u + asz) > len - dpos) {
        ok = false;
        break;
      }
      dpos += 2u + asz;
    }
    if (!ok || 4u > len - dpos)
      break;
    uint32_t ev_size = le32_at(buf + dpos);
    if (ev_size > len - (dpos + 4u))
      break;
    const uint8_t *ev = buf + dpos + 4u;
    size_t entry_len = (dpos + 4u + ev_size) - pos;

    bool keep = false;
    bool rewrite_img = false;
    const char *img_path = nullptr;
    if (pcr <= 3u || pcr == 7u) {
      keep = true;
    }
    else if (pcr == 6u) {
      keep = !wbcl_has_linux_marker(ev, ev_size) &&
             !wbcl_has_non_ms_efi_path(ev, ev_size);
    }
    else if (pcr == 8u || pcr == 9u || pcr == 12u || pcr == 14u) {
      keep = false;
    }
    else if (pcr == 4u) {
      if (ev_type == TCG_EV_SEPARATOR) {
        keep = true;
      }
      else if (ev_type == TCG_EV_EFI_ACTION &&
               !wbcl_has_linux_marker(ev, ev_size) &&
               !wbcl_has_non_ms_efi_path(ev, ev_size)) {
        keep = true;
      }
      else if (ev_type == TCG_EV_EFI_BOOT_APP) {
        if (wbcl_contains_utf16(ev, ev_size, "bootmgfw.efi") &&
            !wbcl_has_linux_marker(ev, ev_size)) {
          saw_bootmgfw = true;
          keep = true;
        }
        else if (wbcl_contains_utf16(ev, ev_size, "winload.efi") &&
                 !wbcl_has_linux_marker(ev, ev_size)) {
          saw_winload = true;
          keep = true;
        }
        else if (!saw_bootmgfw) {
          saw_bootmgfw = true;
          rewrite_img = true;
          img_path = "\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
        }
        else if (!saw_winload) {
          saw_winload = true;
          rewrite_img = true;
          img_path = "\\Windows\\System32\\winload.efi";
        }
      }
    }
    else if (pcr == 5u) {
      if (ev_type == TCG_EV_EFI_GPT_EVENT || ev_type == TCG_EV_SEPARATOR ||
          (ev_type == TCG_EV_EFI_ACTION &&
           !wbcl_has_linux_marker(ev, ev_size) &&
           !wbcl_has_non_ms_efi_path(ev, ev_size))) {
        keep = true;
      }
    }
    else {
      if (pcr == 11u && ev_type == TCG_EV_EVENT_TAG && ev_size >= 8u &&
          le32_at(ev) == SIPA_TRUSTBOUNDARY) {
        saw_trustpoint = true;
        keep = true;
      }
      else if (ev_type != TCG_EV_IPL &&
               !wbcl_has_linux_marker(ev, ev_size) &&
               !wbcl_has_non_ms_efi_path(ev, ev_size)) {
        keep = true;
      }
    }

    if (rewrite_img && img_path) {
      size_t n = wbcl_build_image_event(ev, ev_size, img_path, tmp,
                                        sizeof(tmp));
      if (n) {
        wbcl_append_event2(out, cap, &out_len, pcr, ev_type, algs, num_algs,
                           nullptr, 0, tmp, n);
      }
    }
    else if (keep && entry_len <= cap - out_len) {
      memcpy(out + out_len, buf + pos, entry_len);
      out_len += entry_len;
    }
    pos += entry_len;
  }

  wbcl_append_windows_events2(out, cap, &out_len, algs, num_algs,
                              saw_bootmgfw, saw_winload, saw_trustpoint);
  memcpy(buf, out, out_len);
  if (out_len < len)
    memset(buf + out_len, 0, len - out_len);
  free(out);
  return out_len;
}

static bool firmware_path(const MimePaths *paths, char *out, size_t size) {
  mime_path_join(out, size, paths->state, "firmware.bin");
  return out[0] != 0;
}

static uint8_t *firmware_alloc(void) {
  uint8_t *blob = aligned_alloc(0x1000, MIME_FIRMWARE_MAX);
  if (blob)
    memset(blob, 0, MIME_FIRMWARE_MAX);
  return blob;
}

#ifdef __linux__

#include <dirent.h>
#include <linux/hdreg.h>
#include <linux/nvme_ioctl.h>
#include <scsi/sg.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

static bool read_path(const char *path, uint8_t *out, size_t cap,
                      size_t *length) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return false;
  size_t total = 0;
  ssize_t got;
  while (total < cap && (got = read(fd, out + total, cap - total)) > 0)
    total += (size_t)got;
  close(fd);
  if (!total)
    return false;
  *length = total;
  return true;
}

static void clamp_smbios_capture(uint8_t *dmi, size_t dmi_len)
{
  uint8_t *p = dmi;
  uint8_t *end = dmi + dmi_len;
  while (p + 4 <= end) {
    uint8_t type = p[0];
    uint8_t slen = p[1];
    if (slen < 4 || p + slen > end)
      break;
    uint8_t *next = p + slen;
    while (next + 1 < end && (next[0] != 0 || next[1] != 0))
      next++;
    uint8_t *str_end = next + 1 < end ? next + 2 : end;
    if (type == 4u && slen >= 38u) {
      if (p[35] > 64u)
        p[35] = 64u;
      if (p[36] > 64u)
        p[36] = 64u;
      if (p[37] > 64u)
        p[37] = 64u;
      if (slen >= 48u) {
        uint16_t c = le16_at(p + 42u);
        uint16_t ce = le16_at(p + 44u);
        uint16_t t = le16_at(p + 46u);
        if (c > 64u) {
          uint16_t v = 64u;
          memcpy(p + 42u, &v, sizeof(v));
        }
        if (ce > 64u) {
          uint16_t v = 64u;
          memcpy(p + 44u, &v, sizeof(v));
        }
        if (t > 64u) {
          uint16_t v = 64u;
          memcpy(p + 46u, &v, sizeof(v));
        }
      }
    }
    if (type == 127u)
      break;
    p = str_end;
  }
}

void mime_firmware_patch_smbios_speed(uint8_t *dmi, size_t dmi_len,
                                      uint16_t speed_mhz)
{
  if (!dmi || !dmi_len || !speed_mhz)
    return;
  uint8_t *p = dmi;
  uint8_t *end = dmi + dmi_len;
  while (p + 4 <= end) {
    uint8_t type = p[0];
    uint8_t slen = p[1];
    if (slen < 4 || p + slen > end)
      break;
    uint8_t *next = p + slen;
    while (next + 1 < end && (next[0] != 0 || next[1] != 0))
      next++;
    uint8_t *str_end = next + 1 < end ? next + 2 : end;
    if (type == 4u && slen >= 0x18u) {
      uint16_t max_sp = le16_at(p + 0x14u);
      uint16_t cur_sp = le16_at(p + 0x16u);
      bool populated = slen < 0x19u || (p[0x18u] & 0x40u) != 0u;
      if (populated || cur_sp) {
        put_le16(p + 0x16u, speed_mhz);
        if (max_sp < speed_mhz)
          put_le16(p + 0x14u, speed_mhz);
      }
    }
    if (type == 127u)
      break;
    p = str_end;
  }
}

static void take_smbios(MimeFirmware *f, uint8_t *blob, size_t cap,
                        size_t *at) {
  uint8_t point[0x20] = {};
  size_t point_length = 0;
  if (!read_path("/sys/firmware/dmi/tables/smbios_entry_point", point,
                 sizeof(point), &point_length) ||
      point_length < 0x0Fu)
    return;
  uint8_t major = 0, minor = 0, rev = 0;
  if (point_length >= 0x18u && memcmp(point, "_SM3_", 5) == 0) {
    major = point[7];
    minor = point[8];
    rev = point[9];
  }
  else if (point_length >= 0x1Fu && memcmp(point, "_SM_", 4) == 0) {
    major = point[6];
    minor = point[7];
    rev = point[0x0A];
  }
  else if (memcmp(point, "_DMI_", 5) == 0) {
    uint8_t bcd = point[0x0E];
    major = bcd ? (uint8_t)(bcd >> 4) : 2u;
    minor = bcd ? (uint8_t)(bcd & 0x0Fu) : 0u;
    rev = 0u;
  }
  else {
    return;
  }
  size_t length = 0;
  if (*at + sizeof(MimeFirmwareSmbios) >= cap)
    return;
  uint8_t *header = blob + *at;
  size_t dmi_cap = MIME_MIN(cap - *at - sizeof(MimeFirmwareSmbios),
                            (size_t)FIRMWARE_DMI_MAX);
  if (!read_path("/sys/firmware/dmi/tables/DMI",
                 header + sizeof(MimeFirmwareSmbios), dmi_cap, &length))
    return;
  clamp_smbios_capture(header + sizeof(MimeFirmwareSmbios), length);
  header[0] = 0;
  header[1] = major;
  header[2] = minor;
  header[3] = rev;
  put_le32(header + 4u, (uint32_t)length);
  f->smbios_offset = (uint32_t)*at;
  f->smbios_length = (uint32_t)(sizeof(MimeFirmwareSmbios) + length);
  *at += f->smbios_length;
}

static void take_edid(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at) {
  if (*at + 128 > cap)
    return;
  DIR *dir = opendir("/sys/class/drm");
  if (!dir)
    return;
  MimeBootEdid found[MIME_BOOT_EDIDS];
  uint32_t count = 0;
  struct dirent *entry;
  while (count < MIME_BOOT_EDIDS && (entry = readdir(dir))) {
    if (strncmp(entry->d_name, "card", 4) != 0)
      continue;
    const char *dash = strchr(entry->d_name, '-');
    if (!dash || !dash[1])
      continue;
    char path[160], status[32] = {};
    snprintf(path, sizeof(path), "/sys/class/drm/%s/status", entry->d_name);
    size_t slen = 0;
    if (read_path(path, (uint8_t *)status, sizeof(status) - 1, &slen)) {
      status[slen] = 0;
      if (strncmp(status, "connected", 9) != 0)
        continue;
    }
    snprintf(path, sizeof(path), "/sys/class/drm/%s/edid", entry->d_name);
    uint8_t raw[MIME_EDID_MAX] = {};
    size_t length = 0;
    if (!read_path(path, raw, sizeof(raw), &length) || length < 128)
      continue;
    uint32_t keep = mime_firmware_sanitize_edid(raw, length);
    if (!keep)
      continue;
    memset(&found[count], 0, sizeof(found[count]));
    mime_firmware_normalize_connector(dash + 1, found[count].connector,
                                      sizeof(found[count].connector));
    found[count].size = keep;
    memcpy(found[count].data, raw, keep);
    count++;
  }
  closedir(dir);
  if (!count)
    return;
  if (*at + found[0].size > cap)
    return;
  memcpy(blob + *at, found[0].data, found[0].size);
  f->edid_offset = (uint32_t)*at;
  f->edid_length = found[0].size;
  *at += found[0].size;
  size_t list_at = (*at + 3u) & ~(size_t)3u;
  size_t list_bytes = sizeof(MimeFirmwareEdids) + count * sizeof(MimeBootEdid);
  if (list_at + list_bytes <= cap) {
    MimeFirmwareEdids *list = (MimeFirmwareEdids *)(blob + list_at);
    list->magic = MIME_FIRMWARE_EDIDS_MAGIC;
    list->count = count;
    memcpy(list->entries, found, count * sizeof(MimeBootEdid));
    *at = list_at + list_bytes;
  }
}

typedef struct AcpiCandidate {
  char name[12];
  bool dynamic;
} AcpiCandidate;

static int acpi_priority(const char *name) {
  static const char *const core[] = {
    "FACP", "DSDT", "APIC", "MCFG", "TPM2", "DMAR", "IVRS", "FACS",
    "BGRT", "HPET", "WPBT", "FPDT", "WSMT", "SDEV", "LPIT", "NHLT",
    "MSDM", "SRAT", "SLIT", "PPTT", "UEFI", "WDAT",
  };
  for (size_t i = 0; i < sizeof(core) / sizeof(core[0]); i++) {
    if (memcmp(name, core[i], 4) == 0)
      return (int)i;
  }
  return 100;
}

static int table_order(const void *a, const void *b) {
  const AcpiCandidate *x = a, *y = b;
  int px = acpi_priority(x->name);
  int py = acpi_priority(y->name);
  if (px != py)
    return px - py;
  int order = strncmp(x->name, y->name, 4);
  if (order)
    return order;
  if (x->dynamic != y->dynamic)
    return x->dynamic ? 1 : -1;
  return atoi(x->name + 4) - atoi(y->name + 4);
}

static bool valid_acpi_name(const char *name) {
  size_t n = strlen(name);
  if (n < 4 || n > 8)
    return false;
  for (size_t i = 0; i < 4; i++) {
    unsigned char c = (unsigned char)name[i];
    if (c < 0x20 || c > 0x7E || c == '/' || c == '.')
      return false;
  }
  return strspn(name + 4, "0123456789") == n - 4;
}

static void collect_acpi_dir(const char *path, bool dynamic,
                             AcpiCandidate *out, uint32_t *count,
                             uint32_t cap) {
  DIR *dir = opendir(path);
  if (!dir)
    return;
  struct dirent *entry;
  while (*count < cap && (entry = readdir(dir))) {
    if (!valid_acpi_name(entry->d_name))
      continue;
    memset(&out[*count], 0, sizeof(out[*count]));
    mime_strlcpy(out[*count].name, entry->d_name, sizeof(out[*count].name));
    out[*count].dynamic = dynamic;
    (*count)++;
  }
  closedir(dir);
}

static void trim_sysfs_str(char *s) {
  size_t len = strlen(s);
  while (len && (s[len - 1] == '\n' || s[len - 1] == '\r' ||
                 s[len - 1] == ' ' || s[len - 1] == '\t'))
    s[--len] = 0;
  char *p = s;
  while (*p == ' ' || *p == '\t')
    p++;
  if (p != s)
    memmove(s, p, strlen(p) + 1);
}

static void take_wbcl(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at) {
  size_t aligned = (*at + 7u) & ~(size_t)7u;
  if (aligned >= cap)
    return;
  size_t room = MIME_MIN(cap - aligned, 0x40000u);
  size_t length = 0;
  if (!read_path("/sys/kernel/security/tpm0/binary_bios_measurements",
                 blob + aligned, room, &length))
    return;
  length = mime_firmware_sanitize_wbcl(blob + aligned, length, room);
  if (!length)
    return;
  f->wbcl_offset = (uint32_t)aligned;
  f->wbcl_length = (uint32_t)length;
  *at = aligned + length;
}

static bool read_sata_smart_buf(int fd, uint8_t data[512])
{
  uint8_t cdb[16] = {
    0x85, 0x08, 0x0E, 0, 0xD0, 0, 1, 0, 0, 0, 0x4F, 0, 0xC2, 0, 0xB0, 0,
  };
  uint8_t sense[32] = {};
  sg_io_hdr_t hdr = {
    .interface_id = 'S',
    .dxfer_direction = SG_DXFER_FROM_DEV,
    .cmd_len = sizeof(cdb),
    .mx_sb_len = sizeof(sense),
    .dxfer_len = 512,
    .dxferp = data,
    .cmdp = cdb,
    .sbp = sense,
    .timeout = 3000,
  };
  memset(data, 0, 512);
  if (ioctl(fd, SG_IO, &hdr) == 0 &&
      (hdr.info & SG_INFO_OK_MASK) == SG_INFO_OK) {
    return true;
  }
  uint8_t hd[4 + 512] = {};
  hd[0] = 0xB0;
  hd[2] = 0xD0;
  hd[3] = 0x01;
  if (ioctl(fd, HDIO_DRIVE_CMD, hd) == 0) {
    memcpy(data, hd + 4, 512);
    return true;
  }
  return false;
}

static uint64_t sata_raw48(const uint8_t *raw)
{
  return (uint64_t)raw[0] | ((uint64_t)raw[1] << 8) |
         ((uint64_t)raw[2] << 16) | ((uint64_t)raw[3] << 24) |
         ((uint64_t)raw[4] << 32) | ((uint64_t)raw[5] << 40);
}

static bool parse_sata_smart(
  const uint8_t data[512], MimeFirmwareSmartEntry *dst)
{
  bool any = false;
  uint32_t temp_c = 0;
  for (int i = 0; i < 30; i++) {
    const uint8_t *a = data + 2 + i * 12;
    uint8_t id = a[0];
    if (!id) {
      continue;
    }
    any = true;
    uint8_t cur = a[3];
    uint64_t raw = sata_raw48(a + 5);
    switch (id) {
      case 5:
      case 187:
      case 197:
      case 198:
        dst->media_errors += raw & 0xFFFFFFFFull;
        break;
      case 9:
        dst->power_on_hours = raw & 0xFFFFFFFFull;
        break;
      case 12:
        dst->power_cycles = raw & 0xFFFFFFFFull;
        break;
      case 174:
      case 192:
        dst->unsafe_shutdowns = raw & 0xFFFFFFFFull;
        break;
      case 177:
      case 231:
      case 233:
        if (cur <= 100u && !dst->percentage_used) {
          dst->percentage_used = (uint8_t)(100u - cur);
          dst->avail_spare = cur;
        }
        break;
      case 190:
      case 194:
        if (a[5] >= 5u && a[5] <= 110u && (!temp_c || id == 194)) {
          temp_c = a[5];
        }
        break;
      case 199:
        dst->err_log_entries += raw & 0xFFFFFFFFull;
        break;
      case 241:
        dst->data_units_written = raw;
        break;
      case 242:
        dst->data_units_read = raw;
        break;
      default:
        break;
    }
  }
  if (!any) {
    return false;
  }
  dst->valid = 1;
  if (!dst->avail_spare) {
    dst->avail_spare = 100u;
  }
  dst->avail_spare_thresh = 10u;
  if (temp_c) {
    dst->temp_kelvin = (uint16_t)(temp_c + 273u);
    dst->temp_sensors[0] = dst->temp_kelvin;
  }
  if (dst->media_errors > 16ull) {
    dst->critical_warning |= 0x04u;
  }
  return true;
}

static void take_sata_smart(
  MimeFirmwareSmartEntry *found, uint32_t *count_io)
{
  DIR *dir = opendir("/sys/block");
  if (!dir) {
    return;
  }
  struct dirent *entry;
  while (*count_io < MIME_FIRMWARE_SMARTS && (entry = readdir(dir))) {
    if (strncmp(entry->d_name, "sd", 2) != 0) {
      continue;
    }
    char dev[96];
    snprintf(dev, sizeof(dev), "/dev/%s", entry->d_name);
    int fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      continue;
    }
    uint8_t data[512];
    bool ok = read_sata_smart_buf(fd, data);
    close(fd);
    if (!ok) {
      continue;
    }
    MimeFirmwareSmartEntry *dst = &found[*count_io];
    memset(dst, 0, sizeof(*dst));
    if (!parse_sata_smart(data, dst)) {
      continue;
    }
    char spath[160];
    size_t slen = 0;
    uint8_t vpd[96] = {};
    snprintf(spath, sizeof(spath), "/sys/block/%s/device/vpd_pg80",
             entry->d_name);
    if (read_path(spath, vpd, sizeof(vpd), &slen) && slen > 4) {
      size_t n = vpd[3];
      if (4 + n > slen) {
        n = slen - 4;
      }
      if (n >= sizeof(dst->serial)) {
        n = sizeof(dst->serial) - 1;
      }
      memcpy(dst->serial, vpd + 4, n);
      dst->serial[n] = 0;
      trim_sysfs_str(dst->serial);
    }
    snprintf(spath, sizeof(spath), "/sys/block/%s/device/model",
             entry->d_name);
    if (read_path(spath, (uint8_t *)dst->model, sizeof(dst->model) - 1,
                  &slen)) {
      dst->model[slen] = 0;
      trim_sysfs_str(dst->model);
    }
    (*count_io)++;
  }
  closedir(dir);
}

static void take_nvme_smart(MimeFirmware *f, uint8_t *blob, size_t cap,
                            size_t *at) {
  MimeFirmwareSmartEntry found[MIME_FIRMWARE_SMARTS];
  uint32_t count = 0;
  DIR *dir = opendir("/sys/class/nvme");
  if (dir) {
    struct dirent *entry;
    while (count < MIME_FIRMWARE_SMARTS && (entry = readdir(dir))) {
      if (strncmp(entry->d_name, "nvme", 4) != 0)
        continue;
      char dev[96];
      snprintf(dev, sizeof(dev), "/dev/%s", entry->d_name);
      int fd = open(dev, O_RDONLY | O_CLOEXEC);
      if (fd < 0)
        continue;
      uint8_t log[512] = {};
      struct nvme_admin_cmd cmd = {
        .opcode = 0x02,
        .nsid = 0xFFFFFFFFu,
        .addr = (uint64_t)(uintptr_t)log,
        .data_len = sizeof(log),
        .cdw10 = 0x02u | (127u << 16),
      };
      int r = ioctl(fd, NVME_IOCTL_ADMIN_CMD, &cmd);
      close(fd);
      if (r != 0)
        continue;
      MimeFirmwareSmartEntry *dst = &found[count];
      memset(dst, 0, sizeof(*dst));
      char spath[160];
      size_t slen = 0;
      snprintf(spath, sizeof(spath), "/sys/class/nvme/%s/serial",
               entry->d_name);
      if (read_path(spath, (uint8_t *)dst->serial, sizeof(dst->serial) - 1,
                    &slen)) {
        dst->serial[slen] = 0;
        trim_sysfs_str(dst->serial);
      }
      snprintf(spath, sizeof(spath), "/sys/class/nvme/%s/model", entry->d_name);
      if (read_path(spath, (uint8_t *)dst->model, sizeof(dst->model) - 1,
                    &slen)) {
        dst->model[slen] = 0;
        trim_sysfs_str(dst->model);
      }
      dst->valid = 1;
      dst->critical_warning = log[0];
      dst->temp_kelvin = le16_at(log + 1);
      dst->avail_spare = log[3];
      dst->avail_spare_thresh = log[4];
      dst->percentage_used = log[5];
      dst->data_units_read = le64_at(log + 32);
      dst->data_units_written = le64_at(log + 48);
      dst->host_reads = le64_at(log + 64);
      dst->host_writes = le64_at(log + 80);
      dst->power_cycles = le64_at(log + 112);
      dst->power_on_hours = le64_at(log + 128);
      dst->unsafe_shutdowns = le64_at(log + 144);
      dst->media_errors = le64_at(log + 160);
      dst->err_log_entries = le64_at(log + 176);
      for (int i = 0; i < 8; i++)
        dst->temp_sensors[i] = le16_at(log + 200 + i * 2);
      count++;
    }
    closedir(dir);
  }
  take_sata_smart(found, &count);
  if (!count)
    return;
  size_t aligned = (*at + 7u) & ~(size_t)7u;
  size_t bytes = sizeof(MimeFirmwareSmarts) +
                 count * sizeof(MimeFirmwareSmartEntry);
  if (aligned + bytes > cap)
    return;
  MimeFirmwareSmarts *list = (MimeFirmwareSmarts *)(blob + aligned);
  list->count = count;
  list->pad = 0;
  memcpy(list->entries, found, count * sizeof(MimeFirmwareSmartEntry));
  f->smart_offset = (uint32_t)aligned;
  f->smart_length = (uint32_t)bytes;
  *at = aligned + bytes;
}

static void acpi_fix_checksum(uint8_t *tbl, uint32_t len) {
  if (len < 36)
    return;
  tbl[9] = 0;
  uint8_t sum = 0;
  for (uint32_t i = 0; i < len; i++)
    sum = (uint8_t)(sum + tbl[i]);
  tbl[9] = (uint8_t)(0 - sum);
}

static void patch_acpi_tables(MimeFirmwareTable *tables, uint8_t *blob,
                              uint32_t count) {
  uint64_t dsdt_pa = 0, facs_pa = 0;
  for (uint32_t i = 0; i < count; i++) {
    if (tables[i].signature == 0x54445344u)
      dsdt_pa = MIME_FIRMWARE_PHYS_BASE + tables[i].offset;
    else if (tables[i].signature == 0x53434146u)
      facs_pa = MIME_FIRMWARE_PHYS_BASE + tables[i].offset;
  }
  for (uint32_t i = 0; i < count; i++) {
    uint8_t *tbl = blob + tables[i].offset;
    uint32_t len = tables[i].length;
    if (tables[i].signature == 0x50434146u && len >= 44) {
      uint32_t zero32 = 0;
      if (len >= 140) {
        memcpy(tbl + 36, &zero32, sizeof(zero32));
        memcpy(tbl + 132, &facs_pa, sizeof(facs_pa));
      }
      else if (facs_pa && facs_pa <= 0xFFFFFFFFull) {
        uint32_t facs32 = (uint32_t)facs_pa;
        memcpy(tbl + 36, &facs32, sizeof(facs32));
      }
      if (len >= 148) {
        memcpy(tbl + 40, &zero32, sizeof(zero32));
        memcpy(tbl + 140, &dsdt_pa, sizeof(dsdt_pa));
      }
      else if (dsdt_pa && dsdt_pa <= 0xFFFFFFFFull) {
        uint32_t dsdt32 = (uint32_t)dsdt_pa;
        memcpy(tbl + 40, &dsdt32, sizeof(dsdt32));
      }
      acpi_fix_checksum(tbl, len);
    }
    else if (tables[i].signature == 0x54524742u && len >= 48) {
      uint64_t zero64 = 0;
      tbl[38] &= ~1u;
      memcpy(tbl + 40, &zero64, sizeof(zero64));
      acpi_fix_checksum(tbl, len);
    }
    else if (tables[i].signature == 0x54445046u && len >= 36) {
      uint32_t pos = 36;
      bool dirty = false;
      while (pos + 4 <= len) {
        uint16_t rtype = le16_at(tbl + pos);
        uint8_t rlen = tbl[pos + 2];
        if (rlen < 4 || pos + rlen > len)
          break;
        if ((rtype == 0u || rtype == 1u) && rlen >= 16) {
          uint64_t zero64 = 0;
          memcpy(tbl + pos + 8, &zero64, sizeof(zero64));
          dirty = true;
        }
        pos += rlen;
      }
      if (dirty)
        acpi_fix_checksum(tbl, len);
    }
    else if (tables[i].signature == 0x324D5054u && len >= 48) {
      uint32_t start_method = len >= 52 ? le32_at(tbl + 48) : 0u;
      if (start_method != 6u) {
        uint64_t ca = 0;
        memcpy(&ca, tbl + 40, sizeof(ca));
        bool dirty = false;
        if (ca < 0x100000ull || ca >= MIME_RAM_BASE ||
            (ca & 0xFFFull) >= 0xF00ull) {
          uint64_t fixed = 0xFED40040ull;
          memcpy(tbl + 40, &fixed, sizeof(fixed));
          dirty = true;
        }
        if (len >= 52 && (start_method == 2u || start_method == 8u)) {
          uint32_t sm7 = 7u;
          memcpy(tbl + 48, &sm7, sizeof(sm7));
          dirty = true;
        }
        if (dirty)
          acpi_fix_checksum(tbl, len);
      }
    }
  }
}

static void append_synth_xsdt(MimeFirmware *f, MimeFirmwareTable *tables,
                              uint8_t *blob, size_t cap, size_t *at,
                              const uint8_t *ref, uint32_t entry_count) {
  if (!ref || f->count >= FIRMWARE_ACPI_MAX)
    return;
  uint32_t ptr_count = 0;
  for (uint32_t i = 0; i < entry_count; i++) {
    uint32_t s = tables[i].signature;
    if (s == 0x54445344u || s == 0x53434146u || s == 0x54445358u ||
        s == 0x54445352u)
      continue;
    ptr_count++;
  }
  uint32_t len = 36u + ptr_count * 8u;
  size_t aligned = (*at + 15u) & ~(size_t)15u;
  if (aligned > cap || len > cap - aligned)
    return;
  if (aligned > *at)
    memset(blob + *at, 0, aligned - *at);
  uint8_t *hdr = blob + aligned;
  memset(hdr, 0, len);
  memcpy(hdr, "XSDT", 4);
  memcpy(hdr + 4, &len, sizeof(len));
  hdr[8] = 1;
  memcpy(hdr + 10, ref + 10, 26);
  uint32_t pos = 36;
  for (uint32_t i = 0; i < entry_count; i++) {
    uint32_t s = tables[i].signature;
    if (s == 0x54445344u || s == 0x53434146u || s == 0x54445358u ||
        s == 0x54445352u)
      continue;
    uint64_t pa = MIME_FIRMWARE_PHYS_BASE + tables[i].offset;
    memcpy(hdr + pos, &pa, sizeof(pa));
    pos += 8;
  }
  acpi_fix_checksum(hdr, len);
  memcpy(&tables[f->count].signature, "XSDT", sizeof(uint32_t));
  tables[f->count].offset = (uint32_t)aligned;
  tables[f->count].length = len;
  f->count++;
  *at = aligned + len;
}

static void take_acpi(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at,
                      size_t tables_at, bool tpm_available) {
  MimeFirmwareTable *tables = (MimeFirmwareTable *)(blob + tables_at);
  AcpiCandidate names[FIRMWARE_ACPI_MAX * 2];
  uint32_t count = 0;
  collect_acpi_dir("/sys/firmware/acpi/tables", false, names, &count,
                   FIRMWARE_ACPI_MAX * 2);
  collect_acpi_dir("/sys/firmware/acpi/tables/dynamic", true, names, &count,
                   FIRMWARE_ACPI_MAX * 2);
  if (!count)
    return;
  qsort(names, count, sizeof(names[0]), table_order);
  const size_t xsdt_reserve = 36u + (size_t)FIRMWARE_ACPI_MAX * 8u + 16u;
  size_t table_cap = cap > xsdt_reserve ? cap - xsdt_reserve : 0;
  uint8_t xsdt_oem[36] = {};
  bool has_xsdt_oem = false;
  const uint8_t *oem_ref = nullptr;
  for (uint32_t i = 0; i < count; i++) {
    /* WAET tells of the devices a hypervisor emulates, not of the machine. */
    if (memcmp(names[i].name, "RSDT", 4) == 0 ||
        memcmp(names[i].name, "WAET", 4) == 0)
      continue;
    if (!tpm_available && memcmp(names[i].name, "TPM2", 4) == 0)
      continue;
    char path[96];
    snprintf(path, sizeof(path),
             names[i].dynamic ? "/sys/firmware/acpi/tables/dynamic/%s"
                              : "/sys/firmware/acpi/tables/%s",
             names[i].name);
    if (memcmp(names[i].name, "XSDT", 4) == 0) {
      uint8_t hdr[36];
      size_t hlen = 0;
      if (!has_xsdt_oem && read_path(path, hdr, sizeof(hdr), &hlen) &&
          hlen >= 36 && memcmp(hdr, "XSDT", 4) == 0) {
        memcpy(xsdt_oem, hdr, sizeof(xsdt_oem));
        has_xsdt_oem = true;
      }
      continue;
    }
    if (f->count >= FIRMWARE_ACPI_MAX - 1)
      continue;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 4)
      continue;
    size_t want = (size_t)st.st_size;
    size_t align = memcmp(names[i].name, "FACS", 4) == 0 ? 64u : 16u;
    size_t aligned = (*at + align - 1u) & ~(align - 1u);
    if (want > FIRMWARE_TABLE_MAX || aligned > table_cap ||
        want > table_cap - aligned)
      continue;
    size_t length = 0;
    if (!read_path(path, blob + aligned, want, &length) || length < 4)
      continue;
    uint32_t sig = 0;
    memcpy(&sig, blob + aligned, sizeof(sig));
    if (sig == 0x54445358u) {
      if (length >= 36 && !has_xsdt_oem) {
        memcpy(xsdt_oem, blob + aligned, sizeof(xsdt_oem));
        has_xsdt_oem = true;
      }
      continue;
    }
    if (sig == 0x54445352u)
      continue;
    if (sig == 0x53434146u && (aligned & 63u) != 0) {
      size_t facs_at = (aligned + 63u) & ~(size_t)63u;
      if (facs_at > table_cap || length > table_cap - facs_at)
        continue;
      memmove(blob + facs_at, blob + aligned, length);
      aligned = facs_at;
    }
    if (aligned > *at)
      memset(blob + *at, 0, aligned - *at);
    tables[f->count].signature = sig;
    tables[f->count].offset = (uint32_t)aligned;
    tables[f->count].length = (uint32_t)length;
    if (length >= 36 && (!oem_ref || sig == 0x50434146u))
      oem_ref = blob + aligned;
    f->count++;
    *at = aligned + length;
  }
  uint32_t real_count = f->count;
  patch_acpi_tables(tables, blob, real_count);
  const uint8_t *ref = has_xsdt_oem ? xsdt_oem : oem_ref;
  append_synth_xsdt(f, tables, blob, cap, at, ref, real_count);
}

bool mime_firmware_build(MimeFirmware **out, size_t *size,
                         bool tpm_available) {
  _Static_assert(sizeof(MimeFirmware) +
                   FIRMWARE_ACPI_MAX * sizeof(MimeFirmwareTable) <= 0x1000u,
                 "firmware header exceeds one page");
  uint8_t *blob = firmware_alloc();
  if (!blob) {
    mime_error("cannot reserve memory for this machine's firmware");
    return false;
  }
  MimeFirmware *f = (MimeFirmware *)blob;
  f->magic = MIME_FIRMWARE_MAGIC;
  size_t tables_at = sizeof(MimeFirmware);
  size_t at = 0x1000u;
  take_smbios(f, blob, MIME_FIRMWARE_MAX, &at);
  take_edid(f, blob, MIME_FIRMWARE_MAX, &at);
  take_wbcl(f, blob, MIME_FIRMWARE_MAX, &at);
  take_nvme_smart(f, blob, MIME_FIRMWARE_MAX, &at);
  take_acpi(f, blob, MIME_FIRMWARE_MAX, &at, tables_at, tpm_available);
  const char *missing = !f->count
                          ? "acpi tables from /sys/firmware/acpi/tables"
                          : !f->smbios_length
                              ? "smbios from /sys/firmware/dmi/tables"
                              : nullptr;
  if (missing) {
    free(blob);
    mime_error("cannot read this machine's %s, so the machine does not start",
               missing);
    return false;
  }
  *out = f;
  *size = at;
  return true;
}

#else

bool mime_firmware_build(MimeFirmware **out, size_t *size,
                         bool tpm_available) {
  (void)out;
  (void)size;
  (void)tpm_available;
  return false;
}

#endif

static void loaded_acpi_checksum(uint8_t *tbl, uint32_t len)
{
  if (len < 36u) {
    return;
  }
  tbl[9] = 0;
  uint8_t sum = 0;
  for (uint32_t i = 0; i < len; i++) {
    sum = (uint8_t)(sum + tbl[i]);
  }
  tbl[9] = (uint8_t)(0u - sum);
}

static void firmware_isolate_header_page(uint8_t *blob, size_t *total_io)
{
  size_t total = *total_io;
  MimeFirmware *f = (MimeFirmware *)blob;
  if (f->count > FIRMWARE_ACPI_MAX) {
    return;
  }
  size_t hdr_end =
    sizeof(MimeFirmware) + (size_t)f->count * sizeof(MimeFirmwareTable);
  if (hdr_end > total) {
    return;
  }
  size_t min_off = total;
  if (f->smbios_length && f->smbios_offset < min_off) {
    min_off = f->smbios_offset;
  }
  if (f->edid_length && f->edid_offset < min_off) {
    min_off = f->edid_offset;
  }
  if (f->wbcl_length && f->wbcl_offset < min_off) {
    min_off = f->wbcl_offset;
  }
  if (f->smart_length && f->smart_offset < min_off) {
    min_off = f->smart_offset;
  }
  for (uint32_t i = 0; i < f->count; i++) {
    if (f->tables[i].length && f->tables[i].offset < min_off) {
      min_off = f->tables[i].offset;
    }
  }
  if (min_off >= 0x1000u || min_off < hdr_end || min_off >= total) {
    return;
  }
  size_t shift = (0x1000u - min_off + 63u) & ~(size_t)63u;
  if (shift > MIME_FIRMWARE_MAX - total) {
    return;
  }
  size_t old_total = total;
  memmove(blob + min_off + shift, blob + min_off, total - min_off);
  memset(blob + min_off, 0, shift);
  if (f->smbios_length && f->smbios_offset >= min_off) {
    f->smbios_offset += (uint32_t)shift;
  }
  if (f->edid_length && f->edid_offset >= min_off) {
    f->edid_offset += (uint32_t)shift;
  }
  if (f->wbcl_length && f->wbcl_offset >= min_off) {
    f->wbcl_offset += (uint32_t)shift;
  }
  if (f->smart_length && f->smart_offset >= min_off) {
    f->smart_offset += (uint32_t)shift;
  }
  uint64_t dsdt_pa = 0;
  uint64_t facs_pa = 0;
  for (uint32_t i = 0; i < f->count; i++) {
    if (f->tables[i].length && f->tables[i].offset >= min_off) {
      f->tables[i].offset += (uint32_t)shift;
    }
    if (f->tables[i].signature == 0x54445344u) {
      dsdt_pa = MIME_FIRMWARE_PHYS_BASE + f->tables[i].offset;
    }
    else if (f->tables[i].signature == 0x53434146u) {
      facs_pa = MIME_FIRMWARE_PHYS_BASE + f->tables[i].offset;
    }
  }
  total += shift;
  *total_io = total;
  uint64_t old_lo = MIME_FIRMWARE_PHYS_BASE + min_off;
  uint64_t old_hi = MIME_FIRMWARE_PHYS_BASE + old_total;
  for (uint32_t i = 0; i < f->count; i++) {
    MimeFirmwareTable *t = &f->tables[i];
    if ((size_t)t->offset + t->length > total) {
      continue;
    }
    uint8_t *tbl = blob + t->offset;
    if (t->signature == 0x50434146u && t->length >= 44u) {
      uint32_t zero32 = 0;
      if (t->length >= 140u) {
        memcpy(tbl + 36, &zero32, sizeof(zero32));
        memcpy(tbl + 132, &facs_pa, sizeof(facs_pa));
      }
      else if (facs_pa && facs_pa <= 0xFFFFFFFFull) {
        uint32_t facs32 = (uint32_t)facs_pa;
        memcpy(tbl + 36, &facs32, sizeof(facs32));
      }
      if (t->length >= 148u) {
        memcpy(tbl + 40, &zero32, sizeof(zero32));
        memcpy(tbl + 140, &dsdt_pa, sizeof(dsdt_pa));
      }
      else if (dsdt_pa && dsdt_pa <= 0xFFFFFFFFull) {
        uint32_t dsdt32 = (uint32_t)dsdt_pa;
        memcpy(tbl + 40, &dsdt32, sizeof(dsdt32));
      }
      loaded_acpi_checksum(tbl, t->length);
    }
    else if (t->signature == 0x54445358u && t->length >= 36u) {
      for (uint32_t pos = 36u; pos + 8u <= t->length; pos += 8u) {
        uint64_t pa = 0;
        memcpy(&pa, tbl + pos, sizeof(pa));
        if (pa >= old_lo && pa < old_hi) {
          pa += shift;
          memcpy(tbl + pos, &pa, sizeof(pa));
        }
      }
      loaded_acpi_checksum(tbl, t->length);
    }
  }
}

bool mime_firmware_load(const MimePaths *paths, MimeFirmware **out,
                        size_t *size) {
  char path[MIME_PATH_MAX];
  int fd = firmware_path(paths, path, sizeof(path))
             ? open(path, O_RDONLY | O_CLOEXEC)
             : -1;
  if (fd < 0)
    return false;
  uint8_t *blob = firmware_alloc();
  size_t total = 0;
  if (blob) {
    ssize_t got;
    while (total < MIME_FIRMWARE_MAX &&
           (got = read(fd, blob + total, MIME_FIRMWARE_MAX - total)) > 0)
      total += (size_t)got;
  }
  close(fd);
  if (blob && total > sizeof(MimeFirmware) &&
      ((MimeFirmware *)blob)->magic == MIME_FIRMWARE_MAGIC) {
    firmware_isolate_header_page(blob, &total);
    *out = (MimeFirmware *)blob;
    *size = total;
    return true;
  }
  free(blob);
  return false;
}

bool mime_firmware_save(const MimePaths *paths, const MimeFirmware *firmware,
                        size_t size) {
  char path[MIME_PATH_MAX];
  int fd = firmware_path(paths, path, sizeof(path))
             ? open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)
             : -1;
  bool saved = false;
  if (fd >= 0) {
    const uint8_t *src = (const uint8_t *)firmware;
    size_t written = 0;
    while (written < size) {
      ssize_t w = write(fd, src + written, size - written);
      if (w <= 0)
        break;
      written += (size_t)w;
    }
    saved = written == size;
    close(fd);
  }
  if (!saved) {
    mime_error("cannot write this machine's firmware to %s", path);
    unlink(path);
  }
  return saved;
}
