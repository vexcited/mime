#pragma once

#include <stdbool.h>
#include <stdint.h>
#if defined(__x86_64__)
#include <cpuid.h>
#include <x86intrin.h>
#endif

#include "../mime_host.h"

#define MVK_REST_NS 4000u

static inline void mvk_pause(void)
{
#if defined(__x86_64__) || defined(__i386__)
  __asm__ volatile("pause");
#elif defined(__aarch64__)
  __asm__ volatile("yield");
#endif
}

/*
 * Rests until the line is written or about ns have passed. The core clocks
 * down and leaves its units to its other thread, which a spin does not. It
 * takes some 200 ns to go on after a write.
 */
#if defined(__x86_64__)
static inline bool mvk_rests(void)
{
  static int known;
  int rests = __atomic_load_n(&known, __ATOMIC_RELAXED);
  if (!rests) {
    unsigned a, b, c = 0, d;
    bool has = __get_cpuid(0x80000001, &a, &b, &c, &d) && (c >> 29 & 1);
    rests = has ? 1 : -1;
    __atomic_store_n(&known, rests, __ATOMIC_RELAXED);
  }
  return rests > 0;
}

__attribute__((target("mwaitx"))) static inline void
mvk_rest(const volatile uint64_t *at, uint64_t old, uint32_t ns)
{
  if (!mvk_rests()) {
    mvk_pause();
    return;
  }
  _mm_monitorx((void *)(uintptr_t)at, 0, 0);
  if (__atomic_load_n(at, __ATOMIC_ACQUIRE) == old)
    _mm_mwaitx(2, 0, ns * 3);
}
#else
static inline bool mvk_rests(void)
{
  return false;
}

static inline void mvk_rest(const volatile uint64_t *at, uint64_t old,
                            uint32_t ns)
{
  (void)at, (void)old, (void)ns;
  mvk_pause();
}
#endif

/* Waits for *at to change, false when ns pass first. */
static inline bool mvk_await(const volatile uint64_t *at, uint64_t old,
                             uint64_t ns)
{
  for (uint32_t i = 0; i < 32; i++) {
    if (__atomic_load_n(at, __ATOMIC_ACQUIRE) != old)
      return true;
    mvk_pause();
  }
  uint64_t until = mime_now_ns() + ns;
  uint32_t every = mvk_rests() ? 1 : 64;
  for (uint32_t i = 1;; i++) {
    if (__atomic_load_n(at, __ATOMIC_ACQUIRE) != old)
      return true;
    if (!(i % every) && mime_now_ns() >= until)
      return false;
    mvk_rest(at, old, MVK_REST_NS);
  }
}
