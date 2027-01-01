/*
 * ff_ffplay_hwdec.c
 *
 * Copyright (c) 2003 Bilibili
 * Copyright (c) 2003 Fabrice Bellard
 * Copyright (c) 2013 Zhang Rui <bbcallen@gmail.com>
 * Copyright (c) 2019 debugly <qianlongxu@gmail.com>
 *
 * This file is part of FSPlayer.
 *
 * FSPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FSPlayer is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FSPlayer; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include "ff_ffplay_internal.h"
#include <string.h>
#include "libavutil/dict.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "ijksdl/ijksdl_log.h"

#ifdef __APPLE__
int ffp_hw_decoder_init(AVCodecContext *ctx, const AVCodecHWConfig *config)
{
    int err = 0;
    AVBufferRef *hw_device_ctx = NULL;
    if ((err = av_hwdevice_ctx_create(&hw_device_ctx, config->device_type, NULL, NULL, 0)) < 0) {
        ALOGE("create mac HW device failed for type: %d\n", config->device_type);
        return err;
    }
    //硬解初始化失败自动降级到软解优化：避免硬解出错等到 avcodec_send_packet 时检测到错误再给上层抛事件后重启的弯路
    /*
     Format videotoolbox_vld chosen by get_format().
     Format videotoolbox_vld requires hwaccel vp9_videotoolbox initialisation.
     VideoToolbox decoder for this format not found.
     Failed setup for format videotoolbox_vld: hwaccel initialisation returned error:-65537
     Format videotoolbox_vld not usable, retrying get_format() without it.
     Picture size 0x0 is invalid
     Failed to initialize decoder for 3840x2160 @ 62
     avcodec_send_packet failed:Invalid data found when processing input(-1094995529).
     */
    //ctx->get_format = get_hw_format;
    //创建hw_device_ctx传给解码器上下文，必须在avcodec_open2之前并且之后不能修改
    ctx->hw_device_ctx = hw_device_ctx;
    return err;
}
#endif

#if defined(__ANDROID__)
#include <stdio.h>
#include <stdlib.h>
#include <libavcodec/mediacodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_mediacodec.h>
#include "ijksdl/android/ijksdl_android_jni.h"
#include "ijksdl/android/ijksdl_vout_android_vulkan.h"

/*
 * Detect Amlogic ionvideo hardware downscaling (e.g. MiTV4 defaults
 * /sys/class/ionvideo/scaling_rate to 50, silently shrinking 1080p to 540p
 * whenever MediaCodec renders into a SurfaceTexture/4k-osd pipeline).
 */
static int android_ionvideo_downscales(void)
{
    FILE *fp = fopen("/sys/class/ionvideo/scaling_rate", "r");
    if (!fp)
        return 0;
    char buf[128];
    int downscales = 0;
    if (fgets(buf, sizeof(buf), fp)) {
        const char *p = buf;
        while (*p && (*p < '0' || *p > '9'))
            p++;
        if (*p) {
            int rate = atoi(p);
            if (rate > 0 && rate < 100) {
                ALOGI("android: detected ionvideo scaling_rate=%d%%\n", rate);
                downscales = 1;
            }
        }
    }
    fclose(fp);
    return downscales;
}

/*
 * FFmpeg 把 MediaCodec 实现成独立解码器（h264_mediacodec / hevc_mediacodec ...），
 * 原生解码器（h264 等）的 hw_configs 里并不包含它，所以硬解必须换用这些解码器。
 */
const char *ffp_android_mediacodec_decoder_name(enum AVCodecID id)
{
    switch (id) {
    case AV_CODEC_ID_H264:       return "h264_mediacodec";
    case AV_CODEC_ID_HEVC:       return "hevc_mediacodec";
    case AV_CODEC_ID_AV1:        return "av1_mediacodec";
    case AV_CODEC_ID_MPEG2VIDEO: return "mpeg2_mediacodec";
    case AV_CODEC_ID_MPEG4:      return "mpeg4_mediacodec";
    default:                     return NULL;
    }
}

/* 该 codec 是否被用户打开硬解（对应 ijkplayer 的 mediacodec-* 选项语义）。 */
int ffp_android_mediacodec_wanted(FFPlayer *ffp, enum AVCodecID id)
{
    if (!ffp || !ffp_android_mediacodec_decoder_name(id))
        return 0;
    if (ffp->mediacodec_all_videos)
        return 1;

    switch (id) {
    case AV_CODEC_ID_H264:       return ffp->mediacodec_avc;
    case AV_CODEC_ID_HEVC:       return ffp->mediacodec_hevc;
    case AV_CODEC_ID_MPEG2VIDEO: return ffp->mediacodec_mpeg2;
    case AV_CODEC_ID_MPEG4:      return ffp->mediacodec_mpeg4;
    default:                     return 0;
    }
}

/* 硬解时只接受 MediaCodec 输出格式，解码结果留在 GPU 侧。 */
static enum AVPixelFormat get_hw_format_mediacodec(AVCodecContext *ctx,
                                                   const enum AVPixelFormat *pix_fmts)
{
    (void)ctx;
    for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++) {
        if (*p == AV_PIX_FMT_MEDIACODEC)
            return *p;
    }
    return AV_PIX_FMT_NONE;
}

/* hw_device_ctx 最后一次 unref 时回收我们持有的 Surface global ref。 */
static void mediacodec_device_free(AVHWDeviceContext *ctx)
{
    AVMediaCodecDeviceContext *hwctx = ctx->hwctx;
    JNIEnv *env = NULL;

    if (hwctx && hwctx->surface && JNI_OK == SDL_JNI_SetupThreadEnv(&env))
        (*env)->DeleteGlobalRef(env, hwctx->surface);

    if (hwctx)
        hwctx->surface = NULL;
    ctx->user_opaque = NULL;
}

/*
 * 给 avctx 挂上 MediaCodec 硬解：
 * - 解码输出目标是渲染器内部的 AImageReader Surface（零拷贝的源头）
 * - get_format 选定 AV_PIX_FMT_MEDIACODEC，帧不落 CPU 内存
 * 返回 0 表示已启用，非 0 表示保持软解。
 */
int ffp_android_mediacodec_init(FFPlayer *ffp, AVCodecContext *avctx, const AVCodec *codec)
{
    if (!ffp->vout || !SDL_VoutAndroid_IsMediaCodecSupported(ffp->vout)) {
        ALOGW("android: mediacodec zero-copy unsupported by vout\n");
        return -1;
    }

    int want_direct = 0;
    if (ffp->mediacodec_direct_surface > 0) {
        want_direct = 1;
    } else if (ffp->mediacodec_direct_surface < 0) {
        want_direct = SDL_VoutAndroid_IsOpenGLES3(ffp->vout) && android_ionvideo_downscales();
    }
    int use_direct = want_direct && SDL_VoutAndroid_HasAndroidSurface(ffp->vout);

    /* The external-texture path is SDR RGBA. Preserve HDR precision by using
     * software decode/tone mapping instead of silently sampling it as SDR.
     * Direct SurfaceView bypasses the external OES shader. */
    if (!use_direct && SDL_VoutAndroid_IsOpenGLES3(ffp->vout) &&
        (avctx->colorspace == AVCOL_SPC_BT2020_NCL ||
         avctx->colorspace == AVCOL_SPC_BT2020_CL ||
         avctx->color_trc == AVCOL_TRC_SMPTE2084 ||
         avctx->color_trc == AVCOL_TRC_ARIB_STD_B67)) {
        ALOGI("android: ES3 HDR stream uses software tone mapping\n");
        return -1;
    }

    enum AVHWDeviceType type = av_hwdevice_find_type_by_name("mediacodec");
    if (type == AV_HWDEVICE_TYPE_NONE)
        return -1;

    const AVCodecHWConfig *config = NULL;
    for (int i = 0;; i++) {
        const AVCodecHWConfig *node = avcodec_get_hw_config(codec, i);
        if (!node)
            break;
        if ((node->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
            node->device_type == type) {
            config = node;
            break;
        }
    }
    if (!config) {
        ALOGI("android: %s does not support mediacodec\n", codec->name);
        return -1;
    }

    JNIEnv *env = NULL;
    if (JNI_OK != SDL_JNI_SetupThreadEnv(&env))
        return -1;

    jobject surface = NULL;
    if (use_direct) {
        SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 1);
        surface = SDL_VoutAndroid_GetAndroidSurface(env, ffp->vout);
        if (surface) {
            ALOGI("android: using direct SurfaceView for MediaCodec (avoiding ionvideo downscale)\n");
        } else {
            SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
            use_direct = 0;
        }
    }
    if (!surface)
        surface = SDL_VoutAndroid_GetMediaCodecSurface(env, ffp->vout);
    if (!surface) {
        if (use_direct)
            SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
        return -1;
    }

    AVBufferRef *device_ref = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_MEDIACODEC);
    if (!device_ref) {
        (*env)->DeleteLocalRef(env, surface);
        if (use_direct)
            SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
        return -1;
    }

    AVHWDeviceContext *dev_ctx = (AVHWDeviceContext *) device_ref->data;
    AVMediaCodecDeviceContext *hwctx = dev_ctx->hwctx;
    hwctx->surface = (*env)->NewGlobalRef(env, surface);
    (*env)->DeleteLocalRef(env, surface);
    if (!hwctx->surface) {
        av_buffer_unref(&device_ref);
        if (use_direct)
            SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
        return -1;
    }

    /* FFmpeg 解码时会自行再取一份 global ref；这一份由我们在 device 释放时回收。 */
    dev_ctx->free = mediacodec_device_free;

    if (av_hwdevice_ctx_init(device_ref) < 0) {
        av_buffer_unref(&device_ref);
        if (use_direct)
            SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
        return -1;
    }

    avctx->hw_device_ctx = device_ref;
    avctx->get_format = get_hw_format_mediacodec;
    return 0;
}
#endif

static int check_stream_specifier(AVFormatContext *s, AVStream *st, const char *spec)
{
    int ret = avformat_match_stream_specifier(s, st, spec);
    if (ret < 0)
        av_log(s, AV_LOG_ERROR, "Invalid stream specifier: %s.\n", spec);
    return ret;
}

int ffp_filter_codec_opts(const AVDictionary *opts, enum AVCodecID codec_id,
                          AVFormatContext *s, AVStream *st, const AVCodec *codec,
                          AVDictionary **dst, AVDictionary **opts_used)
{
    AVDictionary    *ret = NULL;
    int            flags = s->oformat ? AV_OPT_FLAG_ENCODING_PARAM
                                      : AV_OPT_FLAG_DECODING_PARAM;
    char          prefix = 0;
    const AVClass    *cc = avcodec_get_class();

    switch (st->codecpar->codec_type) {
    case AVMEDIA_TYPE_VIDEO:
        prefix  = 'v';
        flags  |= AV_OPT_FLAG_VIDEO_PARAM;
        break;
    case AVMEDIA_TYPE_AUDIO:
        prefix  = 'a';
        flags  |= AV_OPT_FLAG_AUDIO_PARAM;
        break;
    case AVMEDIA_TYPE_SUBTITLE:
        prefix  = 's';
        flags  |= AV_OPT_FLAG_SUBTITLE_PARAM;
        break;
    default:
        av_log(NULL, AV_LOG_DEBUG, "filter_codec_opts igore media type:%d\n", st->codecpar->codec_type);
        break;
    }
    const AVDictionaryEntry *t = NULL;
#if IS_FFMPEG_6
    while ((t = av_dict_iterate(opts, t)))
#else
    while ((t = av_dict_get(opts, "", t, AV_DICT_IGNORE_SUFFIX)))
#endif
    {
        const AVClass *priv_class;
        char *p = strchr(t->key, ':');
        int used = 0;

        /* check stream specification in opt name */
        if (p) {
            int err = check_stream_specifier(s, st, p + 1);
            if (err < 0) {
                av_dict_free(&ret);
                return err;
            } else if (!err)
                continue;

            *p = 0;
        }

        if (av_opt_find(&cc, t->key, NULL, flags, AV_OPT_SEARCH_FAKE_OBJ) ||
            !codec ||
            ((priv_class = codec->priv_class) &&
             av_opt_find(&priv_class, t->key, NULL, flags,
                         AV_OPT_SEARCH_FAKE_OBJ))) {
            av_dict_set(&ret, t->key, t->value, 0);
            used = 1;
        } else if (t->key[0] == prefix &&
                 av_opt_find(&cc, t->key + 1, NULL, flags,
                             AV_OPT_SEARCH_FAKE_OBJ)) {
            av_dict_set(&ret, t->key + 1, t->value, 0);
            used = 1;
        }

        if (p)
            *p = ':';

        if (used && opts_used)
            av_dict_set(opts_used, t->key, "", 0);
    }

    *dst = ret;
    return 0;
}

int ffp_setup_find_stream_info_opts(AVFormatContext *s,
                                    AVDictionary *local_codec_opts,
                                    AVDictionary ***dst)
{
    int ret;
    AVDictionary **opts;

    *dst = NULL;

    if (!s->nb_streams)
        return 0;

    opts = av_calloc(s->nb_streams, sizeof(*opts));
    if (!opts)
        return AVERROR(ENOMEM);

    for (int i = 0; i < s->nb_streams; i++) {
        ret = ffp_filter_codec_opts(local_codec_opts, s->streams[i]->codecpar->codec_id,
                                    s, s->streams[i], NULL, &opts[i], NULL);
        if (ret < 0)
            goto fail;
    }
    *dst = opts;
    return 0;
fail:
    for (int i = 0; i < s->nb_streams; i++)
        av_dict_free(&opts[i]);
    av_freep(&opts);
    return ret;
}
