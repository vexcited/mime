#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static uint64_t host_random_u64(void);

#define IMAGE_SCN_CNT_UNINITIALIZED_DATA 0x00000080u
#define IMAGE_SCN_MEM_DISCARDABLE 0x02000000u
#define IMAGE_SCN_MEM_EXECUTE 0x20000000u
#define IMAGE_SCN_MEM_WRITE 0x80000000u

static bool is_padding(uint32_t chars)
{
  return (chars & IMAGE_SCN_CNT_UNINITIALIZED_DATA) &&
         (chars & IMAGE_SCN_MEM_DISCARDABLE);
}

static inline uint16_t rd16(const uint8_t *p)
{
  return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t rd32(const uint8_t *p)
{
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

static inline uint64_t rd64(const uint8_t *p)
{
  return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32;
}

static bool apply_relocations(uint8_t *image, uint32_t image_size,
                              uint32_t reloc_rva, uint32_t reloc_size,
                              int64_t delta)
{
  uint32_t off = 0;
  while (off + 8 <= reloc_size) {
    uint32_t page = rd32(image + reloc_rva + off);
    uint32_t block = rd32(image + reloc_rva + off + 4);
    if (block < 8 || off + block > reloc_size)
      return false;
    for (uint32_t i = 8; i + 2 <= block; i += 2) {
      uint16_t entry = rd16(image + reloc_rva + off + i);
      uint32_t type = entry >> 12;
      uint32_t rva = page + (entry & 0xFFF);
      if (type == 0)
        continue;
      if (type != 10 || rva + 8 > image_size)
        return false;
      uint64_t v = rd64(image + rva) + (uint64_t)delta;
      memcpy(image + rva, &v, 8);
    }
    off += block;
  }
  return true;
}

static void init_kernel_security_cookie(uint8_t *image, uint64_t span,
                                        uint64_t kernel_virt,
                                        const uint8_t *opt, uint16_t opt_size,
                                        uint64_t *cookie_out)
{
  *cookie_out = 0;
  if (opt_size < 112 + 11 * 8)
    return;
  uint32_t lc_rva = rd32(opt + 112 + 10 * 8);
  uint32_t lc_size = rd32(opt + 112 + 10 * 8 + 4);
  if (!lc_rva || lc_size < 0x60 || (uint64_t)lc_rva + 0x60 > span)
    return;
  uint32_t struct_size = rd32(image + lc_rva);
  if (struct_size < 0x60)
    return;
  uint64_t cookie_va = rd64(image + lc_rva + 0x58);
  if (cookie_va < kernel_virt || cookie_va - kernel_virt + 8 > span)
    return;
  uint64_t off = cookie_va - kernel_virt;
  uint64_t cur = rd64(image + off);
  if (cur != 0 && cur != 0x00002B992DDFA232ull) {
    *cookie_out = cur;
    return;
  }
  uint64_t cookie = host_random_u64() & 0x0000FFFFFFFFFFFFull;
  if (!cookie || cookie == 0x00002B992DDFA232ull)
    cookie ^= 0x0000123456789ABCull;
  memcpy(image + off, &cookie, sizeof(cookie));
  if (off + 16 <= span) {
    uint64_t comp = rd64(image + off + 8);
    if (comp == ~0x00002B992DDFA232ull) {
      uint64_t new_comp = ~cookie;
      memcpy(image + off + 8, &new_comp, sizeof(new_comp));
    }
  }
  *cookie_out = cookie;
}
