#include "microcode.h"

#include <stdio.h>
#include <stdlib.h>

/* what linux tells every user of the first processor's microcode: a hex number in a file, 0 when there is none. */
static uint64_t microcode_file(const char *name)
{
    char path[96], text[32] = {};
    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu0/microcode/%s", name);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    if (!fgets(text, sizeof(text), f))
        text[0] = 0;
    fclose(f);
    return strtoull(text, nullptr, 16);
}

static bool host_is_intel(void)
{
#if defined(__x86_64__)
  uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
  __asm__ volatile("cpuid"
                   : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                   : "a"(0u), "c"(0u));
  return ebx == 0x756E6547u && edx == 0x49656E69u && ecx == 0x6C65746Eu;
#else
  return false;
#endif
}

uint64_t mime_host_microcode(void)
{
  uint64_t ver = microcode_file("version");
  return host_is_intel() ? (ver << 32) : (ver & 0xFFFFFFFFull);
}

uint32_t mime_host_platform(void)
{
    return (uint32_t)microcode_file("processor_flags");
}
