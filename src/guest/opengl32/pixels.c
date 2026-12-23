/*
 * pixel transfer: rows between the application's format and type and the Metal format a texture is stored in. common
 * layouts are copied or swizzled directly, anything else goes through floats.
 */
#include "opengl32.h"

enum {
    MTL_A8 = 1,
    MTL_R8 = 10,
    MTL_R16 = 20,
    MTL_R16F = 25,
    MTL_RG8 = 30,
    MTL_R32UI = 53,
    MTL_R32F = 55,
    MTL_RG16 = 60,
    MTL_RG16F = 65,
    MTL_RGBA8 = 70,
    MTL_RGBA8_SRGB = 71,
    MTL_RGBA8UI = 73,
    MTL_BGRA8 = 80,
    MTL_BGRA8_SRGB = 81,
    MTL_RGB10A2 = 90,
    MTL_RG11B10F = 92,
    MTL_RG32F = 105,
    MTL_RGBA16 = 110,
    MTL_RGBA16F = 115,
    MTL_RGBA32F = 125,
};

float gl_half_to_float(uint16_t h)
{
    uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1F, m = h & 0x3FF, bits;
    if (e == 0) {
        float f = (float)m * (1.0f / 16777216.0f);
        return s ? -f : f;
    }
    bits = e == 31 ? s | 0x7F800000 | (m << 13) : s | ((e + 112) << 23) | (m << 13);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

/* Five bits of exponent and no sign, from the bits of a positive float.
 * Halves go to the even neighbour. The smallest values are cut, but not
 * the ones of blue. */
static uint32_t small_float(uint32_t bits, int mantissa)
{
  if (bits < 0x38800000) {
    float f;
    memcpy(&f, &bits, 4);
    return (uint32_t)(f * (float)(1u << (14 + mantissa)) +
                      (mantissa == 5 ? 0.5f : 0));
  }
  int drop = 23 - mantissa;
  uint32_t odd = (bits >> drop) & 1;
  return (bits - (112u << 23) + (1u << (drop - 1)) - 1 + odd) >> drop;
}

uint16_t gl_float_to_half(float f)
{
  uint32_t bits;
  memcpy(&bits, &f, 4);
  uint32_t sign = (bits >> 16) & 0x8000;
  bits &= 0x7fffffff;
  uint32_t h = bits > 0x7f800000 ? 0x7e00 : small_float(bits, 10);
  return (uint16_t)(sign | (bits <= 0x7f800000 && h > 0x7c00 ? 0x7c00 : h));
}

/* A finite value stays finite and a negative one is zero. */
static uint32_t float_to_unsigned(float f, int mantissa)
{
  uint32_t bits, infinite = 31u << mantissa;
  memcpy(&bits, &f, 4);
  if ((bits & 0x7fffffff) > 0x7f800000)
    return infinite | 1;
  if (bits >> 31)
    return 0;
  if (bits == 0x7f800000)
    return infinite;
  uint32_t v = small_float(bits, mantissa);
  return v < infinite ? v : infinite - 1;
}

static uint32_t encode_r11g11b10(const float c[3])
{
  return float_to_unsigned(c[0], 6) | float_to_unsigned(c[1], 6) << 11 |
         float_to_unsigned(c[2], 5) << 22;
}

static void decode_r11g11b10(uint32_t v, float c[3])
{
  c[0] = gl_half_to_float((uint16_t)((v & 0x7ff) << 4));
  c[1] = gl_half_to_float((uint16_t)((v >> 11 & 0x7ff) << 4));
  c[2] = gl_half_to_float((uint16_t)((v >> 22) << 5));
}

static float power_of_two(int e)
{
  uint32_t bits = (uint32_t)(e + 127) << 23;
  float f;
  memcpy(&f, &bits, 4);
  return f;
}

static uint32_t encode_rgb9e5(const float c[3])
{
  float v[3], most = 0;
  for (int i = 0; i < 3; i++) {
    v[i] = c[i] > 0 ? c[i] < 65408.0f ? c[i] : 65408.0f : 0;
    most = v[i] > most ? v[i] : most;
  }
  uint32_t bits;
  memcpy(&bits, &most, 4);
  int e = (int)(bits >> 23) - 127;
  e = (e < -16 ? -16 : e) + 16;
  if ((uint32_t)(most * power_of_two(24 - e) + 0.5f) == 512)
    e++;
  float scale = power_of_two(24 - e);
  return (uint32_t)(v[0] * scale + 0.5f) |
         (uint32_t)(v[1] * scale + 0.5f) << 9 |
         (uint32_t)(v[2] * scale + 0.5f) << 18 | (uint32_t)e << 27;
}

static void decode_rgb9e5(uint32_t v, float c[3])
{
  float scale = power_of_two((int)(v >> 27) - 24);
  for (int i = 0; i < 3; i++)
    c[i] = (float)(v >> (i * 9) & 511) * scale;
}

uint32_t gl_format_bytes(uint32_t f)
{
    switch (f) {
    case MTL_A8:
    case MTL_R8:
    case MTL_S8:
        return 1;
    case MTL_R16:
    case MTL_R16F:
    case MTL_RG8:
    case MTL_D16:
        return 2;
    case MTL_RGBA16:
    case MTL_RGBA16F:
    case MTL_RG32F:
        return 8;
    case MTL_RGBA32F:
        return 16;
    default:
        return 4;
    }
}

BOOL gl_format_is_depth(uint32_t f)
{
  return f >= MTL_D16 && f <= MTL_D32F_S8;
}

BOOL gl_format_has_stencil(uint32_t f)
{
  return f == MTL_S8 || f == MTL_D24_S8 || f == MTL_D32F_S8;
}

static uint32_t depth_of(uint32_t f)
{
  return f == MTL_D24_S8 ? MTL_D24 : f == MTL_D32F_S8 ? MTL_D32F : f;
}

BOOL gl_same_depth(uint32_t a, uint32_t b)
{
  return depth_of(a) == depth_of(b);
}

/* components of the client format, 0 if it is not a color format. */
static int components(GLenum format)
{
    switch (format) {
    case GL_RED:
    case GL_GREEN:
    case GL_BLUE:
    case GL_ALPHA:
    case GL_LUMINANCE:
    case GL_RED_INTEGER:
    case GL_GREEN_INTEGER:
    case GL_BLUE_INTEGER:
    case GL_DEPTH_COMPONENT:
    case GL_STENCIL_INDEX:
        return 1;
    case GL_RG:
    case GL_LUMINANCE_ALPHA:
    case GL_RG_INTEGER:
    case GL_DEPTH_STENCIL:
        return 2;
    case GL_RGB:
    case GL_BGR:
    case GL_RGB_INTEGER:
    case GL_BGR_INTEGER:
        return 3;
    case GL_RGBA:
    case GL_BGRA:
    case GL_RGBA_INTEGER:
    case GL_BGRA_INTEGER:
        return 4;
    default:
        return 0;
    }
}

static BOOL integer_format(GLenum format)
{
    return format == GL_RED_INTEGER || format == GL_GREEN_INTEGER || format == GL_BLUE_INTEGER ||
           format == GL_RG_INTEGER || format == GL_RGB_INTEGER || format == GL_BGR_INTEGER ||
           format == GL_RGBA_INTEGER || format == GL_BGRA_INTEGER;
}

static BOOL both_type(GLenum type)
{
  return type == GL_UNSIGNED_INT_24_8 ||
         type == GL_FLOAT_32_UNSIGNED_INT_24_8_REV;
}

GLenum gl_pixel_transfer_error(uint32_t mtl, GLenum format, GLenum type)
{
    BOOL integer = mtl == MTL_RGBA8UI || mtl == MTL_R32UI;
    if (integer != integer_format(format))
        return GL_INVALID_OPERATION;
    if (integer && type != GL_BYTE && type != GL_UNSIGNED_BYTE && type != GL_SHORT &&
        type != GL_UNSIGNED_SHORT && type != GL_INT && type != GL_UNSIGNED_INT)
        return GL_INVALID_OPERATION;
    if (both_type(type) != (format == GL_DEPTH_STENCIL))
        return GL_INVALID_OPERATION;
    BOOL depth = gl_format_is_depth(mtl) && mtl != MTL_S8;
    switch (format) {
    case GL_DEPTH_COMPONENT:
    case GL_DEPTH_STENCIL:
        return depth ? GL_NO_ERROR : GL_INVALID_OPERATION;
    case GL_STENCIL_INDEX:
        return gl_format_has_stencil(mtl) ? GL_NO_ERROR : GL_INVALID_OPERATION;
    default:
        return gl_format_is_depth(mtl) ? GL_INVALID_OPERATION : GL_NO_ERROR;
    }
}

static int64_t integer_component(const uint8_t *source, GLenum type, int component)
{
    switch (type) {
    case GL_BYTE: return ((const int8_t *)source)[component];
    case GL_UNSIGNED_BYTE: return source[component];
    case GL_SHORT: return ((const int16_t *)source)[component];
    case GL_UNSIGNED_SHORT: return ((const uint16_t *)source)[component];
    case GL_INT: return ((const int32_t *)source)[component];
    default: return ((const uint32_t *)source)[component];
    }
}

static void store_integer(uint8_t *destination, GLenum type, int component, int64_t value)
{
    int64_t minimum, maximum;
    switch (type) {
    case GL_BYTE: minimum = -128; maximum = 127; break;
    case GL_UNSIGNED_BYTE: minimum = 0; maximum = 255; break;
    case GL_SHORT: minimum = -32768; maximum = 32767; break;
    case GL_UNSIGNED_SHORT: minimum = 0; maximum = 65535; break;
    case GL_INT: minimum = -2147483647 - 1; maximum = 2147483647; break;
    default: minimum = 0; maximum = 0xffffffffll; break;
    }
    value = value < minimum ? minimum : value > maximum ? maximum : value;
    switch (type) {
    case GL_BYTE: ((int8_t *)destination)[component] = (int8_t)value; break;
    case GL_UNSIGNED_BYTE: destination[component] = (uint8_t)value; break;
    case GL_SHORT: ((int16_t *)destination)[component] = (int16_t)value; break;
    case GL_UNSIGNED_SHORT: ((uint16_t *)destination)[component] = (uint16_t)value; break;
    case GL_INT: ((int32_t *)destination)[component] = (int32_t)value; break;
    default: ((uint32_t *)destination)[component] = (uint32_t)value; break;
    }
}

static int integer_channel(GLenum format, int component)
{
    if (format == GL_GREEN_INTEGER) return 1;
    if (format == GL_BLUE_INTEGER) return 2;
    if ((format == GL_BGR_INTEGER || format == GL_BGRA_INTEGER) && component < 3)
        return 2 - component;
    return component;
}

/* integer transfers preserve all 32 bits without passing through normalized floats. */
static void unpack_integer(uint32_t mtl, uint8_t *dst, GLenum format, GLenum type, const uint8_t *src, uint32_t width)
{
    uint32_t source_bytes = gl_client_pixel_bytes(format, type);
    for (uint32_t x = 0; x < width; x++, src += source_bytes, dst += 4) {
        int64_t value[4] = {0, 0, 0, 1};
        for (int i = 0; i < components(format); i++)
            value[integer_channel(format, i)] = integer_component(src, type, i);
        if (mtl == MTL_R32UI)
            store_integer(dst, GL_UNSIGNED_INT, 0, value[0]);
        else
            for (int i = 0; i < 4; i++)
                store_integer(dst, GL_UNSIGNED_BYTE, i, value[i]);
    }
}

static void pack_integer(uint32_t mtl, const uint8_t *src, GLenum format, GLenum type, uint8_t *dst, uint32_t width)
{
    uint32_t destination_bytes = gl_client_pixel_bytes(format, type);
    for (uint32_t x = 0; x < width; x++, src += 4, dst += destination_bytes) {
        int64_t value[4] = {0, 0, 0, 1};
        if (mtl == MTL_R32UI)
            value[0] = *(const uint32_t *)src;
        else
            for (int i = 0; i < 4; i++)
                value[i] = src[i];
        for (int i = 0; i < components(format); i++)
            store_integer(dst, type, i, value[integer_channel(format, i)]);
    }
}

GlPixelOp gl_pixel_op(uint32_t mtl, GLenum format, GLenum type)
{
  if ((type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_INT_8_8_8_8_REV) &&
      (format == GL_RGBA || format == GL_BGRA)) {
    if (mtl == MTL_RGBA8 || mtl == MTL_RGBA8_SRGB)
      return format == GL_RGBA ? PIXEL_COPY : PIXEL_SWAP_RB;
    if (mtl == MTL_BGRA8 || mtl == MTL_BGRA8_SRGB)
      return format == GL_BGRA ? PIXEL_COPY : PIXEL_SWAP_RB;
  }

  BOOL same = FALSE;
  switch (type) {
    case GL_UNSIGNED_BYTE:
      same = (format == GL_RGBA_INTEGER && mtl == MTL_RGBA8UI)
          || (format == GL_RED && mtl == MTL_R8)
          || (format == GL_RG && mtl == MTL_RG8)
          || (format == GL_STENCIL_INDEX && mtl == MTL_S8);
      break;
    case GL_UNSIGNED_SHORT:
      same = format == GL_DEPTH_COMPONENT && mtl == MTL_D16;
      break;
    case GL_UNSIGNED_INT:
      same = format == GL_RED_INTEGER && mtl == MTL_R32UI;
      break;
    case GL_FLOAT:
      same = (format == GL_RGBA && mtl == MTL_RGBA32F)
          || (format == GL_RG && mtl == MTL_RG32F)
          || (format == GL_RED && mtl == MTL_R32F)
          || (format == GL_DEPTH_COMPONENT &&
              (mtl == MTL_D32F || mtl == MTL_D32F_S8));
      break;
    case GL_UNSIGNED_INT_10F_11F_11F_REV:
      same = format == GL_RGB && mtl == MTL_RG11B10F;
      break;
    case GL_UNSIGNED_INT_2_10_10_10_REV:
      same = format == GL_RGBA && mtl == MTL_RGB10A2;
      break;
    case GL_HALF_FLOAT:
      same = (format == GL_RGBA && mtl == MTL_RGBA16F)
          || (format == GL_RG && mtl == MTL_RG16F)
          || (format == GL_RED && mtl == MTL_R16F);
      break;
  }
  return same ? PIXEL_COPY : PIXEL_CONVERT;
}

typedef uint32_t Pixels __attribute__((vector_size(16), may_alias, aligned(1)));

static inline Pixels swap_rb(Pixels p)
{
  return (p & 0xff00ff00u) | ((p & 255u) << 16) | ((p >> 16) & 255u);
}

void gl_copy_bytes(uint8_t *dst, const uint8_t *src, SIZE_T bytes,
                   GlPixelOp op, SIZE_T uncached)
{
#if defined(__i386__) || defined(__x86_64__)
  if (bytes >= uncached && !((ULONG_PTR)dst & 15)) {
    typedef uint32_t Aligned __attribute__((vector_size(16), may_alias));
    while (bytes >= 64) {
      for (unsigned i = 0; i < 4; i++) {
        Pixels p = ((const Pixels *)src)[i];
        if (op == PIXEL_SWAP_RB)
          p = swap_rb(p);
        __builtin_nontemporal_store(p, (Aligned *)dst + i);
      }
      bytes -= 64;
      src += 64;
      dst += 64;
    }
    __asm__ volatile("sfence" ::: "memory");
  }
#else
  (void)uncached;
#endif
  if (op == PIXEL_COPY) {
    memcpy(dst, src, bytes);
    return;
  }

  while (bytes >= sizeof(Pixels)) {
    *(Pixels *)dst = swap_rb(*(const Pixels *)src);
    bytes -= sizeof(Pixels);
    src += sizeof(Pixels);
    dst += sizeof(Pixels);
  }
  while (bytes >= 4) {
    uint8_t r = src[0];
    dst[0] = src[2];
    dst[1] = src[1];
    dst[2] = r;
    dst[3] = src[3];
    bytes -= 4;
    src += 4;
    dst += 4;
  }
}

/* The first component is in the upper bits, or in the lower ones. */
typedef struct Packed {
  uint16_t type;
  uint8_t bytes, bits[4];
  BOOL reversed;
} Packed;

static const Packed g_packed[] = {
  {GL_UNSIGNED_BYTE_3_3_2, 1, {3, 3, 2}, FALSE},
  {GL_UNSIGNED_BYTE_2_3_3_REV, 1, {3, 3, 2}, TRUE},
  {GL_UNSIGNED_SHORT_5_6_5, 2, {5, 6, 5}, FALSE},
  {GL_UNSIGNED_SHORT_5_6_5_REV, 2, {5, 6, 5}, TRUE},
  {GL_UNSIGNED_SHORT_4_4_4_4, 2, {4, 4, 4, 4}, FALSE},
  {GL_UNSIGNED_SHORT_4_4_4_4_REV, 2, {4, 4, 4, 4}, TRUE},
  {GL_UNSIGNED_SHORT_5_5_5_1, 2, {5, 5, 5, 1}, FALSE},
  {GL_UNSIGNED_SHORT_1_5_5_5_REV, 2, {5, 5, 5, 1}, TRUE},
  {GL_UNSIGNED_INT_8_8_8_8, 4, {8, 8, 8, 8}, FALSE},
  {GL_UNSIGNED_INT_8_8_8_8_REV, 4, {8, 8, 8, 8}, TRUE},
  {GL_UNSIGNED_INT_10_10_10_2, 4, {10, 10, 10, 2}, FALSE},
  {GL_UNSIGNED_INT_2_10_10_10_REV, 4, {10, 10, 10, 2}, TRUE},
};

static const Packed *ten_bits(void)
{
  return &g_packed[ARRAYSIZE(g_packed) - 1];
}

static const Packed *packed_type(GLenum type)
{
  for (size_t i = 0; i < ARRAYSIZE(g_packed); i++)
    if (g_packed[i].type == type)
      return &g_packed[i];
  return nullptr;
}

uint32_t gl_client_pixel_bytes(GLenum format, GLenum type)
{
    switch (type) {
    case GL_UNSIGNED_INT_24_8:
    case GL_UNSIGNED_INT_10F_11F_11F_REV:
    case GL_UNSIGNED_INT_5_9_9_9_REV:
        return 4;
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
        return 8;
    default:
        break;
    }
    const Packed *packed = packed_type(type);
    if (packed)
        return packed->bytes;
    int n = components(format);
    switch (type) {
    case GL_UNSIGNED_BYTE:
    case GL_BYTE:
        return (uint32_t)n;
    case GL_UNSIGNED_SHORT:
    case GL_SHORT:
    case GL_HALF_FLOAT:
        return (uint32_t)n * 2;
    default:
        return (uint32_t)n * 4;
    }
}

/* ---------------------------------------------------------------- decode */

static uint32_t read_word(const uint8_t *p, unsigned bytes)
{
  return bytes == 1 ? p[0] : bytes == 2 ? *(const uint16_t *)p :
                                          *(const uint32_t *)p;
}

static void unpack_bits(const Packed *k, const uint8_t *p, float v[4])
{
  uint32_t word = read_word(p, k->bytes);
  unsigned shift = k->reversed ? 0 : k->bytes * 8;
  for (int i = 0; i < 4 && k->bits[i]; i++) {
    unsigned bits = k->bits[i];
    if (!k->reversed)
      shift -= bits;
    uint32_t most = (1u << bits) - 1;
    v[i] = (float)(word >> shift & most) / (float)most;
    if (k->reversed)
      shift += bits;
  }
}

/* one client pixel as rgba floats. */
static void decode(GLenum format, GLenum type, const Packed *packed, const uint8_t *p, float out[4])
{
    float c[4] = {0, 0, 0, 1};
    if (packed) {
        unpack_bits(packed, p, c);
        goto order;
    }
    switch (type) {
    case GL_UNSIGNED_INT_10F_11F_11F_REV:
        decode_r11g11b10(*(const uint32_t *)p, c);
        break;
    case GL_UNSIGNED_INT_5_9_9_9_REV:
        decode_rgb9e5(*(const uint32_t *)p, c);
        break;
    default: {
        int n = components(format);
        float v[4] = {0, 0, 0, 1};
        for (int i = 0; i < n; i++) {
            switch (type) {
            case GL_UNSIGNED_BYTE:
                v[i] = p[i] / 255.0f;
                break;
            case GL_BYTE:
                v[i] = ((const int8_t *)p)[i] / 127.0f;
                break;
            case GL_UNSIGNED_SHORT:
                v[i] = ((const uint16_t *)p)[i] / 65535.0f;
                break;
            case GL_SHORT:
                v[i] = ((const int16_t *)p)[i] / 32767.0f;
                break;
            case GL_UNSIGNED_INT:
                v[i] = (float)(((const uint32_t *)p)[i] / 4294967295.0);
                break;
            case GL_INT:
                v[i] = (float)(((const int32_t *)p)[i] / 2147483647.0);
                break;
            case GL_HALF_FLOAT:
                v[i] = gl_half_to_float(((const uint16_t *)p)[i]);
                break;
            default:
                v[i] = ((const float *)p)[i];
                break;
            }
        }
        switch (format) {
        case GL_ALPHA:
            c[3] = v[0];
            break;
        case GL_LUMINANCE:
            c[0] = c[1] = c[2] = v[0];
            break;
        case GL_LUMINANCE_ALPHA:
            c[0] = c[1] = c[2] = v[0];
            c[3] = v[1];
            break;
        case GL_GREEN:
            c[1] = v[0];
            break;
        case GL_BLUE:
            c[2] = v[0];
            break;
        case GL_BGR:
        case GL_BGRA:
            c[0] = v[2];
            c[1] = v[1];
            c[2] = v[0];
            c[3] = n == 4 ? v[3] : 1;
            break;
        default:
            for (int i = 0; i < n; i++)
                c[i] = v[i];
            break;
        }
        break;
    }
    }
    memcpy(out, c, sizeof(c));
    return;
order:
    if (format == GL_BGRA || format == GL_BGR) {
        float t = c[0];
        c[0] = c[2];
        c[2] = t;
    }
    memcpy(out, c, sizeof(c));
}

static uint8_t to8(float v)
{
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static uint16_t to16(float v)
{
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    return (uint16_t)(v * 65535.0f + 0.5f);
}

static void pack_bits(const Packed *k, const float v[4], uint8_t *p)
{
  uint32_t word = 0;
  unsigned shift = k->reversed ? 0 : k->bytes * 8;
  for (int i = 0; i < 4 && k->bits[i]; i++) {
    unsigned bits = k->bits[i];
    if (!k->reversed)
      shift -= bits;
    float f = v[i] > 0 ? v[i] < 1 ? v[i] : 1 : 0;
    word |= (uint32_t)(f * (float)((1u << bits) - 1) + 0.5f) << shift;
    if (k->reversed)
      shift += bits;
  }
  if (k->bytes == 1)
    p[0] = (uint8_t)word;
  else if (k->bytes == 2)
    *(uint16_t *)p = (uint16_t)word;
  else
    *(uint32_t *)p = word;
}

/* one texel of the Metal format from rgba floats. the source format decides where luminance and alpha land. */
static void encode_texel(uint32_t f, GLenum src_format, const float c[4], uint8_t *d)
{
    float r = c[0];
    if (src_format == GL_ALPHA)
        r = c[3];
    switch (f) {
    case MTL_A8:
        d[0] = to8(c[3]);
        break;
    case MTL_R8:
        d[0] = to8(r);
        break;
    case MTL_RG8:
        d[0] = to8(r);
        d[1] = to8(src_format == GL_LUMINANCE_ALPHA ? c[3] : c[1]);
        break;
    case MTL_R16:
        *(uint16_t *)d = to16(r);
        break;
    case MTL_RG16:
        ((uint16_t *)d)[0] = to16(c[0]);
        ((uint16_t *)d)[1] = to16(c[1]);
        break;
    case MTL_R16F:
        *(uint16_t *)d = gl_float_to_half(r);
        break;
    case MTL_RG16F:
        ((uint16_t *)d)[0] = gl_float_to_half(c[0]);
        ((uint16_t *)d)[1] = gl_float_to_half(c[1]);
        break;
    case MTL_R32F:
        *(float *)d = r;
        break;
    case MTL_RG32F:
        ((float *)d)[0] = c[0];
        ((float *)d)[1] = c[1];
        break;
    case MTL_RGBA16F:
        for (int i = 0; i < 4; i++)
            ((uint16_t *)d)[i] = gl_float_to_half(c[i]);
        break;
    case MTL_RGBA16:
        for (int i = 0; i < 4; i++)
            ((uint16_t *)d)[i] = to16(c[i]);
        break;
    case MTL_RGBA32F:
        memcpy(d, c, 16);
        break;
    case MTL_RGB10A2:
        pack_bits(ten_bits(), c, d);
        break;
    case MTL_RG11B10F:
        *(uint32_t *)d = encode_r11g11b10(c);
        break;
    case MTL_BGRA8:
    case MTL_BGRA8_SRGB:
        d[0] = to8(c[2]);
        d[1] = to8(c[1]);
        d[2] = to8(c[0]);
        d[3] = to8(c[3]);
        break;
    default:
        d[0] = to8(c[0]);
        d[1] = to8(c[1]);
        d[2] = to8(c[2]);
        d[3] = to8(c[3]);
        break;
    }
}

static void decode_texel(uint32_t f, const uint8_t *s, float c[4])
{
    c[0] = c[1] = c[2] = 0;
    c[3] = 1;
    switch (f) {
    case MTL_A8:
        c[3] = s[0] / 255.0f;
        break;
    case MTL_R8:
        c[0] = s[0] / 255.0f;
        break;
    case MTL_RG8:
        c[0] = s[0] / 255.0f;
        c[1] = s[1] / 255.0f;
        break;
    case MTL_R16:
    case MTL_RG16:
    case MTL_RGBA16:
        for (int i = 0; i < (f == MTL_R16 ? 1 : f == MTL_RG16 ? 2 : 4); i++)
            c[i] = ((const uint16_t *)s)[i] * (1.0f / 65535.0f);
        break;
    case MTL_R16F:
        c[0] = gl_half_to_float(*(const uint16_t *)s);
        break;
    case MTL_RG16F:
        c[0] = gl_half_to_float(((const uint16_t *)s)[0]);
        c[1] = gl_half_to_float(((const uint16_t *)s)[1]);
        break;
    case MTL_R32F:
        c[0] = *(const float *)s;
        break;
    case MTL_RGB10A2:
        for (int i = 0; i < 3; i++)
            c[i] = (*(const uint32_t *)s >> i * 10 & 1023) * (1.0f / 1023.0f);
        c[3] = (s[3] >> 6) * (1.0f / 3.0f);
        break;
    case MTL_RG11B10F:
        decode_r11g11b10(*(const uint32_t *)s, c);
        break;
    case MTL_RG32F:
        c[0] = ((const float *)s)[0];
        c[1] = ((const float *)s)[1];
        break;
    case MTL_RGBA16F:
        for (int i = 0; i < 4; i++)
            c[i] = gl_half_to_float(((const uint16_t *)s)[i]);
        break;
    case MTL_RGBA32F:
        memcpy(c, s, 16);
        break;
    case MTL_BGRA8:
    case MTL_BGRA8_SRGB:
        c[0] = s[2] / 255.0f;
        c[1] = s[1] / 255.0f;
        c[2] = s[0] / 255.0f;
        c[3] = s[3] / 255.0f;
        break;
    default:
        for (int i = 0; i < 4; i++)
            c[i] = s[i] / 255.0f;
        break;
    }
}

/* writes rgba floats as one client pixel. */
static void encode_client(GLenum format, GLenum type, const Packed *packed, const float c[4], uint8_t *p)
{
    float v[4];
    int n = components(format);
    switch (format) {
    case GL_ALPHA:
        v[0] = c[3];
        break;
    case GL_LUMINANCE:
        v[0] = c[0];
        break;
    case GL_LUMINANCE_ALPHA:
        v[0] = c[0];
        v[1] = c[3];
        break;
    case GL_GREEN:
        v[0] = c[1];
        break;
    case GL_BLUE:
        v[0] = c[2];
        break;
    case GL_BGR:
    case GL_BGRA:
        v[0] = c[2];
        v[1] = c[1];
        v[2] = c[0];
        v[3] = c[3];
        break;
    default:
        memcpy(v, c, sizeof(v));
        break;
    }
    if (packed) {
        pack_bits(packed, v, p);
        return;
    }
    if (type == GL_UNSIGNED_INT_10F_11F_11F_REV) {
        *(uint32_t *)p = encode_r11g11b10(v);
        return;
    }
    if (type == GL_UNSIGNED_INT_5_9_9_9_REV) {
        *(uint32_t *)p = encode_rgb9e5(v);
        return;
    }
    for (int i = 0; i < n; i++) {
        switch (type) {
        case GL_UNSIGNED_BYTE:
            p[i] = to8(v[i]);
            break;
        case GL_BYTE:
            ((int8_t *)p)[i] = (int8_t)(v[i] * 127.0f);
            break;
        case GL_UNSIGNED_SHORT:
            ((uint16_t *)p)[i] = to16(v[i]);
            break;
        case GL_SHORT:
            ((int16_t *)p)[i] = (int16_t)(v[i] * 32767.0f);
            break;
        case GL_UNSIGNED_INT:
            ((uint32_t *)p)[i] = (uint32_t)((double)(v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i]) * 4294967295.0);
            break;
        case GL_INT:
            ((int32_t *)p)[i] = (int32_t)((double)v[i] * 2147483647.0);
            break;
        case GL_HALF_FLOAT:
            ((uint16_t *)p)[i] = gl_float_to_half(v[i]);
            break;
        default:
            ((float *)p)[i] = v[i];
            break;
        }
    }
}

/* ---------------------------------------------------------------- integers */

/* Between most kinds of unsigned pixels the driver repeats the bits of a
 * component or cuts them, and rounds nothing. All of them meet at 16 bits. */
static BOOL whole_texel(uint32_t f)
{
  switch (f) {
    case MTL_A8:
    case MTL_R8:
    case MTL_RG8:
    case MTL_RGBA8:
    case MTL_RGBA8_SRGB:
    case MTL_BGRA8:
    case MTL_BGRA8_SRGB:
    case MTL_R16:
    case MTL_RG16:
    case MTL_RGBA16:
    case MTL_RGB10A2:
      return TRUE;
    default:
      return FALSE;
  }
}

static BOOL whole_pair(uint32_t f, GLenum type, const Packed *packed)
{
  if (!whole_texel(f) || (f == MTL_RGB10A2 && type == GL_UNSIGNED_SHORT))
    return FALSE;
  return packed || type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT ||
         type == GL_UNSIGNED_INT;
}

static uint16_t widen(uint32_t v, unsigned bits)
{
  v <<= 16 - bits;
  while (bits < 16) {
    v |= v >> bits;
    bits *= 2;
  }
  return (uint16_t)v;
}

static void whole_unpack(const Packed *k, const uint8_t *p, uint16_t v[4])
{
  uint32_t word = read_word(p, k->bytes);
  unsigned shift = k->reversed ? 0 : k->bytes * 8;
  for (int i = 0; i < 4 && k->bits[i]; i++) {
    unsigned bits = k->bits[i];
    if (!k->reversed)
      shift -= bits;
    v[i] = widen(word >> shift & ((1u << bits) - 1), bits);
    if (k->reversed)
      shift += bits;
  }
}

static void whole_pack(const Packed *k, const uint16_t v[4], uint8_t *p)
{
  uint32_t word = 0;
  unsigned shift = k->reversed ? 0 : k->bytes * 8;
  for (int i = 0; i < 4 && k->bits[i]; i++) {
    unsigned bits = k->bits[i];
    if (!k->reversed)
      shift -= bits;
    word |= (uint32_t)(v[i] >> (16 - bits)) << shift;
    if (k->reversed)
      shift += bits;
  }
  if (k->bytes == 1)
    p[0] = (uint8_t)word;
  else if (k->bytes == 2)
    *(uint16_t *)p = (uint16_t)word;
  else
    *(uint32_t *)p = word;
}

/* The channel of each component of a client pixel. */
static const uint8_t *channels_of(GLenum format)
{
  static const uint8_t straight[4] = {0, 1, 2, 3}, swapped[4] = {2, 1, 0, 3};
  static const uint8_t alone[4][1] = {{0}, {1}, {2}, {3}}, both[2] = {0, 3};
  switch (format) {
    case GL_GREEN: return alone[1];
    case GL_BLUE: return alone[2];
    case GL_ALPHA: return alone[3];
    case GL_LUMINANCE_ALPHA: return both;
    case GL_BGR:
    case GL_BGRA: return swapped;
    default: return straight;
  }
}

static void whole_read(GLenum type, const Packed *packed, const uint8_t *p,
                       const uint8_t *channels, int n, uint16_t c[4])
{
  uint16_t v[4] = {0, 0, 0, 0xffff};
  if (packed)
    whole_unpack(packed, p, v);
  for (int i = 0; i < n; i++) {
    if (type == GL_UNSIGNED_BYTE)
      v[i] = (uint16_t)(p[i] * 0x101);
    else if (type == GL_UNSIGNED_SHORT)
      v[i] = ((const uint16_t *)p)[i];
    else if (type == GL_UNSIGNED_INT)
      v[i] = (uint16_t)(((const uint32_t *)p)[i] >> 16);
    c[channels[i]] = v[i];
  }
}

static void whole_write(GLenum type, const Packed *packed, uint8_t *p,
                        const uint8_t *channels, int n, const uint16_t c[4])
{
  uint16_t v[4] = {0};
  for (int i = 0; i < n; i++) {
    v[i] = c[channels[i]];
    if (type == GL_UNSIGNED_BYTE)
      p[i] = (uint8_t)(v[i] >> 8);
    else if (type == GL_UNSIGNED_SHORT)
      ((uint16_t *)p)[i] = v[i];
    else if (type == GL_UNSIGNED_INT)
      ((uint32_t *)p)[i] = v[i] * 0x10001u;
  }
  if (packed)
    whole_pack(packed, v, p);
}

static void whole_load(uint32_t f, const uint8_t *s, uint16_t c[4])
{
  int n = f == MTL_R16 ? 1 : f == MTL_RG16 ? 2 : 4;
  switch (f) {
    case MTL_A8:
      c[3] = (uint16_t)(s[0] * 0x101);
      break;
    case MTL_RG8:
      c[1] = (uint16_t)(s[1] * 0x101);
      [[fallthrough]];
    case MTL_R8:
      c[0] = (uint16_t)(s[0] * 0x101);
      break;
    case MTL_BGRA8:
    case MTL_BGRA8_SRGB:
      for (int i = 0; i < 4; i++)
        c[i < 3 ? 2 - i : 3] = (uint16_t)(s[i] * 0x101);
      break;
    case MTL_RGB10A2:
      whole_unpack(ten_bits(), s, c);
      break;
    case MTL_R16:
    case MTL_RG16:
    case MTL_RGBA16:
      for (int i = 0; i < n; i++)
        c[i] = ((const uint16_t *)s)[i];
      break;
    default:
      for (int i = 0; i < 4; i++)
        c[i] = (uint16_t)(s[i] * 0x101);
      break;
  }
}

static void whole_store(uint32_t f, const uint16_t c[4], uint8_t *d)
{
  int n = f == MTL_R16 ? 1 : f == MTL_RG16 ? 2 : 4;
  switch (f) {
    case MTL_A8:
      d[0] = (uint8_t)(c[3] >> 8);
      break;
    case MTL_RG8:
      d[1] = (uint8_t)(c[1] >> 8);
      [[fallthrough]];
    case MTL_R8:
      d[0] = (uint8_t)(c[0] >> 8);
      break;
    case MTL_BGRA8:
    case MTL_BGRA8_SRGB:
      for (int i = 0; i < 4; i++)
        d[i] = (uint8_t)(c[i < 3 ? 2 - i : 3] >> 8);
      break;
    case MTL_RGB10A2:
      whole_pack(ten_bits(), c, d);
      break;
    case MTL_R16:
    case MTL_RG16:
    case MTL_RGBA16:
      for (int i = 0; i < n; i++)
        ((uint16_t *)d)[i] = c[i];
      break;
    default:
      for (int i = 0; i < 4; i++)
        d[i] = (uint8_t)(c[i] >> 8);
      break;
  }
}

/* ---------------------------------------------------------------- rows */

void gl_unpack_row(uint32_t dst_format, uint8_t *dst, GLenum format, GLenum type, const uint8_t *src, uint32_t width,
                   BOOL alpha)
{
    GlPixelOp op = gl_pixel_op(dst_format, format, type);
    if (op != PIXEL_CONVERT) {
      gl_copy_bytes(dst, src, (SIZE_T)width * gl_format_bytes(dst_format),
                    op, UNCACHED_HEAP);
      return;
    }
    if (dst_format == MTL_S8) {
      gl_unpack_stencil_row(dst, type, src, width);
      return;
    }
    if (gl_format_is_depth(dst_format)) {
      gl_unpack_depth_row(dst_format, dst, type, src, width);
      return;
    }
    if (dst_format == MTL_RGBA8UI || dst_format == MTL_R32UI) {
        unpack_integer(dst_format, dst, format, type, src, width);
        return;
    }
    if (type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_INT_8_8_8_8_REV) {
        if ((format == GL_RGB || format == GL_BGR) && dst_format == MTL_RGBA8) {
            int r = format == GL_RGB ? 0 : 2, b = 2 - r;
            for (uint32_t x = 0; x < width; x++, src += 3, dst += 4) {
                dst[0] = src[r];
                dst[1] = src[1];
                dst[2] = src[b];
                dst[3] = 255;
            }
            return;
        }
        if (dst_format == MTL_R8 && components(format) == 1) {
            memcpy(dst, src, width);
            return;
        }
        if (dst_format == MTL_RG8 && components(format) == 2) {
            memcpy(dst, src, (SIZE_T)width * 2);
            return;
        }
    }
    uint32_t sb = gl_client_pixel_bytes(format, type), db = gl_format_bytes(dst_format);
    const Packed *packed = packed_type(type);
    if (whole_pair(dst_format, type, packed) &&
        !(packed && packed->bits[0] == 5 && gl_format_bytes(dst_format) <= 4 &&
          dst_format != MTL_RGB10A2)) {
      const uint8_t *channels = channels_of(format);
      int n = components(format);
      BOOL gray = format == GL_LUMINANCE || format == GL_LUMINANCE_ALPHA;
      BOOL second = alpha ||
                    (format == GL_LUMINANCE_ALPHA && dst_format == MTL_RG8);
      BOOL first = format == GL_ALPHA &&
                   (dst_format == MTL_R8 || dst_format == MTL_RG8 ||
                    dst_format == MTL_R16);
      for (uint32_t x = 0; x < width; x++, src += sb, dst += db) {
        uint16_t c[4] = {0, 0, 0, 0xffff};
        whole_read(type, packed, src, channels, n, c);
        if (gray)
          c[1] = c[2] = c[0];
        if (second)
          c[1] = c[3];
        if (first)
          c[0] = c[3];
        whole_store(dst_format, c, dst);
      }
      return;
    }
    for (uint32_t x = 0; x < width; x++, src += sb, dst += db) {
        float c[4];
        decode(format, type, packed, src, c);
        if (alpha)
            c[1] = c[3];
        encode_texel(dst_format, format, c, dst);
    }
}

void gl_pack_row(uint32_t src_format, const uint8_t *src, GLenum format, GLenum type, uint8_t *dst, uint32_t width)
{
    if (src_format == MTL_RGBA8UI || src_format == MTL_R32UI) {
        pack_integer(src_format, src, format, type, dst, width);
        return;
    }
    GlPixelOp op = gl_pixel_op(src_format, format, type);
    if (op != PIXEL_CONVERT) {
      gl_copy_bytes(dst, src, (SIZE_T)width * gl_format_bytes(src_format),
                    op, ALWAYS_CACHED);
      return;
    }
    uint32_t sb = gl_format_bytes(src_format), db = gl_client_pixel_bytes(format, type);
    if (src_format == MTL_S8) {
      gl_pack_stencil_row(src, type, dst, width);
      return;
    }
    if (gl_format_is_depth(src_format)) {
      gl_pack_depth_row(src_format, src, type, dst, width);
      return;
    }
    const Packed *packed = packed_type(type);
    if (whole_pair(src_format, type, packed) &&
        !(packed && packed->bits[0] != 8 && src_format == MTL_RGBA16)) {
      const uint8_t *channels = channels_of(format);
      int n = components(format);
      for (uint32_t x = 0; x < width; x++, src += sb, dst += db) {
        uint16_t c[4] = {0, 0, 0, 0xffff};
        whole_load(src_format, src, c);
        whole_write(type, packed, dst, channels, n, c);
      }
      return;
    }
    for (uint32_t x = 0; x < width; x++, src += sb, dst += db) {
        float c[4];
        decode_texel(src_format, src, c);
        encode_client(format, type, packed, c, dst);
    }
}
