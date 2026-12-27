// SPDX-License-Identifier: MIT
#include "xma_library.h"
#include <string.h>
#include "libavcodec/avcodec.h"
#include "libavutil/channel_layout.h"
#include "libavutil/log.h"
#include "libavutil/mem.h"

struct XmaLibrary { AVCodecContext *codec; AVPacket *packet; AVFrame *frame; int channels; uint8_t input[2048 + AV_INPUT_BUFFER_PADDING_SIZE]; };

XmaLibrary *xma_library_open(int sample_rate, int channels)
{
    enum { EXTRADATA = 28 };                        // XMAWAVEFORMAT with one stream
    if (channels < 1 || channels > 2) return NULL;
    av_log_set_level(AV_LOG_QUIET);
    XmaLibrary *x = av_mallocz(sizeof *x);
    if (!x) return NULL;
    x->channels = channels;
    x->packet = av_packet_alloc();
    x->frame = av_frame_alloc();
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_XMA1);
    x->codec = avcodec_alloc_context3(codec);
    if (x->packet && x->frame && x->codec && (x->codec->extradata = av_mallocz(EXTRADATA + AV_INPUT_BUFFER_PADDING_SIZE)))
    {
        x->codec->extradata_size = EXTRADATA;
        x->codec->extradata[4] = 1;
        x->codec->extradata[8 + 17] = (uint8_t)channels;
        x->codec->sample_rate = sample_rate;
        x->codec->block_align = 2048;
        x->codec->thread_count = 1;
        x->codec->flags2 = AV_CODEC_FLAG2_SKIP_MANUAL;   // every sample, no trimming
        av_channel_layout_default(&x->codec->ch_layout, channels);
        if (avcodec_open2(x->codec, codec, NULL) >= 0) return x;
    }
    xma_library_close(x);
    return NULL;
}

void xma_library_close(XmaLibrary *x)
{
    if (!x) return;
    avcodec_free_context(&x->codec);
    av_frame_free(&x->frame);
    av_packet_free(&x->packet);
    av_free(x);
}

void xma_library_flush(XmaLibrary *x) { avcodec_flush_buffers(x->codec); }

int xma_library_decode(XmaLibrary *x, const uint8_t *packet, int size, float *const *out, int capacity)
{
    if (size < 0 || size > 2048) return -1;
    if (size)
    {
        memcpy(x->input, packet, (size_t)size);
        memset(x->input + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    }
    x->packet->data = size ? x->input : NULL;
    x->packet->size = size;
    if (avcodec_send_packet(x->codec, size ? x->packet : NULL) < 0) return -1;
    int samples = 0, result;
    while ((result = avcodec_receive_frame(x->codec, x->frame)) >= 0)
    {
        int n = x->frame->nb_samples;
        if (n > capacity - samples) n = capacity - samples;
        for (int c = 0; c < x->channels; c++) memcpy(out[c] + samples, x->frame->extended_data[c], (size_t)n * sizeof(float));
        samples += n;
    }
    return result == AVERROR(EAGAIN) || result == AVERROR_EOF ? samples : -1;
}
