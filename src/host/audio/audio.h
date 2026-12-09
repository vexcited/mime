#ifndef MIME_HOST_AUDIO_H
#define MIME_HOST_AUDIO_H

#include "../vmm/vmm.h"

/* points the audio library at the session's sound server, before the daemon starts threads. */
void mime_audio_prepare(void);
/*
 * hypercalls of the audio streams, MIME_HC_STATUS_* results. a stream belongs to the guest process of that id, whose
 * image is the UTF-16 dos path at image_pa.
 */
uint64_t mime_audio_open(MimeVm *vm, uint64_t pa, uint64_t size, uint32_t pid, uint64_t image_pa, uint32_t image_chars,
                         uint64_t *stream);
uint64_t mime_audio_start(uint64_t stream, uint64_t running);
void mime_audio_close(uint64_t stream);
/* writes the devices of one direction, besides the default one, as a MimeAudioDeviceList. */
uint64_t mime_audio_devices(MimeVm *vm, uint64_t pa, uint64_t size, bool capture);
void mime_audio_close_all(void);

#endif
