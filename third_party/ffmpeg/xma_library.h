// SPDX-License-Identifier: MIT
// The interface of libxma.dylib: FFmpeg's XMA decoder for one stream of one or two channels.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct XmaLibrary XmaLibrary;
XmaLibrary *xma_library_open(int sample_rate, int channels);      // null: no memory or a bad format
void xma_library_close(XmaLibrary *);
void xma_library_flush(XmaLibrary *);                             // the next packet starts a new stream
// Decodes one packet of up to 2048 bytes; size 0 ends the stream and gives its last samples. Writes at most `capacity`
// samples per channel to out[0] (and out[1]), about -1..1. Returns the samples per channel, or -1 for damaged data.
int xma_library_decode(XmaLibrary *, const uint8_t *packet, int size, float *const *out, int capacity);
#ifdef __cplusplus
}
#endif
