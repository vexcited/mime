#ifndef MIME_HOST_CODEC_H
#define MIME_HOST_CODEC_H

#include "vmm/vmm.h"

uint64_t mime_codec_hcall(MimeVm *vm, const uint64_t regs[6], uint64_t *value);
void mime_codec_close_all(void);

#endif
