#pragma once

#include <stdint.h>
#include <string.h>

enum {
  MIME_CPU_AMD = 1u << 0,
  MIME_CPU_INTEL = 1u << 1,
  MIME_CPU_OTHER = 1u << 2,
  MIME_GPU_AMD = 1u << 3,
  MIME_GPU_INTEL = 1u << 4,
  MIME_GPU_NVIDIA = 1u << 5,
  MIME_GPU_OTHER = 1u << 6
};

static inline uint32_t mime_cpu_mask(const char *vendor) {
  if (!strcmp(vendor, "AuthenticAMD"))
    return MIME_CPU_AMD;
  if (!strcmp(vendor, "GenuineIntel"))
    return MIME_CPU_INTEL;
  return MIME_CPU_OTHER;
}

static inline uint32_t mime_gpu_mask(uint32_t vendor) {
  switch (vendor) {
    case 0x1002: return MIME_GPU_AMD;
    case 0x8086: return MIME_GPU_INTEL;
    case 0x10de: return MIME_GPU_NVIDIA;
    default: return MIME_GPU_OTHER;
  }
}
