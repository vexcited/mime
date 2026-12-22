#pragma once

#include "nt.h"

/*
 * The pause of a spin that waits for the host, round by round. The host's
 * processor counts the pauses that follow each other within 128 cycles and,
 * at 3000, leaves the guest to look for the holder of a lock. Such a wait has
 * none, and rows of pauses with a gap between never get there.
 */
static inline void host_spin(unsigned round)
{
#if defined(__x86_64__) || defined(__i386__)
  if (round % 64 == 63) {
    uint64_t since = __builtin_ia32_rdtsc();
    while (__builtin_ia32_rdtsc() - since < 512)
      ;
    return;
  }
#endif
  YieldProcessor();
}

/*
 * Waits a moment for the host to write a value. The core rests meanwhile and
 * goes on some 200 ns after the write, where it has mwaitx.
 */
static inline void host_rest(volatile uint64_t *at, uint64_t old,
                            unsigned round)
{
#if defined(__x86_64__) || defined(__i386__)
  static int known;
  int rests = __atomic_load_n(&known, __ATOMIC_RELAXED);
  if (!rests) {
    uint32_t a = 0x80000001, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    rests = c >> 29 & 1 ? 1 : -1;
    __atomic_store_n(&known, rests, __ATOMIC_RELAXED);
  }
  if (rests > 0 && round >= 32) {
    __asm__ volatile("monitorx" ::"a"(at), "c"(0), "d"(0) : "memory");
    if (__atomic_load_n(at, __ATOMIC_ACQUIRE) == old)
      __asm__ volatile("mwaitx" ::"a"(0), "b"(12000), "c"(2) : "memory");
    return;
  }
#endif
  host_spin(round);
}
