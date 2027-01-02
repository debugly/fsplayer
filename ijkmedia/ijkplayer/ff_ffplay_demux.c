/*
 * ff_ffplay_demux.c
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
#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "libavutil/avstring.h"
#include "libavutil/dict.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/time.h"
#include "libavformat/avformat.h"
#include "ijksdl/ijksdl_log.h"
#include "ijkavformat/ijkavformat.h"
#include "ijkmeta.h"
#include "ff_fferror.h"
#include "ff_ffpipeline.h"
#include "ff_ffpipenode.h"
#include "ff_ffplay_debug.h"
#include "ff_frame_queue.h"
#include "ff_packet_list.h"
#include "ff_subtitle.h"
#include "ff_muxer.h"
#include "ff_recorder.h"
#include "ff_heic_tile.h"
#if defined(__ANDROID__)
#include "ijksoundtouch/ijksoundtouch_wrap.h"
#include "ijksdl/android/ijksdl_vout_android_vulkan.h"
#endif

void ffp_stream_component_close(FFPlayer *ffp, int stream_index)
{
    VideoState *is = ffp->is;
    AVFormatContext *ic = is->ic;
    AVCodecParameters *codecpar;

    if (stream_index < 0 || stream_index >= ic->nb_streams)
        return;
    codecpar = ic->streams[stream_index]->codecpar;

    switch (codecpar->codec_type) {
    case AVMEDIA_TYPE_AUDIO:
        decoder_abort(&is->auddec, &is->sampq);
        SDL_AoutCloseAudio(ffp->aout);

        decoder_destroy(&is->auddec);
        swr_free(&is->swr_ctx);
        av_freep(&is->audio_buf1);
        is->audio_buf1_size = 0;
        is->audio_buf = NULL;
        break;
    case AVMEDIA_TYPE_VIDEO:
        decoder_abort(&is->viddec, &is->pictq);
#if defined(__ANDROID__)
        SDL_VoutAndroid_ClearDirectMediaCodecFrame(ffp->vout);
#endif
        decoder_destroy(&is->viddec);
#if defined(__ANDROID__)
        SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
#endif
        ffpipenode_free_p(&ffp->node_vdec);
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
        __atomic_store_n(&is->video_restart_from_keyframe_req, 0, memory_order_release);
#endif
        break;
    default:
        break;
    }

    ic->streams[stream_index]->discard = AVDISCARD_ALL;
    switch (codecpar->codec_type) {
    case AVMEDIA_TYPE_AUDIO:
        is->audio_st = NULL;
        is->audio_stream = -1;
        ffp_update_master_sync_type(ffp, 0);
        break;
    case AVMEDIA_TYPE_VIDEO:
        is->video_st = NULL;
        is->video_stream = -1;
        break;
    case AVMEDIA_TYPE_SUBTITLE:
        assert(0);
        break;
    default:
        break;
    }
}

void ffp_stream_close(FFPlayer *ffp)
{
    av_log(NULL, AV_LOG_INFO, "stream_close will close\n");
    VideoState *is = ffp->is;
    /* XXX: use a special url_shutdown call to abort parse cleanly */
    is->abort_request = 1;
    packet_queue_abort(&is->videoq);
    packet_queue_abort(&is->audioq);
    ff_sub_abort(is->ffSub);
    SDL_WaitThread(is->read_tid, NULL);
    /* close each stream */
    if (is->audio_stream >= 0)
        ffp_stream_component_close(ffp, is->audio_stream);
    if (is->video_stream >= 0)
        ffp_stream_component_close(ffp, is->video_stream);
    
    avformat_close_input(&is->ic);
    
    av_log(NULL, AV_LOG_DEBUG, "wait for video_refresh_tid\n");
    SDL_WaitThread(is->video_refresh_tid, NULL);
    ff_sub_destroy(&is->ffSub);
    
    packet_queue_destroy(&is->videoq);
    packet_queue_destroy(&is->audioq);

    /* free all pictures */
    frame_queue_destroy(&is->pictq);
    frame_queue_destroy(&is->sampq);
    
    ffp_stop_mux(ffp);
    ffp_stop_recorder(ffp);
    SDL_DestroyCond(is->audio_accurate_seek_cond);
    SDL_DestroyCond(is->video_accurate_seek_cond);
    SDL_DestroyCond(is->continue_read_thread);
    SDL_DestroyMutex(is->accurate_seek_mutex);
    SDL_DestroyMutex(is->play_mutex);

#if defined(__ANDROID__)
    if (ffp->soundtouch_enable && is->handle != NULL) {
        ijk_soundtouch_destroy(is->handle);
    }
#endif
    av_free(is->filename);
    av_free(is);
    ffp->is = NULL;
    av_log(NULL, AV_LOG_INFO, "stream_close did close\n");
}

/*
 #111 Fix A helper: 判断某条流是否覆盖给定的时间点 ts（单位 AV_TIME_BASE）。
 覆盖定义为 start - tol <= ts <= start + duration + tol；duration 未知时只检查下界。
 用于 seek 选流：目标落在视频覆盖外而音频覆盖时，改按音频流定位。
 */
int ffp_stream_covers_ts(AVStream *st, int64_t ts /* AV_TIME_BASE */)
{
    if (!st)
        return 0;
    const int64_t tol = 100000; // 0.1s 容差
    int64_t start = (st->start_time == AV_NOPTS_VALUE) ? 0
                    : av_rescale_q(st->start_time, st->time_base, AV_TIME_BASE_Q);
    if (ts < start - tol)
        return 0;
    if (st->duration != AV_NOPTS_VALUE && st->duration > 0) {
        int64_t dur = av_rescale_q(st->duration, st->time_base, AV_TIME_BASE_Q);
        if (ts > start + dur + tol)
            return 0;
    }
    return 1;
}

/* seek in the stream */
int ffp_stream_seek(VideoState *is, int64_t pos, int64_t rel, int by_bytes)
{
    if (!is->seek_req) {
        is->seek_pos = pos;
        is->seek_rel = rel;
        is->seek_flags &= ~AVSEEK_FLAG_BYTE;
        if (by_bytes)
            is->seek_flags |= AVSEEK_FLAG_BYTE;
        else
            is->seek_flags |= AVSEEK_FLAG_BACKWARD;
        is->seek_req = 1;
        is->viddec.start_seek_time = SDL_GetTickHR();
        SDL_CondSignal(is->continue_read_thread);
        return 0;
    }
    return -1;
}

/* pause or resume the video */

void ffp_ijkmeta_set_stream(FFPlayer *ffp, int type, int stream)
{
    ijkmeta_lock(ffp->meta);
    switch (type) {
        case AVMEDIA_TYPE_VIDEO:
            ijkmeta_set_int64_l(ffp->meta, FSM_KEY_VIDEO_STREAM, stream);
            break;
        case AVMEDIA_TYPE_AUDIO:
            ijkmeta_set_int64_l(ffp->meta, FSM_KEY_AUDIO_STREAM, stream);
            break;
        case AVMEDIA_TYPE_SUBTITLE:
        case AVMEDIA_TYPE_NB + 1:
            ijkmeta_set_int64_l(ffp->meta, FSM_KEY_TIMEDTEXT_STREAM, stream);
            break;
        default:
            break;
    }
    ijkmeta_unlock(ffp->meta);
}

/* open a given stream. Return 0 if OK */
int ffp_stream_component_open(FFPlayer *ffp, int stream_index)
{
    VideoState *is = ffp->is;
    AVFormatContext *ic = is->ic;
    AVCodecContext *avctx;
    const AVCodec *codec = NULL;
    const char *forced_codec_name = NULL;
#if defined(__ANDROID__)
    int android_mc_attempted = 0;
    int android_mc_disabled = 0;
#endif
    AVDictionary *opts = NULL;
    int sample_rate;
    AVChannelLayout ch_layout = { 0 };
    int ret = 0;
    int stream_lowres = ffp->lowres;
    
    if (stream_index < 0 || stream_index >= ic->nb_streams)
        return -1;
    
    AVStream *st = ic->streams[stream_index];
    assert(st->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE);
    
#if defined(__ANDROID__)
reopen_android_decoder:
    stream_lowres = ffp->lowres;
#endif
    avctx = avcodec_alloc_context3(NULL);
    if (!avctx)
        return AVERROR(ENOMEM);

    ret = avcodec_parameters_to_context(avctx, st->codecpar);
    if (ret < 0)
        goto fail;
    avctx->pkt_timebase = st->time_base;

    codec = avcodec_find_decoder(avctx->codec_id);

    switch (avctx->codec_type) {
        case AVMEDIA_TYPE_AUDIO   : forced_codec_name = ffp->audio_codec_name; break;
        case AVMEDIA_TYPE_VIDEO   : forced_codec_name = ffp->video_codec_name; break;
        default: break;
    }

#ifdef __APPLE__
    int use_hwaccel = 0;
    if (avctx->codec_type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        ALOGI("videotoolbox hwaccel switch:%s\n",ffp->videotoolbox_hwaccel ? "on" : "off");
        if (ffp->videotoolbox_hwaccel) {
            use_hwaccel = 1;
        }
    }
    
    int is_videotoolbox_supported_av1(void);
    //AV1软解解码器是 libdav1d，在硬件支持的情况下启用硬解 av1 解码器，否则强制改回软解
    if (use_hwaccel && avctx->codec_type == AVMEDIA_TYPE_VIDEO
        && avctx->codec_id == AV_CODEC_ID_AV1) {
        if (is_videotoolbox_supported_av1()) {
            if (forced_codec_name == NULL || strlen(forced_codec_name) == 0) {
                forced_codec_name = "av1";
            }
        } else {
            use_hwaccel = 0;
            ALOGI("device not support av1 hwaccel.\n");
        }
    }
#endif
    
    if (forced_codec_name) {
        ALOGI("force codec use '%s'\n", forced_codec_name);
        codec = avcodec_find_decoder_by_name(forced_codec_name);
    }
        
    if (!codec) {
        if (forced_codec_name) av_log(NULL, AV_LOG_WARNING,
                                      "No codec could be found with name '%s'\n", forced_codec_name);
        else                   av_log(NULL, AV_LOG_WARNING,
                                      "No codec could be found with id %s\n", avcodec_get_name(avctx->codec_id));
        ret = AVERROR(EINVAL);
        ffp_notify_msg2(ffp, FFP_MSG_NO_CODEC_FOUND, avctx->codec_id);
        goto fail;
    }

#if defined(__ANDROID__)
    /*
     * MediaCodec 硬解必须换用 FFmpeg 的 *_mediacodec 解码器：
     * 原生 h264/hevc 等解码器的 hw_configs 里不含 MediaCodec。
     * 其解码输出目标是渲染器内部的 AImageReader Surface（零拷贝源头）。
     */
    if (!android_mc_disabled && !forced_codec_name &&
        avctx->codec_type == AVMEDIA_TYPE_VIDEO &&
        !(st->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
        SDL_VoutAndroid_IsMediaCodecSupported(ffp->vout) &&
        ffp_android_mediacodec_wanted(ffp, avctx->codec_id)) {
        const char *mc_name = ffp_android_mediacodec_decoder_name(avctx->codec_id);
        const AVCodec *mc_codec = mc_name ? avcodec_find_decoder_by_name(mc_name) : NULL;
        if (mc_codec) {
            codec = mc_codec;
            android_mc_attempted = 1;
            ALOGI("android: use %s\n", mc_name);
        } else {
            ALOGI("android: %s unavailable, fallback to %s\n",
                  mc_name ? mc_name : "(none)", codec->name);
        }
    }
#endif

    avctx->codec_id = codec->id;
    
    if(stream_lowres > codec->max_lowres){
        av_log(avctx, AV_LOG_WARNING, "The maximum value for lowres supported by the decoder is %d\n",
               codec->max_lowres);
        stream_lowres = codec->max_lowres;
    }
    avctx->lowres = stream_lowres;

    if (ffp->fast)
        avctx->flags2 |= AV_CODEC_FLAG2_FAST;
#if IS_FFMPEG_6
    //for AVPacket opaque_ref
    avctx->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
#endif
    ret = ffp_filter_codec_opts(ffp->codec_opts, avctx->codec_id, ic, st, (AVCodec *)codec, &opts, NULL);
    if (ret < 0)
        goto fail;
    if (!av_dict_get(opts, "threads", NULL, 0))
        av_dict_set(&opts, "threads", "auto", 0);
    if (stream_lowres)
        av_dict_set_int(&opts, "lowres", stream_lowres, 0);
    
#ifdef __APPLE__
    if (use_hwaccel) {
        enum AVHWDeviceType type = av_hwdevice_find_type_by_name("videotoolbox");
        const AVCodecHWConfig *config = NULL;
        for (int i = 0;; i++) {
            const AVCodecHWConfig *node = avcodec_get_hw_config(codec, i);
            if (!node) {
                ALOGE("avdec %s does not support device type %s.\n",
                      codec->name, av_hwdevice_get_type_name(type));
                break;
            }
            if (node->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX && node->device_type == type) {
                config = node;
                break;
            }
        }
        
        if (config && ffp_hw_decoder_init(avctx, config) == 0) {
            ALOGI("try use videotoolbox accel\n");
        }
    }
#endif
#if defined(__ANDROID__)
    /*
     * MediaCodec 硬解：解码直出 AImageReader 的 Surface，帧不落 CPU，
     * 渲染器用 Vulkan 外部显存（零拷贝）直接采样。
     */
    if (!android_mc_disabled && avctx->codec_type == AVMEDIA_TYPE_VIDEO &&
        !(st->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
        strstr(codec->name, "_mediacodec") &&
        ffp_android_mediacodec_wanted(ffp, avctx->codec_id)) {
        ret = ffp_android_mediacodec_init(ffp, avctx, codec);
        if (ret == 0)
            ALOGI("try use mediacodec accel: %s\n", codec->name);
        else if (android_mc_attempted)
            goto retry_android_software;

        /*
         * MP4 里是 AVCC（长度前缀），MediaCodec 只吃 Annex-B：把 extradata
         * 换成 Annex-B 形式，免得 avcodec_open2 内部那份同名过滤器重复转换。
         * 真正的码流转换在 decoder_bsf_init() 里自己做。
         */
        if (strstr(codec->name, "_mediacodec"))
            decoder_extradata_annexb(avctx, st);
    }
#endif
    if ((ret = avcodec_open2(avctx, codec, &opts)) < 0) {
#if defined(__ANDROID__)
        if (android_mc_attempted && !android_mc_disabled) {
retry_android_software:
            ALOGW("android: MediaCodec open failed (%d); retry software decoder\n", ret);
            /* Recreate from codecpar: failed open consumed options and may have
             * changed extradata/get_format/hw_device_ctx. Never reuse that context. */
            avcodec_free_context(&avctx);
            av_dict_free(&opts);
            SDL_VoutAndroid_SetDirectMediaCodec(ffp->vout, 0);
            android_mc_disabled = 1;
            android_mc_attempted = 0;
            goto reopen_android_decoder;
        }
#endif
        goto fail;
    }
    const AVDictionaryEntry *t = NULL;
#if IS_FFMPEG_6
    while ((t = av_dict_iterate(opts, t)))
#else
    while ((t = av_dict_get(opts, "", t, AV_DICT_IGNORE_SUFFIX)))
#endif
    {
        av_log(NULL, AV_LOG_ERROR, "codec Option %s not found.\n", t->key);
    }
    is->eof = 0;
    st->discard = AVDISCARD_DEFAULT;
    switch (avctx->codec_type) {
    case AVMEDIA_TYPE_AUDIO:
        {
            // [Audio] Some codecs (e.g. pcm_dvd in DVD-ISO) cannot expose their
            // parameters (channels / sample_rate / sample_fmt) during probing because
            // the values are embedded in each packet's private header and are only
            // revealed after the first decode.  avcodec_open2 still succeeds but the
            // context fields remain 0 / NONE.  Set DVD-safe defaults here so that
            // audio_open can initialise the Audio output.
            // The audio_thread will detect the mismatch on the first real frame and
            // call swr_init again with frame's true parameters.
            // I see the avctx's sample_fmt also update,but use the frame is better.
            int is_inband_param_codec = avctx->codec_id == AV_CODEC_ID_PCM_DVD ||
                avctx->codec_id == AV_CODEC_ID_PCM_S16BE_PLANAR ||
                avctx->codec_id == AV_CODEC_ID_ADPCM_G722 ||
                avctx->codec_id == AV_CODEC_ID_ADPCM_G726;
            
            if (is_inband_param_codec) {
                if (avctx->ch_layout.nb_channels == 0) {
                    av_log(NULL, AV_LOG_WARNING,
                        "[Audio] codec '%s' reports 0 channels after avcodec_open2,"
                        " defaulting to stereo\n",
                        avcodec_get_name(avctx->codec_id));
                    av_channel_layout_uninit(&avctx->ch_layout);
                    av_channel_layout_default(&avctx->ch_layout, 2);
                }
                if (avctx->sample_rate == 0) {
                    av_log(NULL, AV_LOG_WARNING,
                        "[Audio] codec '%s' reports 0 sample_rate after avcodec_open2,"
                        " defaulting to 48000 Hz\n",
                        avcodec_get_name(avctx->codec_id));
                    avctx->sample_rate = 48000;
                }
                if (avctx->sample_fmt == AV_SAMPLE_FMT_NONE) {
                    av_log(NULL, AV_LOG_WARNING,
                        "[Audio] codec '%s' reports no sample_fmt after avcodec_open2,"
                        " defaulting to s32\n",
                        avcodec_get_name(avctx->codec_id));
                    avctx->sample_fmt = AV_SAMPLE_FMT_S16;
                }
            }
    #if CONFIG_AUDIO_AVFILTER
            {
                AVFilterContext *sink;

                is->audio_filter_src.freq           = avctx->sample_rate;
                ret = av_channel_layout_copy(&is->audio_filter_src.ch_layout, &avctx->ch_layout);
                if (ret < 0)
                    goto fail;
                is->audio_filter_src.fmt            = avctx->sample_fmt;
                SDL_LockMutex(ffp->af_mutex);
                if ((ret = ffp_configure_audio_filters(ffp, ffp->afilters, 0)) < 0) {
                    SDL_UnlockMutex(ffp->af_mutex);
                    goto fail;
                }
                ffp->af_changed = 0;
                SDL_UnlockMutex(ffp->af_mutex);
                sink = is->out_audio_filter;
                sample_rate    = av_buffersink_get_sample_rate(sink);
                ret = av_buffersink_get_ch_layout(sink, &ch_layout);
                if (ret < 0)
                    goto fail;
            }
    #else
            sample_rate    = avctx->sample_rate;
            ret = av_channel_layout_copy(&ch_layout, &avctx->ch_layout);
            if (ret < 0)
                goto fail;
    #endif
            /* prepare audio output */
            if ((ret = ffp_audio_open(ffp, &ch_layout, sample_rate, &is->audio_tgt)) < 0)
                goto fail;
            is->audio_hw_buf_size = ret;
            is->audio_src = is->audio_tgt;
            is->audio_buf_size  = 0;
            is->audio_buf_index = 0;

            /* init averaging filter */
            is->audio_diff_avg_coef  = exp(log(0.01) / AUDIO_DIFF_AVG_NB);
            is->audio_diff_avg_count = 0;
            /* since we do not have a precise anough audio FIFO fullness,
               we correct audio sync only if larger than this threshold */
            is->audio_diff_threshold = 2.0 * is->audio_hw_buf_size / is->audio_tgt.bytes_per_sec;

            is->audio_stream = stream_index;
            is->audio_st = st;

            if((ret = decoder_init(&is->auddec, avctx, &is->audioq, is->continue_read_thread)) < 0)
                goto fail;

            if (is->ic->iformat->flags & AVFMT_NOTIMESTAMPS) {
                is->auddec.start_pts = is->audio_st->start_time;
                is->auddec.start_pts_tb = is->audio_st->time_base;
            }
            if ((ret = decoder_start(&is->auddec, ffp_audio_thread, ffp, "ff_audio_dec")) < 0)
                goto out;
            ffp_update_master_sync_type(ffp, 1);
            SDL_AoutPauseAudio(ffp->aout, 0);
            ffp_ijkmeta_set_stream(ffp, avctx->codec_type, stream_index);
        }
        break;
    case AVMEDIA_TYPE_VIDEO:
        is->video_stream = stream_index;
        is->video_st = st;

        if (ffp->async_init_decoder) {
            while (!is->initialized_decoder) {
                SDL_Delay(5);
            }
            if (ffp->node_vdec) {
                is->viddec.avctx = avctx;
                ret = ffpipeline_config_video_decoder(ffp->pipeline, ffp);
            }
            if (ret || !ffp->node_vdec) {
                if((ret = decoder_init(&is->viddec, avctx, &is->videoq, is->continue_read_thread)) < 0)
                    goto fail;
                ffp->node_vdec = ffpipeline_open_video_decoder(ffp->pipeline, ffp);
                if (!ffp->node_vdec)
                    goto fail;
            }
        } else {
            if((ret = decoder_init(&is->viddec, avctx, &is->videoq, is->continue_read_thread)) < 0)
                goto fail;
            ffp->node_vdec = ffpipeline_open_video_decoder(ffp->pipeline, ffp);
            if (!ffp->node_vdec)
                goto fail;
        }
#if defined(__ANDROID__)
        /*
         * MP4 的 AVCC -> MediaCodec 要的 Annex-B 由这里自己挂的过滤器完成
         * （avcodec_open2 内部那份在 MP4 上不生效，见 decoder_bsf_init）。
         */
        if (strstr(codec->name, "_mediacodec"))
            decoder_bsf_init(&is->viddec, avctx, st);
#endif

        if ((ret = decoder_start(&is->viddec, ffp_video_thread_run, ffp, "ff_video_dec")) < 0)
            goto out;

        is->queue_attachments_req = 1;

        if (ffp->max_fps >= 0) {
            if(is->video_st->avg_frame_rate.den && is->video_st->avg_frame_rate.num) {
                double fps = av_q2d(is->video_st->avg_frame_rate);
                SDL_ProfilerReset(&is->viddec.decode_profiler, fps + 0.5);
                if (fps > ffp->max_fps && fps < 130.0) {
                    is->is_video_high_fps = 1;
                    av_log(ffp, AV_LOG_WARNING, "fps: %lf (too high)\n", fps);
                } else {
                    av_log(ffp, AV_LOG_DEBUG, "fps: %lf (normal)\n", fps);
                }
                ffp->stat.vfps_probe = fps;
            }
            if(is->video_st->r_frame_rate.den && is->video_st->r_frame_rate.num) {
                double tbr = av_q2d(is->video_st->r_frame_rate);
                if (tbr > ffp->max_fps && tbr < 130.0) {
                    is->is_video_high_fps = 1;
                    av_log(ffp, AV_LOG_WARNING, "fps: %lf (too high)\n", tbr);
                } else {
                    av_log(ffp, AV_LOG_DEBUG, "fps: %lf (normal)\n", tbr);
                }
                if (ffp->stat.vfps_probe < 1) {
                    ffp->stat.vfps_probe = tbr;
                }
            }
        }
        // hevc high fps video use discard_nonref cause hw decode failed.
        if ((codec->id != AV_CODEC_ID_HEVC) && is->is_video_high_fps) {
            avctx->skip_frame       = FFMAX(avctx->skip_frame, AVDISCARD_NONREF);
            avctx->skip_loop_filter = FFMAX(avctx->skip_loop_filter, AVDISCARD_NONREF);
            avctx->skip_idct        = FFMAX(avctx->skip_loop_filter, AVDISCARD_NONREF);
        }
            
        if (is->video_st && is->video_st->codecpar) {
            //recode video z rotate degrees
            int deg = ffp_get_z_rotate_degrees(is->video_st);
            ffp->vout->z_rotate_degrees = deg;
            ffp_notify_msg2(ffp, FFP_MSG_VIDEO_Z_ROTATE_DEGREE, deg);
            AVCodecParameters *codecpar = is->video_st->codecpar;
            ffp_notify_msg3(ffp, FFP_MSG_VIDEO_SIZE_CHANGED, codecpar->width, codecpar->height);
            ffp_notify_msg3(ffp, FFP_MSG_SAR_CHANGED, codecpar->sample_aspect_ratio.num, codecpar->sample_aspect_ratio.den);
        }
        ffp_ijkmeta_set_stream(ffp, avctx->codec_type, stream_index);
        break;
    default:
        break;
    }
    goto out;

fail:
    avcodec_free_context(&avctx);
out:
    av_channel_layout_uninit(&ch_layout);
    av_dict_free(&opts);
    return ret;
}

int decode_interrupt_cb(void *ctx)
{
    VideoState *is = ctx;
    return is->abort_request;
}

int stream_has_enough_packets(AVStream *st, int stream_id, PacketQueue *queue, int min_frames) {
    return stream_id < 0 ||
           queue->abort_request ||
           (st->disposition & AV_DISPOSITION_ATTACHED_PIC) ||
           queue->nb_packets > min_frames;
}

static int is_realtime(AVFormatContext *s)
{
    if(   !strcmp(s->iformat->name, "rtp")
       || !strcmp(s->iformat->name, "rtsp")
       || !strcmp(s->iformat->name, "sdp")
    )
        return 1;

    if(s->pb && (   !strncmp(s->url, "rtp:", 4)
                 || !strncmp(s->url, "udp:", 4)
                )
    )
        return 1;
    return 0;
}

int ffp_apply_subtitle_preference(FFPlayer *ffp);

static void auto_decide_buffer_size(FFPlayer *ffp)
{
    if (!ffp->is) {
        return;
    }
    SDL_LockMutex(ffp->is->play_mutex);
    AVFormatContext *ic = ffp->is->ic;
    if (ic) {
        int buffer_size;
        if (ic->bit_rate > 0) {
            buffer_size = (int)(ic->bit_rate / 8) * (MAX_PACKETS_CACHE_DURATION);
            buffer_size = FFMAX(DEFAULT_QUEUE_SIZE, buffer_size);
            buffer_size = FFMIN(MAX_QUEUE_SIZE, buffer_size);
        } else {
            buffer_size = (DEFAULT_QUEUE_SIZE + MAX_QUEUE_SIZE) / 2;
        }
        double audio_delay = ffp->is->audio_st ? ffp_get_clock_extral_delay(&ffp->is->audclk) : 0;
        ffp->dcc.max_buffer_size = buffer_size + fabs(audio_delay) * DEFAULT_QUEUE_SIZE;
        av_log(NULL, AV_LOG_INFO, "auto decide max buffer size:%dMB\n",ffp->dcc.max_buffer_size/1024/1024);
    }
    SDL_UnlockMutex(ffp->is->play_mutex);
}

static double max_buffer_size(FFPlayer *ffp)
{
    double audio_delay = 0.0;
    
    if (ffp->is) {
        audio_delay = ffp->is->audio_st ? ffp_get_clock_extral_delay(&ffp->is->audclk) : 0;
    }
    return ffp->dcc.max_buffer_size + fabs(audio_delay) * DEFAULT_QUEUE_SIZE;
}

static void subtile_update_ic(FFPlayer *ffp, VideoState *is, int *st_index) {
    if (is->video_st) {
        AVCodecParameters *codecpar = is->video_st->codecpar;
        
        int v_width = codecpar->width;
        if (codecpar->sample_aspect_ratio.num > 0 && codecpar->sample_aspect_ratio.den > 0) {
            float ratio = 1.0 * codecpar->sample_aspect_ratio.num / codecpar->sample_aspect_ratio.den;
            v_width = (int)(v_width * ratio);
        }
        ff_sub_stream_ic_ready(is->ffSub, is->ic, v_width, codecpar->height);
        if (st_index[AVMEDIA_TYPE_SUBTITLE] >= 0) {
            AVStream *st = is->ic->streams[st_index[AVMEDIA_TYPE_SUBTITLE]];
            st->discard = AVDISCARD_DEFAULT;
            ff_sub_record_need_select_stream(is->ffSub, st_index[AVMEDIA_TYPE_SUBTITLE]);
            ffp_apply_subtitle_preference(ffp);
        }
    }
}

/*
 seek 目标落在已缓冲的 packet 范围内时，直接丢弃目标之前的 packet 并复用后面的缓冲，
 不再 avformat_seek_file + 清空队列重新读取。
 - 视频：从队列中最后一个 pts <= 目标的关键帧开始保留（等同 AVSEEK_FLAG_BACKWARD 的落点）；
 - 音频：对齐到视频关键帧的时间点（无视频时对齐到目标），与 demuxer 定位后的交错位置一致；
 - 两条队列都满足才复用，否则回退到普通 seek；整个检查+裁剪过程同时持有两条队列的锁，
   避免解码线程在其间取走 packet 导致下标失效（锁顺序 audioq -> videoq，仅此处同时持有两把锁）。
 保留的 packet 被归入新 serial，解码器/帧队列/时钟的后续处理与普通 seek 完全一致。
 返回 1 表示已复用缓冲完成 seek。
 */
static int seek_in_buffer(FFPlayer *ffp, int64_t seek_target)
{
    VideoState *is = ffp->is;

    if (!ffp->seek_in_buffer || is->realtime || (is->seek_flags & AVSEEK_FLAG_BYTE))
        return 0;
#if IS_TILEGRID_HEIC_ENABLED
    if (is->ic->nb_stream_groups > 0)
        return 0;
#endif

    int has_video = is->video_stream >= 0 && is->video_st
                    && !(is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC);
    int has_audio = is->audio_stream >= 0 && is->audio_st;
    if (!has_video && !has_audio)
        return 0;

    int reused = 0;
    int v_idx = -1, a_idx = -1;
    int64_t align_target = seek_target; /* AV_TIME_BASE */

    SDL_LockMutex(is->audioq.mutex);
    SDL_LockMutex(is->videoq.mutex);

    if (has_video) {
        AVRational tb = is->video_st->time_base;
        int64_t key_ts = AV_NOPTS_VALUE;
        v_idx = packet_queue_find_seek_point_l(&is->videoq, av_rescale_q(seek_target, AV_TIME_BASE_Q, tb), &key_ts);
        if (v_idx < 0)
            goto end;
        align_target = av_rescale_q(key_ts, tb, AV_TIME_BASE_Q);
    }

    if (has_audio) {
        AVRational tb = is->audio_st->time_base;
        a_idx = packet_queue_find_seek_point_l(&is->audioq, av_rescale_q(align_target, AV_TIME_BASE_Q, tb), NULL);
        if (a_idx < 0)
            goto end;
    }

    if (has_video)
        packet_queue_drop_head_l(&is->videoq, v_idx);
    if (has_audio)
        packet_queue_drop_head_l(&is->audioq, a_idx);
    reused = 1;

end:
    SDL_UnlockMutex(is->videoq.mutex);
    SDL_UnlockMutex(is->audioq.mutex);

    if (reused) {
        av_log(ffp, AV_LOG_INFO, "seek in buffer: target=%0.3f, start=%0.3f, drop video=%d audio=%d, remain video=%d audio=%d\n",
               seek_target / (double)AV_TIME_BASE, align_target / (double)AV_TIME_BASE,
               FFMAX(v_idx, 0), FFMAX(a_idx, 0), is->videoq.nb_packets, is->audioq.nb_packets);
    }
    return reused;
}

static void handle_seek_req(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    int64_t seek_target_origin = is->seek_pos;
    int64_t seek_target = is->seek_pos;
    double audio_delay = is->audio_st ? ffp_get_clock_extral_delay(&is->audclk) : 0;
    //当音轨提前时，为了显示视频画面，所以比正常时间点往前偏移 audio_delay
    if (audio_delay < 0) {
        seek_target += audio_delay * AV_TIME_BASE;
        if (seek_target < 0) {
            seek_target = 0;
        }
    }
    
    int64_t seek_min = is->seek_rel > 0 ? seek_target - is->seek_rel + 2: INT64_MIN;
    int64_t seek_max = is->seek_rel < 0 ? seek_target - is->seek_rel - 2: INT64_MAX;
    // FIXME the +-2 is due to rounding being not done in the correct direction in generation
    //      of the seek_pos/seek_rel variables
    
    /*
     #111 Fix A: 音视频起止时间戳不对齐时，demuxer 默认按视频(默认)流定位；当目标落在视频流
     覆盖范围之外（音轨提前开始 / 视频提前结束的区间），视频会被钳到最近关键帧并把音频一起
     拖偏（表现为 seek 必从视频边界处起播）。因此当视频流不覆盖目标、而音频流覆盖时，改用音频
     流索引定位，timestamp 需换算到该流 time_base。正常对齐文件视频总是覆盖目标，走默认分支，
     行为不变。byte seek 不参与。
     */
    int seek_stream_index = -1;
    int64_t seek_ts = seek_target, seek_ts_min = seek_min, seek_ts_max = seek_max;
    if (!(is->seek_flags & AVSEEK_FLAG_BYTE)
        && is->audio_st && !ffp_stream_covers_ts(is->video_st, seek_target)
        && ffp_stream_covers_ts(is->audio_st, seek_target)) {
        AVRational tb = is->audio_st->time_base;
        seek_stream_index = is->audio_stream;
        seek_ts     = av_rescale_q(seek_target, AV_TIME_BASE_Q, tb);
        seek_ts_min = (seek_min == INT64_MIN) ? INT64_MIN : av_rescale_q(seek_min, AV_TIME_BASE_Q, tb);
        seek_ts_max = (seek_max == INT64_MAX) ? INT64_MAX : av_rescale_q(seek_max, AV_TIME_BASE_Q, tb);
        av_log(ffp, AV_LOG_INFO, "FSAVSYNC seek by audio stream %d, target=%0.3f\n",
               seek_stream_index, seek_target / (double)AV_TIME_BASE);
    }
    
    ffp_toggle_buffering(ffp, 1);
    //fix after seek audio queue not flush cause wrong sound.
    SDL_AoutFlushAudio(ffp->aout);
    ffp_notify_msg3(ffp, FFP_MSG_BUFFERING_UPDATE, 0, 0);
    int ret;
    /*
     #111 按音频流定位（有真实视频但视频不覆盖目标）的特殊场景不走缓冲复用，保持原逻辑。
     纯音频/仅封面图时 ffp_stream_covers_ts(video_st) 恒为假，上面也会选中音频流定位，
     但这与 #111 无关，仍可复用缓冲。
     */
    int has_real_video = is->video_st && !(is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC);
    int in_buffer = (seek_stream_index < 0 || !has_real_video) && seek_in_buffer(ffp, seek_target);
    if (in_buffer) {
        ret = 0;
    } else {
        ret = avformat_seek_file(is->ic, seek_stream_index, seek_ts_min, seek_ts, seek_ts_max, is->seek_flags);
    }
    if (ret < 0) {
        av_log(NULL, AV_LOG_ERROR,
               "%s: error while seeking\n", is->ic->url);
    } else if (in_buffer) {
        //音视频队列已在 seek_in_buffer 中裁剪并切换 serial；封面图视频流仍需清空，随后由 queue_attachments_req 重新入队
        if (is->video_stream >= 0) {
            if (ffp->node_vdec) {
                ffpipenode_flush(ffp->node_vdec);
            }
            if (is->video_st && (is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC))
                packet_queue_flush(&is->videoq);
        }
        //内嵌字幕与主 demuxer 同源，读取位置没变，保留其队列；外挂字幕独立读取，仍需清空后由 ff_sub_seek_to 重新定位
        if (ff_sub_current_stream_type(is->ffSub) != 1)
            ff_sub_packet_queue_flush(is->ffSub);
    } else {
        if (is->audio_stream >= 0)
            packet_queue_flush(&is->audioq);
        if (is->video_stream >= 0) {
            if (ffp->node_vdec) {
                ffpipenode_flush(ffp->node_vdec);
            }
            packet_queue_flush(&is->videoq);
        }
        ff_sub_packet_queue_flush(is->ffSub);
    }
    if (ret >= 0) {
        if (is->seek_flags & AVSEEK_FLAG_BYTE) {
            ffp_set_clock(&is->extclk, NAN, 0);
        } else {
            ffp_set_clock(&is->extclk, seek_target_origin / (double)AV_TIME_BASE, 0);
        }
        
        is->latest_video_seek_load_serial = is->videoq.serial;
        is->latest_audio_seek_load_serial = is->audioq.serial;
        is->latest_seek_load_start_at = av_gettime();
    }
    
    //seek the extra subtitle
    int sec = (int)fftime_to_seconds(seek_target_origin);
    float delay = ff_sub_get_delay(is->ffSub);
    ff_sub_seek_to(is->ffSub, delay, sec);
    //ff_sub_set_delay(is->ffSub, delay, sec);
    
    //seek 后降低水位线，让播放器更快满足条件
    ffp->dcc.current_high_water_mark_in_ms = ffp->dcc.first_high_water_mark_in_ms;
    is->seek_req = 0;
    is->viddec.after_seek_frame = 1;
    is->queue_attachments_req = 1;
    //复用缓冲时 demuxer 读取位置不变：若已读到 EOF，队尾已有 EOF 空包，保持 eof 避免重复投递
    if (!in_buffer)
        is->eof = 0;
    //completed = 0;
    SDL_LockMutex(ffp->is->play_mutex);
    if (ffp->auto_resume) {
        is->pause_req = 0;
        if (ffp->packet_buffering)
            is->buffering_on = 1;
        ffp->auto_resume = 0;
        ffp_stream_update_pause_l(ffp);
    }
    //after seek file,just try force step next video frame.
    is->step_on_seeking = 1;
    //if (is->pause_req)
    //  ffp_step_to_next_frame_l(ffp);
    SDL_UnlockMutex(ffp->is->play_mutex);
    
    if (ffp->enable_accurate_seek) {
        /*
         pop old audio frames is necessary.
         when enable accurate seek,video decoder thread waiting until the accurate seek timeout！
         because the audio is paused,nobody cunsume the samples in sampq,and audio thread is waiting
         sampq empty condition,can't drop any audio frmame,so video decoder thread wait forever.
         */
        frame_queue_flush_old_serial(&is->sampq, is->audioq.serial);
        is->audio_buf_index = 0;
        is->audio_buf_size = 0;
        
        is->drop_aframe_count = 0;
        is->drop_vframe_count = 0;
        is->audio_accurate_seek_drop_diff = 0.0;
        SDL_LockMutex(is->accurate_seek_mutex);
        if (is->video_stream >= 0) {
            is->video_accurate_seek_req = 1;
        }
        if (is->audio_stream >= 0) {
            is->audio_accurate_seek_req = 1;
        }
        SDL_CondSignal(is->audio_accurate_seek_cond);
        SDL_CondSignal(is->video_accurate_seek_cond);
        SDL_UnlockMutex(is->accurate_seek_mutex);
    }
    
    ffp_notify_msg3(ffp, FFP_MSG_SEEK_COMPLETE, (int)fftime_to_milliseconds(seek_target_origin), ret);
    ffp_toggle_buffering(ffp, 1);
    
    if (is->show_mode != SHOW_MODE_VIDEO) {
        if (is->viddec.after_seek_frame) {
            int du = (int)(SDL_GetTickHR() - is->viddec.start_seek_time);
            is->viddec.after_seek_frame = 0;
            ffp_notify_msg2(ffp, FFP_MSG_AFTER_SEEK_FIRST_FRAME, du);
        }
    }
}

/* this thread gets the stream from the disk or the network */
static int read_thread(void *arg)
{
    FFPlayer *ffp = arg;
    VideoState *is = ffp->is;
    AVFormatContext *ic = NULL;
    int err, i, ret __unused;
    int st_index[AVMEDIA_TYPE_NB];
    AVPacket *pkt = NULL;
    int64_t stream_start_time;
    int completed = 0;
    int pkt_in_play_range = 0;
    SDL_mutex *wait_mutex = SDL_CreateMutex();
    int scan_all_pmts_set = 0;
    int64_t pkt_ts;
    int last_error = 0;
    int64_t prev_io_tick_counter = 0;
    int64_t io_tick_counter = 0;
    int init_ijkmeta = 0;
    int64_t icy_last_update_time = 0;
    
    if (!wait_mutex) {
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateMutex(): %s\n", SDL_GetError());
        ret = AVERROR(ENOMEM);
        goto fail;
    }

    memset(st_index, -1, sizeof(st_index));
    is->eof = 0;

    pkt = av_packet_alloc();
    if (!pkt) {
        av_log(NULL, AV_LOG_FATAL, "Could not allocate packet.\n");
        ret = AVERROR(ENOMEM);
        goto fail;
    }
    
    ic = avformat_alloc_context();
    if (!ic) {
        av_log(NULL, AV_LOG_FATAL, "Could not allocate context.\n");
        ret = AVERROR(ENOMEM);
        goto fail;
    }
    ic->interrupt_callback.callback = decode_interrupt_cb;
    ic->interrupt_callback.opaque = is;
    if (!av_dict_get(ffp->format_opts, "scan_all_pmts", NULL, AV_DICT_MATCH_CASE)) {
        av_dict_set(&ffp->format_opts, "scan_all_pmts", "1", AV_DICT_DONT_OVERWRITE);
        scan_all_pmts_set = 1;
    }
    if (av_stristart(is->filename, "rtmp", NULL) ||
        av_stristart(is->filename, "rtsp", NULL)) {
        // There is total different meaning for 'timeout' option in rtmp
        av_log(ffp, AV_LOG_WARNING, "remove 'timeout' option for rtmp.\n");
        av_dict_set(&ffp->format_opts, "timeout", NULL, 0);
        //av_dict_set(&ffp->format_opts, "rw_timeout", "5000000", 0);
    }

    if (ffp->skip_calc_frame_rate) {
        av_dict_set_int(&ic->metadata, "skip-calc-frame-rate", ffp->skip_calc_frame_rate, 0);
        av_dict_set_int(&ffp->format_opts, "skip-calc-frame-rate", ffp->skip_calc_frame_rate, 0);
    }

    if (ffp->iformat_name)
        is->iformat = av_find_input_format(ffp->iformat_name);
    
    err = avformat_open_input(&ic, is->filename, is->iformat, &ffp->format_opts);
    if (err < 0) {
        ret = -1;
        
        av_log(NULL, AV_LOG_ERROR, "open failed:%s,err:%d,[%s]\n", av_err2str(err), err, is->filename);
        last_error = err;
        goto fail;
    }
    
    ffp_notify_str2(ffp, FFP_MSG_OPEN_INPUT, ic->iformat->name);
    if (scan_all_pmts_set)
        av_dict_set(&ffp->format_opts, "scan_all_pmts", NULL, AV_DICT_MATCH_CASE);
    const AVDictionaryEntry *t = NULL;
#if IS_FFMPEG_6
    while ((t = av_dict_iterate(ffp->format_opts, t)))
#else
    while ((t = av_dict_get(ffp->format_opts, "", t, AV_DICT_IGNORE_SUFFIX)))
#endif
    {
        av_log(NULL, AV_LOG_ERROR, "format Option %s not found.\n", t->key);
    }
    is->ic = ic;
    //ic->debug |= FF_FDEBUG_TS;
    if (ffp->genpts)
        ic->flags |= AVFMT_FLAG_GENPTS;

    //av_format_inject_global_side_data(ic);
    
    if (ffp->find_stream_info) {
        AVDictionary **opts;
        int orig_nb_streams = ic->nb_streams;

        err = ffp_setup_find_stream_info_opts(ic, ffp->codec_opts, &opts);
        if (err < 0) {
            av_log(NULL, AV_LOG_ERROR,
                   "Error setting up avformat_find_stream_info() options\n");
            ret = err;
            goto fail;
        }
        do {
            if (av_stristart(is->filename, "data:", NULL) && orig_nb_streams > 0) {
                for (i = 0; i < orig_nb_streams; i++) {
                    if (!ic->streams[i] || !ic->streams[i]->codecpar || ic->streams[i]->codecpar->profile == AV_PROFILE_UNKNOWN) {
                        break;
                    }
                }

                if (i == orig_nb_streams) {
                    break;
                }
            }
            int cleared_noheader = 0;
            if (ffp->infinite_buffer && ic->iformat && ic->iformat->name &&
                strcmp(ic->iformat->name, "mpegts") == 0 &&
                (ic->ctx_flags & AVFMTCTX_NOHEADER) && ic->nb_streams > 0) {
                int has_video = 0;
                int has_audio = 0;
                for (i = 0; i < (int)ic->nb_streams; i++) {
                    AVStream *st = ic->streams[i];
                    if (st && st->codecpar) {
                        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
                            has_video = 1;
                        else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
                            has_audio = 1;
                    }
                }
                if (has_video && (ffp->audio_disable || has_audio)) {
                    ic->ctx_flags &= ~AVFMTCTX_NOHEADER;
                    cleared_noheader = 1;
                    if (ic->fps_probe_size < 0)
                        ic->fps_probe_size = 0;
                    // With AVFMTCTX_NOHEADER cleared, avformat_find_stream_info returns as soon as
                    // stream parameters are ready, so raise tight caps before the single call
                    // instead of calling avformat_find_stream_info a second time (which crashes
                    // after FFmpeg frees FFStream.info at the end of the first call).
                    if (ic->max_analyze_duration > 0 && ic->max_analyze_duration < 5000000)
                        ic->max_analyze_duration = 5000000;
                    if (ic->probesize > 0 && ic->probesize < 10000000)
                        ic->probesize = 10000000;
                    ALOGI("live mpegts fast probe: cleared AVFMTCTX_NOHEADER (streams=%u, fps_probe_size=%d, analyzeduration=%lld, probesize=%lld)\n",
                          ic->nb_streams, ic->fps_probe_size,
                          (long long)ic->max_analyze_duration, (long long)ic->probesize);
                }
            }
            err = avformat_find_stream_info(ic, opts);
            if (err >= 0 && !ffp->video_disable && !is->abort_request) {
                for (i = 0; i < (int)ic->nb_streams; i++) {
                    AVStream *st = ic->streams[i];
                    if (st && st->codecpar &&
                        st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
                        !(st->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
                        (st->codecpar->width <= 0 || st->codecpar->height <= 0)) {
                        ALOGW("video stream dimensions missing after probe (stream=%d, analyzeduration=%lld, probesize=%lld)\n",
                              i, (long long)ic->max_analyze_duration, (long long)ic->probesize);
                        break;
                    }
                }
            }
            if (cleared_noheader) {
                ic->ctx_flags |= AVFMTCTX_NOHEADER;
            }
        } while(0);
        ffp_notify_msg1(ffp, FFP_MSG_FIND_STREAM_INFO);

        for (i = 0; i < orig_nb_streams; i++)
            av_dict_free(&opts[i]);
        av_freep(&opts);

        if (err < 0) {
            av_log(NULL, AV_LOG_WARNING,
                   "%s: could not find codec parameters\n", is->filename);
            ret = -1;
            goto fail;
        }
    }
    if (ic->pb)
        ic->pb->eof_reached = 0; // FIXME hack, ffplay maybe should not use avio_feof() to test for the end

    if (ffp->seek_by_bytes < 0)
        ffp->seek_by_bytes = !(ic->iformat->flags & AVFMT_NO_BYTE_SEEK) &&
        !!(ic->iformat->flags & AVFMT_TS_DISCONT) &&
        strcmp("ogg", ic->iformat->name);


    is->max_frame_duration = (ic->iformat->flags & AVFMT_TS_DISCONT) ? 10.0 : 3600.0;
    is->max_frame_duration = 10.0;
    av_log(ffp, AV_LOG_INFO, "max_frame_duration: %.3f\n", is->max_frame_duration);

    /* if seeking requested, we execute it */
    if (ffp->start_time != AV_NOPTS_VALUE) {
        int64_t timestamp;

        timestamp = ffp->start_time;
        /* add the stream start time */
        if (ic->start_time != AV_NOPTS_VALUE)
            timestamp += ic->start_time;
        ret = avformat_seek_file(ic, -1, INT64_MIN, timestamp, INT64_MAX, 0);
        if (ret < 0) {
            av_log(NULL, AV_LOG_WARNING, "%s: could not seek to position %0.3f\n",
                    is->filename, (double)timestamp / AV_TIME_BASE);
        }
    }

    is->realtime = is_realtime(ic);

    av_dump_format(ic, 0, is->filename, 0);

    int video_stream_count = 0;
    int h264_stream_count = 0;
    int first_h264_stream = -1;
    for (i = 0; i < ic->nb_streams; i++) {
        AVStream *st = ic->streams[i];
        enum AVMediaType type = st->codecpar->codec_type;
        st->discard = AVDISCARD_ALL;

        // choose first h264
        if (type == AVMEDIA_TYPE_VIDEO) {
            enum AVCodecID codec_id = st->codecpar->codec_id;
            video_stream_count++;
            if (codec_id == AV_CODEC_ID_H264) {
                h264_stream_count++;
                if (first_h264_stream < 0)
                    first_h264_stream = i;
            }
        }
    }
    if (video_stream_count > 1 && st_index[AVMEDIA_TYPE_VIDEO] < 0) {
        st_index[AVMEDIA_TYPE_VIDEO] = first_h264_stream;
        av_log(NULL, AV_LOG_WARNING, "multiple video stream found, prefer first h264 stream: %d\n", first_h264_stream);
    }
    if (!ffp->video_disable)
        st_index[AVMEDIA_TYPE_VIDEO] =
            av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO,
                                st_index[AVMEDIA_TYPE_VIDEO], -1, NULL, 0);
    
    if (!ffp->audio_disable) {
        st_index[AVMEDIA_TYPE_AUDIO] =
            av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO,
                                st_index[AVMEDIA_TYPE_AUDIO],
                                st_index[AVMEDIA_TYPE_VIDEO],
                                NULL, 0);
        // [Audio] Fallback: av_find_best_stream skips audio streams whose codec params
        // (nb_channels / sample_rate) are 0 – this happens with pcm_dvd in DVD-ISO
        // files when avformat_find_stream_info hits max_analyze_duration before it can
        // decode the first LPCM private-stream header.  Scan all streams manually and
        // select the first audio stream for which a decoder exists.
        if (st_index[AVMEDIA_TYPE_AUDIO] < 0) {
            for (int fbs_i = 0; fbs_i < (int)ic->nb_streams; fbs_i++) {
                AVStream *fbs_st = ic->streams[fbs_i];
                if (fbs_st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                    enum AVCodecID codec_id = fbs_st->codecpar->codec_id;
                    int is_inband_param_codec = codec_id == AV_CODEC_ID_PCM_DVD ||
                                                codec_id == AV_CODEC_ID_PCM_S16BE_PLANAR ||
                                                codec_id == AV_CODEC_ID_ADPCM_G722 ||
                                                codec_id == AV_CODEC_ID_ADPCM_G726;
                    if (avcodec_find_decoder(codec_id) != NULL && is_inband_param_codec) {
                        av_log(NULL, AV_LOG_WARNING,
                            "[Audio] av_find_best_stream returned -1 (incomplete codec params),"
                            " fallback to stream %d codec=%s channels=%d sample_rate=%d\n",
                            fbs_i, avcodec_get_name(fbs_st->codecpar->codec_id),
                            fbs_st->codecpar->ch_layout.nb_channels,
                            fbs_st->codecpar->sample_rate);
                        st_index[AVMEDIA_TYPE_AUDIO] = fbs_i;
                        break;
                    }
                }
            }
        }
    }
   
    if (!ffp->video_disable && !ffp->subtitle_disable)
        st_index[AVMEDIA_TYPE_SUBTITLE] =
            av_find_best_stream(ic, AVMEDIA_TYPE_SUBTITLE,
                                st_index[AVMEDIA_TYPE_SUBTITLE],
                                (st_index[AVMEDIA_TYPE_AUDIO] >= 0 ?
                                 st_index[AVMEDIA_TYPE_AUDIO] :
                                 st_index[AVMEDIA_TYPE_VIDEO]),
                                NULL, 0);

    is->show_mode = ffp->show_mode;

    /* open video before audio so video_st/viddec are initialized before audio callback checks sync_av_start */
    ret = -1;
    if (st_index[AVMEDIA_TYPE_VIDEO] >= 0) {
        ret = ffp_stream_component_open(ffp, st_index[AVMEDIA_TYPE_VIDEO]);
    }

    if (st_index[AVMEDIA_TYPE_AUDIO] >= 0) {
        ffp_stream_component_open(ffp, st_index[AVMEDIA_TYPE_AUDIO]);
    }
    if (is->show_mode == SHOW_MODE_NONE)
        is->show_mode = ret >= 0 ? SHOW_MODE_VIDEO : SHOW_MODE_RDFT;
    
    //tell subtitle stream is ready.
    subtile_update_ic(ffp, is, st_index);
    ffp_notify_msg1(ffp, FFP_MSG_COMPONENT_OPEN);

    if (!ffp->ijkmeta_delay_init) {
        ijkmeta_set_avformat_context_l(ffp->meta, ic);
    }

    /*a hdr 4k video,bit rate is 71404785,when max buffer size less than 10MB,
     the audio play may be pause-play-pause,so max buffer size need increase by movie bit rate
     */
    ffp->stat.bit_rate = ic->bit_rate;
    
    if (ffp->dcc.max_buffer_size == 0) {
        auto_decide_buffer_size(ffp);
    }
    
    if (is->video_stream < 0 && is->audio_stream < 0) {
        av_log(NULL, AV_LOG_FATAL, "Failed to open file '%s' or configure filtergraph\n",
               is->filename);
        //record open stream err code.
        if (is->audio_stream < 0) {
            last_error |= 1;
        } else if (is->video_stream < 0) {
            last_error |= 2;
        }
        ret = -1;
        goto fail;
    }
    if (is->audio_stream >= 0) {
        is->audioq.is_buffer_indicator = 1;
        is->buffer_indicator_queue = &is->audioq;
    } else if (is->video_stream >= 0) {
        is->videoq.is_buffer_indicator = 1;
        is->buffer_indicator_queue = &is->videoq;
    } else {
        assert("invalid streams");
    }

    if (ffp->infinite_buffer < 0 && is->realtime)
        ffp->infinite_buffer = 1;

    if (!ffp->render_wait_start && !ffp->start_on_prepared)
        ffp_toggle_pause(ffp, 1);
    ffp->prepared = true;
    ffp_notify_msg1(ffp, FFP_MSG_PREPARED);
    if (!ffp->render_wait_start && !ffp->start_on_prepared) {
        while (is->pause_req && !is->abort_request) {
            SDL_Delay(20);
        }
    }
    if (ffp->auto_resume) {
        ffp_notify_msg1(ffp, FFP_REQ_START);
        ffp->auto_resume = 0;
    }
    /* offset should be seeked*/
    if (ffp->seek_at_start > 0) {
        ffp_seek_to_l(ffp, (long)(ffp->seek_at_start));
    }

    for (;;) {
        if (is->abort_request)
            break;
#if CONFIG_RTSP_DEMUXER || CONFIG_MMSH_PROTOCOL
        if (is->paused &&
                (!strcmp(ic->iformat->name, "rtsp") ||
                 (ic->pb && !strncmp(ffp->input_filename, "mmsh:", 5)))) {
            /* wait 10 ms to avoid trying to get another packet */
            /* XXX: horrible */
            SDL_Delay(10);
            continue;
        }
#endif
        
        if (is->seek_req) {
            handle_seek_req(ffp);
            completed = 0;
        }
        
        if (is->queue_attachments_req) {
            if (is->video_st && (is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
                if ((ret = av_packet_ref(pkt, &is->video_st->attached_pic)) < 0)
                    goto fail;
                packet_queue_put(&is->videoq, pkt);
                packet_queue_put_nullpacket(&is->videoq, pkt, is->video_stream);
            }
            is->queue_attachments_req = 0;
        }

        /* if the queue are full, no need to read more */
        if (ffp->infinite_buffer < 1 && !is->seek_req &&
            (is->audioq.size + is->videoq.size + ff_sub_frame_cache_remaining(is->ffSub) > max_buffer_size(ffp)
            || (   stream_has_enough_packets(is->audio_st, is->audio_stream, &is->audioq, MIN_FRAMES)
                && stream_has_enough_packets(is->video_st, is->video_stream, &is->videoq, MIN_FRAMES)
                && ff_sub_has_enough_packets(is->ffSub, MIN_FRAMES)))) {
            //缓冲已足够即结束 buffering；seek 复用缓冲且已 EOF 时也要走到这里，否则会一直处于 buffering
            ffp_toggle_buffering(ffp, 0);
            /* wait 10 ms */
            SDL_LockMutex(wait_mutex);
            SDL_CondWaitTimeout(is->continue_read_thread, wait_mutex, 10);
            SDL_UnlockMutex(wait_mutex);
            continue;
        }
        if ((!is->paused || completed) &&
            (!is->audio_st || (is->auddec.finished == is->audioq.serial && frame_queue_nb_remaining(&is->sampq) == 0)) &&
            (!is->video_st || (is->viddec.finished == is->videoq.serial && frame_queue_nb_remaining(&is->pictq) == 0)) &&
            !is->step) {
            if (ffp->loop != 1 && (!ffp->loop || --ffp->loop)) {
                ffp_stream_seek(is, ffp->start_time != AV_NOPTS_VALUE ? ffp->start_time : 0, 0, 0);
            } else if (ffp->autoexit) {
                ret = AVERROR_EOF;
                goto fail;
            } else {
                ffp_statistic_l(ffp);
                if (completed) {
                    av_log(ffp, AV_LOG_INFO, "ffp_toggle_buffering: eof\n");
                    SDL_LockMutex(wait_mutex);
                    // infinite wait may block shutdown
                    while(!is->abort_request && !is->seek_req)
                        SDL_CondWaitTimeout(is->continue_read_thread, wait_mutex, 100);
                    SDL_UnlockMutex(wait_mutex);
                    if (!is->abort_request)
                        continue;
                } else {
                    completed = 1;
                    ffp->auto_resume = 0;

                    // TODO: 0 it's a bit early to notify complete here
                    ffp_toggle_buffering(ffp, 0);
                    ffp_toggle_pause(ffp, 1);
                    if (ffp->error) {
                        av_log(ffp, AV_LOG_INFO, "ffp_toggle_buffering: error: %d\n", ffp->error);
                        ffp_notify_msg2(ffp, FFP_MSG_ERROR, ffp->error);
                    } else {
                        av_log(ffp, AV_LOG_INFO, "ffp_toggle_buffering: completed: OK\n");
                        ffp_notify_msg1(ffp, FFP_MSG_COMPLETED);
                    }
                }
            }
        }
        
        pkt->flags = 0;
        ret = av_read_frame(ic, pkt);
        if (ret < 0) {
            int pb_eof = 0;
            int pb_error = 0;
            //monkey_log("av_read_frame failed:%4s\n",av_err2str(ret));
            //if ((ret == AVERROR_EOF || avio_feof(ic->pb)) && !is->eof) {
            if (ret == AVERROR_EOF && !is->eof) {
                ffp_check_buffering_l(ffp);
                pb_eof = 1;
                // check error later
            }
            if (ic->pb && ic->pb->error) {
                //pb_eof = 1;
                pb_error = ic->pb->error;
            }
            if (ret == AVERROR_EXIT) {
                pb_eof = 1;
                pb_error = AVERROR_EXIT;
            }

            if (pb_eof) {
                if (is->video_stream >= 0)
                    packet_queue_put_nullpacket(&is->videoq, pkt, is->video_stream);
                if (is->audio_stream >= 0)
                    packet_queue_put_nullpacket(&is->audioq, pkt, is->audio_stream);
                int st = ff_sub_get_current_stream(is->ffSub, NULL);
                if (st >= 0) {
                    ff_sub_put_null_packet(is->ffSub, pkt, st);
                }
                is->eof = 1;
            }
            if (pb_error) {
                if (is->video_stream >= 0)
                    packet_queue_put_nullpacket(&is->videoq, pkt, is->video_stream);
                if (is->audio_stream >= 0)
                    packet_queue_put_nullpacket(&is->audioq, pkt, is->audio_stream);
                int st = ff_sub_get_current_stream(is->ffSub, NULL);
                if (st >= 0) {
                    ff_sub_put_null_packet(is->ffSub, pkt, st);
                }
                //is->eof = 1;
                ffp->error = pb_error;
                const char * err_str = av_err2str(ffp->error);
                av_log(ffp, AV_LOG_ERROR, "av_read_frame error: %s\n", err_str);
                // break;
            } else {
                ffp->error = 0;
            }
            if (is->eof) {
                ffp_toggle_buffering(ffp, 0);
                //SDL_Delay(100);
                SDL_LockMutex(wait_mutex);
                SDL_CondWaitTimeout(is->continue_read_thread, wait_mutex, 100);
                SDL_UnlockMutex(wait_mutex);
            }
//            ffpplay code
//            if (ic->pb && ic->pb->error) {
//                if (ffp->autoexit)
//                    goto fail;
//                else
//                    break;
//            }
            
            uint32_t ms = 10;
            if (pb_error == -ENETUNREACH) {
                ms = 1000;
            }
            SDL_LockMutex(wait_mutex);
            SDL_CondWaitTimeout(is->continue_read_thread, wait_mutex, ms);
            SDL_UnlockMutex(wait_mutex);
            //not continue: when use ijkio cache and the pb_error has error and seek approach to cache end position,need ffp_check_buffering_l also otherwise can't play!
            //ffp_statistic_l(ffp);
            //continue;
        } else {
            is->eof = 0;
            
            int64_t now = av_gettime_relative() / 1000;
            if (now - icy_last_update_time > ffp->icy_update_period) {
                icy_last_update_time = now;
                int r = ijkmeta_update_icy_from_avformat_context_l(ffp->meta, ic);
                if (r > 0) {
                    ffp_notify_msg1(ffp, FFP_MSG_ICY_META_CHANGED);
                }
            }
            
            if (pkt->flags & AV_PKT_FLAG_DISCONTINUITY) {
                #warning TESTME
                if (is->audio_stream >= 0) {
                    is->audioq.serial++;
                    //packet_queue_put(&is->audioq, &flush_pkt);
                }
                if (is->video_stream >= 0) {
                    is->videoq.serial++;
                    //packet_queue_put(&is->videoq, &flush_pkt);
                }
            }
            
            do {
#if IS_TILEGRID_HEIC_ENABLED
                if (ic->nb_stream_groups > 0) {
                    for (unsigned int i = 0; i < ic->nb_stream_groups; i++) {
                        AVStreamGroup *group = ic->stream_groups[i];
                        // 1. 获取该组内包含的 stream 数量
                        unsigned int count = group->nb_streams;

                        av_log(NULL, AV_LOG_INFO,
                               "HEIC Group %u (Type: %d) contains %u streams.\n",
                               i, group->type, count);

                        // 2. 只有当类型是 Tile Grid 时，才进行拼图逻辑判断
                        if (group->type == AV_STREAM_GROUP_PARAMS_TILE_GRID) {
                            AVStreamGroupTileGrid *grid = group->params.tile_grid;
                            av_log(NULL, AV_LOG_INFO,
                                   "HEIC Tile grid: nb_tiles=%u, canvas=%dx%d, roi=(%d,%d %dx%d)\n",
                                   grid->nb_tiles, grid->coded_width, grid->coded_height,
                                   grid->horizontal_offset, grid->vertical_offset,
                                   grid->width, grid->height);

                            // 3. 找到 pkt->stream_index 在 group 中的位置 j
                            int group_stream_idx = -1;
                            for (unsigned int j = 0; j < group->nb_streams; j++) {
                                if (group->streams[j]->index == pkt->stream_index) {
                                    group_stream_idx = (int)j;
                                    break;
                                }
                            }
                            if (group_stream_idx < 0) {
                                // packet 不属于该 group，跳过
                                continue;
                            }

                            // 4. 通过 grid->offsets[].idx 找到对应 tile
                            int tile_index = -1;
                            int tile_x = 0, tile_y = 0;
                            for (unsigned int t = 0; t < grid->nb_tiles; t++) {
                                if ((int)grid->offsets[t].idx == group_stream_idx) {
                                    tile_index = (int)t;
                                    tile_x = grid->offsets[t].horizontal;
                                    tile_y = grid->offsets[t].vertical;
                                    break;
                                }
                            }
                            if (tile_index < 0) {
                                continue;
                            }

                            AVStream *tile_st = group->streams[group_stream_idx];

                            // 5. 为 packet 附加 tile 元数据 (opaque_ref)
                            AVBufferRef *meta_buf = av_buffer_alloc(sizeof(FSTileGridMetadata));
                            if (meta_buf) {
                                FSTileGridMetadata *meta = (FSTileGridMetadata *)meta_buf->data;
                                meta->tile_index = tile_index;
                                meta->nb_tiles   = (int)grid->nb_tiles;
                                meta->canvas_w   = grid->coded_width;
                                meta->canvas_h   = grid->coded_height;
                                meta->roi_x      = grid->horizontal_offset;
                                meta->roi_y      = grid->vertical_offset;
                                meta->w          = grid->width;
                                meta->h          = grid->height;
                                meta->tile_x     = tile_x;
                                meta->tile_y     = tile_y;
                                meta->tile_w     = tile_st->codecpar ? tile_st->codecpar->width  : 0;
                                meta->tile_h     = tile_st->codecpar ? tile_st->codecpar->height : 0;

                                // 释放之前可能挂载的 opaque_ref，以防重复 put 叠加
                                if (pkt->opaque_ref) {
                                    av_buffer_unref(&pkt->opaque_ref);
                                }
                                pkt->opaque_ref = meta_buf;
                            }

                            av_log(NULL, AV_LOG_DEBUG,
                                   "HEIC put tile packet: group=%u stream=%d tile_idx=%d pos=(%d,%d)\n",
                                   i, pkt->stream_index, tile_index, tile_x, tile_y);

                            packet_queue_put(&is->videoq, pkt);
                        }
                    }
                    break;
                }
#endif
                AVStream *st = ic->streams[pkt->stream_index];
                /* check if packet is in play range specified by user, then queue, otherwise discard */
                stream_start_time = st->start_time;
                pkt_ts = pkt->pts == AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
                pkt_in_play_range = ffp->duration == AV_NOPTS_VALUE ||
                        (pkt_ts - (stream_start_time != AV_NOPTS_VALUE ? stream_start_time : 0)) *
                        av_q2d(ic->streams[pkt->stream_index]->time_base) -
                        (double)(ffp->start_time != AV_NOPTS_VALUE ? ffp->start_time : 0) / AV_TIME_BASE
                        <= ((double)ffp->duration / AV_TIME_BASE);
                if (!pkt_in_play_range) {
                    av_packet_unref(pkt);
                } else {
                    int stream_index = pkt->stream_index;
                    if (stream_index == is->audio_stream) {
                        packet_queue_put(&is->audioq, pkt);
                    } else if (stream_index == is->video_stream
                               && !(is->video_st && (is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC))) {
                        packet_queue_put(&is->videoq, pkt);
                    } else {
                        int sub_pending_stream;
                        int sub_stream = ff_sub_get_current_stream(is->ffSub, &sub_pending_stream);
                        if (stream_index == sub_stream && sub_pending_stream == -2) {
                            ff_sub_put_packet(is->ffSub, pkt);
                        } else if (stream_index == sub_pending_stream) {
                            ff_sub_put_packet_backup(is->ffSub, pkt);
                        } else {
                            av_packet_unref(pkt);
                        }
                    }
                }
            } while (0);
            
            //ffp_statistic_l(ffp);

            if (ffp->ijkmeta_delay_init && !init_ijkmeta &&
                    (ffp->first_video_frame_rendered || !is->video_st) && (ffp->first_audio_frame_rendered || !is->audio_st)) {
                ijkmeta_set_avformat_context_l(ffp->meta, ic);
                init_ijkmeta = 1;
            }

        }
        
        monkey_log("av_read_frame %s : %0.2f\n",pkt->stream_index == is->audio_stream ? "audio" : "video", pkt->pts * av_q2d(ic->streams[pkt->stream_index]->time_base));
        
        ffp_statistic_l(ffp);
        
        if (ffp->packet_buffering) {
            io_tick_counter = SDL_GetTickHR();
            //首帧秒开，每隔50ms检查一次缓冲情况
            if ((!ffp->first_video_frame_rendered && is->video_st) || (!ffp->first_audio_frame_rendered && is->audio_st)) {
                if (abs((int)(io_tick_counter - prev_io_tick_counter)) > FAST_BUFFERING_CHECK_PER_MILLISECONDS) {
                    prev_io_tick_counter = io_tick_counter;
                    ffp->dcc.current_high_water_mark_in_ms = ffp->dcc.first_high_water_mark_in_ms;
                    ffp_check_buffering_l(ffp);
                }
            } else if (is->seek_buffering) {
                //seek之后，执行快速检查，50ms一次；让播放器更快的查询是否满足播放条件
                if (abs((int)(io_tick_counter - prev_io_tick_counter)) > FAST_BUFFERING_CHECK_PER_MILLISECONDS) {
                    prev_io_tick_counter = io_tick_counter;
                    ffp_check_buffering_l(ffp);
                }
            } else {
                //非首帧，每隔500ms检查一次缓冲情况
                if (abs((int)(io_tick_counter - prev_io_tick_counter)) > BUFFERING_CHECK_PER_MILLISECONDS) {
                    prev_io_tick_counter = io_tick_counter;
                    ffp_check_buffering_l(ffp);
                }
            }
        }
    }

    ret = 0;
 fail:
    if (ic && !is->ic)
        avformat_close_input(&ic);
    
    av_packet_free(&pkt);
            
    if (!ffp->prepared || !is->abort_request) {
        ffp_notify_msg2(ffp, FFP_MSG_ERROR, last_error);
    }
    SDL_DestroyMutex(wait_mutex);
    return 0;
}

VideoState *ffp_stream_open(FFPlayer *ffp, const char *filename, AVInputFormat *iformat)
{
    assert(!ffp->is);
    VideoState *is;

    is = av_mallocz(sizeof(VideoState));
    if (!is)
        return NULL;
    is->video_stream = -1;
    is->audio_stream = -1;
    is->filename = av_strdup(filename);
    if (!is->filename)
        goto fail;
    is->iformat = iformat;
    is->ytop    = 0;
    is->xleft   = 0;
#if defined(__ANDROID__)
    if (ffp->soundtouch_enable) {
        is->handle = ijk_soundtouch_create();
    }
#endif

    /* start video display */
    if (frame_queue_init(&is->pictq, &is->videoq, ffp->pictq_size, 1) < 0)
        goto fail;
    if (frame_queue_init(&is->sampq, &is->audioq, SAMPLE_QUEUE_SIZE, 1) < 0)
        goto fail;

    if (packet_queue_init(&is->videoq) < 0 ||
        packet_queue_init(&is->audioq) < 0)
        goto fail;
    
    
    AVDictionary *opts = NULL;
    
    char *ic_string_val_keys[] = {"user_agent", "http_proxy", NULL};
    {
        char **ic_key_header = ic_string_val_keys;
        const char *ic_key;
        while ((ic_key = *ic_key_header)) {
            AVDictionaryEntry *entry = av_dict_get(ffp->format_opts, ic_key, NULL, AV_DICT_IGNORE_SUFFIX);
            if (entry && entry->value)
                av_dict_set(&opts, ic_key, entry->value, 0);
            ic_key_header++;
        }
    }
//    av_dict_set(&opts, "http_proxy", "http://127.0.0.1:8888", 0);
    av_dict_set_intptr(&opts, "ijkapplication", (intptr_t)ffp->app_ctx, 0);
    
    if (!ffp->subtitle_disable && ff_sub_init(&is->ffSub, opts) < 0) {
        av_dict_free(&opts);
        goto fail;
    }
    av_dict_free(&opts);
    if (!(is->continue_read_thread = SDL_CreateCond())) {
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateCond(): %s\n", SDL_GetError());
        goto fail;
    }

    if (!(is->video_accurate_seek_cond = SDL_CreateCond())) {
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateCond(): %s\n", SDL_GetError());
        ffp->enable_accurate_seek = 0;
    }

    if (!(is->audio_accurate_seek_cond = SDL_CreateCond())) {
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateCond(): %s\n", SDL_GetError());
        ffp->enable_accurate_seek = 0;
    }

    ffp_init_clock(&is->vidclk, &is->videoq.serial, "video");
    ffp_init_clock(&is->audclk, &is->audioq.serial, "audio");
    ffp_init_clock(&is->extclk, &is->extclk.clock_serial, "etx");
    is->audio_clock_serial = -1;
    is->audio_clock = NAN;
    if (ffp->startup_volume < 0)
        av_log(NULL, AV_LOG_WARNING, "-volume=%d < 0, setting to 0\n", ffp->startup_volume);
    if (ffp->startup_volume > 100)
        av_log(NULL, AV_LOG_WARNING, "-volume=%d > 100, setting to 100\n", ffp->startup_volume);
    ffp->startup_volume = av_clip(ffp->startup_volume, 0, 100);
    ffp->startup_volume = av_clip(SDL_MIX_MAXVOLUME * ffp->startup_volume / 100, 0, SDL_MIX_MAXVOLUME);
    is->audio_volume = ffp->startup_volume;
    is->muted = 0;

    is->play_mutex = SDL_CreateMutex();
    is->accurate_seek_mutex = SDL_CreateMutex();
    ffp->is = is;
    ffp_update_master_sync_type(ffp, 0);
    is->pause_req = !ffp->start_on_prepared;

    is->video_refresh_tid = SDL_CreateThreadEx(&is->_video_refresh_tid, ffp_video_refresh_thread, ffp, "ff_vout");
    if (!is->video_refresh_tid) {
        av_freep(&ffp->is);
        return NULL;
    }

    is->initialized_decoder = 0;
    is->read_tid = SDL_CreateThreadEx(&is->_read_tid, read_thread, ffp, "ff_read");
    if (!is->read_tid) {
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateThread(): %s\n", SDL_GetError());
        goto fail;
    }

#if defined(__ANDROID__)
    if (ffp->async_init_decoder && !ffp->video_disable && ffp->video_mime_type && strlen(ffp->video_mime_type) > 0
                    && ffp->mediacodec_default_name && strlen(ffp->mediacodec_default_name) > 0) {
        if (ffp->mediacodec_all_videos || ffp->mediacodec_avc || ffp->mediacodec_hevc || ffp->mediacodec_mpeg2) {
            decoder_init(&is->viddec, NULL, &is->videoq, is->continue_read_thread);
            ffp->node_vdec = ffpipeline_init_video_decoder(ffp->pipeline, ffp);
        }
    }
#endif
    is->initialized_decoder = 1;

    return is;
fail:
    is->initialized_decoder = 1;
    is->abort_request = true;
    if (is->video_refresh_tid)
        SDL_WaitThread(is->video_refresh_tid, NULL);
    ffp_stream_close(ffp);
    return NULL;
}
