/*
 * Host H.264 and AAC software decoding behind MIME_HC_CODEC for Mime's dual-entry
 * Media Foundation transforms (msmpeg2vdec.dll and MSAudDecMFT.dll).
 */
#include "codec.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef MIME_HAS_FFMPEG
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#define CODEC_MAX_SLOTS 64
#define CODEC_MAX_PACKET (16u << 20)

typedef struct CodecSlot {
    bool used;
    uint32_t codec_id;
    uint32_t out_float;
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *pkt;
    SwrContext *swr;
    struct SwsContext *sws;
    int sws_w, sws_h, sws_fmt;
    int swr_in_rate, swr_in_ch, swr_in_fmt;

    uint8_t *in_buf;
    size_t in_len;
    size_t in_cap;

    uint8_t *out_buf;
    size_t out_len;
    size_t out_cap;

    uint32_t last_w, last_h;
    uint32_t last_sr, last_ch;
} CodecSlot;

static pthread_mutex_t g_codec_lock = PTHREAD_MUTEX_INITIALIZER;
static CodecSlot g_slots[CODEC_MAX_SLOTS];

static void slot_free(CodecSlot *s)
{
    if (!s->used)
        return;
    if (s->sws)
        sws_freeContext(s->sws);
    if (s->swr)
        swr_free(&s->swr);
    if (s->pkt)
        av_packet_free(&s->pkt);
    if (s->frame)
        av_frame_free(&s->frame);
    if (s->ctx)
        avcodec_free_context(&s->ctx);
    free(s->in_buf);
    free(s->out_buf);
    memset(s, 0, sizeof(*s));
}

static bool ensure_buf(uint8_t **buf, size_t *cap, size_t need)
{
    if (need <= *cap)
        return true;
    size_t ncap = *cap ? *cap : 65536;
    while (ncap < need)
        ncap *= 2;
    uint8_t *p = realloc(*buf, ncap);
    if (!p)
        return false;
    *buf = p;
    *cap = ncap;
    return true;
}

static bool convert_video_nv12(CodecSlot *s, const AVFrame *f)
{
    uint32_t w = (uint32_t)f->width;
    uint32_t h = (uint32_t)f->height;
    if (!w || !h || w > 8192 || h > 8192)
        return false;
    uint32_t uv_h = (h + 1) / 2;
    size_t total = (size_t)w * h + (size_t)w * uv_h;
    if (!ensure_buf(&s->out_buf, &s->out_cap, total))
        return false;
    uint8_t *dst_y = s->out_buf;
    uint8_t *dst_uv = s->out_buf + (size_t)w * h;

    if (f->format == AV_PIX_FMT_NV12) {
        for (uint32_t y = 0; y < h; y++)
            memcpy(dst_y + (size_t)y * w, f->data[0] + (size_t)y * (size_t)f->linesize[0], w);
        for (uint32_t y = 0; y < uv_h; y++)
            memcpy(dst_uv + (size_t)y * w, f->data[1] + (size_t)y * (size_t)f->linesize[1], w);
    } else if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
        for (uint32_t y = 0; y < h; y++)
            memcpy(dst_y + (size_t)y * w, f->data[0] + (size_t)y * (size_t)f->linesize[0], w);
        uint32_t cw = (w + 1) / 2;
        for (uint32_t y = 0; y < uv_h; y++) {
            const uint8_t *u = f->data[1] + (size_t)y * (size_t)f->linesize[1];
            const uint8_t *v = f->data[2] + (size_t)y * (size_t)f->linesize[2];
            uint8_t *d = dst_uv + (size_t)y * w;
            for (uint32_t x = 0; x < cw; x++) {
                d[x * 2] = u[x];
                if (x * 2 + 1 < w)
                    d[x * 2 + 1] = v[x];
            }
        }
    } else {
        if (!s->sws || s->sws_w != (int)w || s->sws_h != (int)h || s->sws_fmt != f->format) {
            if (s->sws)
                sws_freeContext(s->sws);
            s->sws = sws_getContext((int)w, (int)h, (enum AVPixelFormat)f->format, (int)w, (int)h, AV_PIX_FMT_NV12,
                                    SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!s->sws)
                return false;
            s->sws_w = (int)w;
            s->sws_h = (int)h;
            s->sws_fmt = f->format;
        }
        uint8_t *dst_planes[4] = {dst_y, dst_uv, nullptr, nullptr};
        int dst_strides[4] = {(int)w, (int)w, 0, 0};
        sws_scale(s->sws, (const uint8_t *const *)f->data, f->linesize, 0, (int)h, dst_planes, dst_strides);
    }
    s->out_len = total;
    return true;
}

static bool convert_audio_pcm(CodecSlot *s, const AVFrame *f)
{
    int sr = f->sample_rate > 0 ? f->sample_rate : (int)s->last_sr;
    int ch = f->ch_layout.nb_channels > 0 ? f->ch_layout.nb_channels : (int)s->last_ch;
    if (sr <= 0 || ch <= 0 || ch > 8 || f->nb_samples <= 0)
        return false;
    enum AVSampleFormat dst_fmt = s->out_float ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
    size_t bps = s->out_float ? 4 : 2;
    size_t total = (size_t)f->nb_samples * (size_t)ch * bps;
    if (!ensure_buf(&s->out_buf, &s->out_cap, total))
        return false;

    if (!s->swr || s->swr_in_rate != sr || s->swr_in_ch != ch || s->swr_in_fmt != f->format) {
        if (s->swr)
            swr_free(&s->swr);
        AVChannelLayout layout;
        av_channel_layout_default(&layout, ch);
        int rc = swr_alloc_set_opts2(&s->swr, &layout, dst_fmt, sr, &f->ch_layout, (enum AVSampleFormat)f->format, sr,
                                     0, nullptr);
        av_channel_layout_uninit(&layout);
        if (rc < 0 || !s->swr || swr_init(s->swr) < 0) {
            swr_free(&s->swr);
            return false;
        }
        s->swr_in_rate = sr;
        s->swr_in_ch = ch;
        s->swr_in_fmt = f->format;
    }
    uint8_t *out_planes[1] = {s->out_buf};
    int got = swr_convert(s->swr, out_planes, f->nb_samples, (const uint8_t **)f->extended_data, f->nb_samples);
    if (got < 0)
        return false;
    s->out_len = (size_t)got * (size_t)ch * bps;
    return true;
}

uint64_t mime_codec_hcall(MimeVm *vm, const uint64_t regs[6], uint64_t *value)
{
    uint64_t op = regs[1];
    *value = 0;

    if (op == MIME_CODEC_OP_OPEN) {
        uint64_t cfg_pa = regs[2], cfg_len = regs[3];
        if (cfg_len < sizeof(MimeCodecConfig) || cfg_len > 65536)
            return MIME_HC_STATUS_INVALID;
        const uint8_t *raw = mime_vm_phys(vm, cfg_pa, (size_t)cfg_len);
        if (!raw)
            return MIME_HC_STATUS_INVALID;
        MimeCodecConfig cfg;
        memcpy(&cfg, raw, sizeof(cfg));
        if (cfg.extradata_len > cfg_len - sizeof(cfg))
            return MIME_HC_STATUS_INVALID;

        enum AVCodecID cid = cfg.codec_id == MIME_CODEC_ID_H264 ? AV_CODEC_ID_H264
                             : cfg.codec_id == MIME_CODEC_ID_AAC ? AV_CODEC_ID_AAC
                                                                 : AV_CODEC_ID_NONE;
        if (cid == AV_CODEC_ID_NONE)
            return MIME_HC_STATUS_UNSUPPORTED;
        const AVCodec *codec = avcodec_find_decoder(cid);
        if (!codec)
            return MIME_HC_STATUS_UNSUPPORTED;

        AVCodecContext *ctx = avcodec_alloc_context3(codec);
        AVFrame *frame = av_frame_alloc();
        AVPacket *pkt = av_packet_alloc();
        if (!ctx || !frame || !pkt) {
            av_packet_free(&pkt);
            av_frame_free(&frame);
            avcodec_free_context(&ctx);
            return MIME_HC_STATUS_NO_MEMORY;
        }
        if (cid == AV_CODEC_ID_H264) {
            ctx->width = (int)cfg.width;
            ctx->height = (int)cfg.height;
            ctx->thread_count = 4;
            ctx->thread_type = FF_THREAD_SLICE;
        } else {
            ctx->sample_rate = cfg.sample_rate ? (int)cfg.sample_rate : 48000;
            int ch = cfg.channels ? (int)cfg.channels : 2;
            av_channel_layout_default(&ctx->ch_layout, ch);
        }
        if (cfg.extradata_len > 0) {
            ctx->extradata = av_mallocz(cfg.extradata_len + AV_INPUT_BUFFER_PADDING_SIZE);
            if (!ctx->extradata) {
                av_packet_free(&pkt);
                av_frame_free(&frame);
                avcodec_free_context(&ctx);
                return MIME_HC_STATUS_NO_MEMORY;
            }
            memcpy(ctx->extradata, raw + sizeof(cfg), cfg.extradata_len);
            ctx->extradata_size = (int)cfg.extradata_len;
        }
        if (avcodec_open2(ctx, codec, nullptr) < 0) {
            av_packet_free(&pkt);
            av_frame_free(&frame);
            avcodec_free_context(&ctx);
            return MIME_HC_STATUS_IO_ERROR;
        }

        pthread_mutex_lock(&g_codec_lock);
        uint32_t handle = 0;
        for (uint32_t i = 0; i < CODEC_MAX_SLOTS; i++) {
            if (!g_slots[i].used) {
                CodecSlot *s = &g_slots[i];
                memset(s, 0, sizeof(*s));
                s->used = true;
                s->codec_id = cfg.codec_id;
                s->out_float = cfg.out_float;
                s->ctx = ctx;
                s->frame = frame;
                s->pkt = pkt;
                s->last_w = cfg.width;
                s->last_h = cfg.height;
                s->last_sr = cfg.sample_rate ? cfg.sample_rate : 48000;
                s->last_ch = cfg.channels ? cfg.channels : 2;
                handle = i + 1;
                break;
            }
        }
        pthread_mutex_unlock(&g_codec_lock);
        if (!handle) {
            av_packet_free(&pkt);
            av_frame_free(&frame);
            avcodec_free_context(&ctx);
            return MIME_HC_STATUS_NO_MEMORY;
        }
        *value = handle;
        return MIME_HC_STATUS_OK;
    }

    uint64_t handle = regs[2];
    if (handle == 0 || handle > CODEC_MAX_SLOTS)
        return MIME_HC_STATUS_INVALID;

    pthread_mutex_lock(&g_codec_lock);
    CodecSlot *s = &g_slots[handle - 1];
    if (!s->used) {
        pthread_mutex_unlock(&g_codec_lock);
        return MIME_HC_STATUS_NOT_FOUND;
    }

    uint64_t status = MIME_HC_STATUS_OK;
    switch (op) {
    case MIME_CODEC_OP_CLOSE:
        slot_free(s);
        break;
    case MIME_CODEC_OP_FLUSH:
        avcodec_flush_buffers(s->ctx);
        s->in_len = 0;
        s->out_len = 0;
        break;
    case MIME_CODEC_OP_DRAIN:
        avcodec_send_packet(s->ctx, nullptr);
        break;
    case MIME_CODEC_OP_SEND_CHUNK: {
        uint64_t data_pa = regs[3], len = regs[4], reset = regs[5];
        if (reset)
            s->in_len = 0;
        if (len > 0) {
            if (len > CODEC_MAX_PACKET || s->in_len + len > CODEC_MAX_PACKET) {
                status = MIME_HC_STATUS_NO_MEMORY;
                break;
            }
            const uint8_t *src = mime_vm_phys(vm, data_pa, (size_t)len);
            if (!src) {
                status = MIME_HC_STATUS_INVALID;
                break;
            }
            if (!ensure_buf(&s->in_buf, &s->in_cap, s->in_len + (size_t)len + AV_INPUT_BUFFER_PADDING_SIZE)) {
                status = MIME_HC_STATUS_NO_MEMORY;
                break;
            }
            memcpy(s->in_buf + s->in_len, src, (size_t)len);
            s->in_len += (size_t)len;
        }
        *value = s->in_len;
        break;
    }
    case MIME_CODEC_OP_SEND_COMMIT: {
        int64_t pts = (int64_t)regs[3];
        int64_t duration = (int64_t)regs[4];
        if (s->in_len == 0) {
            *value = 0;
            break;
        }
        memset(s->in_buf + s->in_len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        av_packet_unref(s->pkt);
        s->pkt->data = s->in_buf;
        s->pkt->size = (int)s->in_len;
        s->pkt->pts = pts;
        s->pkt->dts = pts;
        s->pkt->duration = duration;
        int rc = avcodec_send_packet(s->ctx, s->pkt);
        if (rc == 0) {
            s->in_len = 0;
            *value = 0;
        } else if (rc == AVERROR(EAGAIN)) {
            *value = 1; /* caller should drain output first */
        } else {
            s->in_len = 0;
            status = MIME_HC_STATUS_IO_ERROR;
        }
        break;
    }
    case MIME_CODEC_OP_RECV: {
        uint64_t info_pa = regs[3];
        MimeCodecFrameInfo *out = (MimeCodecFrameInfo *)mime_vm_phys(vm, info_pa, sizeof(MimeCodecFrameInfo));
        if (!out) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        av_frame_unref(s->frame);
        int rc = avcodec_receive_frame(s->ctx, s->frame);
        if (rc == AVERROR(EAGAIN)) {
            *value = 1;
            break;
        }
        if (rc == AVERROR_EOF) {
            *value = 2;
            break;
        }
        if (rc < 0) {
            status = MIME_HC_STATUS_IO_ERROR;
            break;
        }
        MimeCodecFrameInfo info = {};
        info.pts = s->frame->pts != AV_NOPTS_VALUE ? s->frame->pts : s->frame->best_effort_timestamp;
        info.duration = s->frame->duration;
        if (s->codec_id == MIME_CODEC_ID_H264) {
            if (!convert_video_nv12(s, s->frame)) {
                status = MIME_HC_STATUS_IO_ERROR;
                break;
            }
            info.width = (uint32_t)s->frame->width;
            info.height = (uint32_t)s->frame->height;
            info.stride = info.width;
            info.data_size = (uint32_t)s->out_len;
            if (info.width != s->last_w || info.height != s->last_h) {
                info.format_changed = 1;
                s->last_w = info.width;
                s->last_h = info.height;
            }
        } else {
            if (!convert_audio_pcm(s, s->frame)) {
                status = MIME_HC_STATUS_IO_ERROR;
                break;
            }
            info.sample_rate = (uint32_t)(s->frame->sample_rate > 0 ? s->frame->sample_rate : (int)s->last_sr);
            info.channels =
                (uint32_t)(s->frame->ch_layout.nb_channels > 0 ? s->frame->ch_layout.nb_channels : (int)s->last_ch);
            info.data_size = (uint32_t)s->out_len;
            if (info.sample_rate != s->last_sr || info.channels != s->last_ch) {
                info.format_changed = 1;
                s->last_sr = info.sample_rate;
                s->last_ch = info.channels;
            }
        }
        memcpy(out, &info, sizeof(info));
        *value = 0;
        break;
    }
    case MIME_CODEC_OP_READ_CHUNK: {
        uint64_t offset = regs[3], out_pa = regs[4], len = regs[5];
        if (offset >= s->out_len || len == 0) {
            *value = 0;
            break;
        }
        size_t avail = s->out_len - (size_t)offset;
        if (len > avail)
            len = avail;
        uint8_t *dst = mime_vm_phys(vm, out_pa, (size_t)len);
        if (!dst) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        memcpy(dst, s->out_buf + offset, (size_t)len);
        *value = len;
        break;
    }
    default:
        status = MIME_HC_STATUS_INVALID;
        break;
    }

    pthread_mutex_unlock(&g_codec_lock);
    return status;
}

void mime_codec_close_all(void)
{
    pthread_mutex_lock(&g_codec_lock);
    for (uint32_t i = 0; i < CODEC_MAX_SLOTS; i++)
        slot_free(&g_slots[i]);
    pthread_mutex_unlock(&g_codec_lock);
}

#else

uint64_t mime_codec_hcall(MimeVm *vm, const uint64_t regs[6], uint64_t *value)
{
    (void)vm;
    (void)regs;
    *value = 0;
    return MIME_HC_STATUS_UNSUPPORTED;
}

void mime_codec_close_all(void) {}

#endif
