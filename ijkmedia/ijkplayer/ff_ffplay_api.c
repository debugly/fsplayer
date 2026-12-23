/*
 * ff_ffplay_api.c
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
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "libavutil/avstring.h"
#include "libavutil/mem.h"
#include "libavformat/avformat.h"
#if CONFIG_AVDEVICE
#include "libavdevice/avdevice.h"
#endif
#include "ijksdl/ijksdl_log.h"
#include "ijkavformat/ijkavformat.h"
#include "ijkmeta.h"
#include "ijkversion.h"
#include "ff_ffplay_debug.h"
#include "ff_frame_queue.h"
#include "ff_packet_list.h"
#include "ff_subtitle.h"
#include "ff_muxer.h"
#include "ff_recorder.h"
#if defined(__ANDROID__)
#include "ijksdl/android/ijksdl_vout_android_vulkan.h"
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#define FSVERSION_GET_MAJOR(x)     ((x >> 16) & 0xFF)
#define FSVERSION_GET_MINOR(x)     ((x >>  8) & 0xFF)
#define FSVERSION_GET_MICRO(x)     ((x      ) & 0xFF)


/*****************************************************************************
 * end last line in ffplay.c
 ****************************************************************************/

static bool g_ffmpeg_global_inited = false;

inline static int log_level_av_to_ijk(int av_level)
{
    int ijk_level = FS_LOG_VERBOSE;
    if      (av_level <= AV_LOG_PANIC)      ijk_level = FS_LOG_FATAL;
    else if (av_level <= AV_LOG_FATAL)      ijk_level = FS_LOG_FATAL;
    else if (av_level <= AV_LOG_ERROR)      ijk_level = FS_LOG_ERROR;
    else if (av_level <= AV_LOG_WARNING)    ijk_level = FS_LOG_WARN;
    else if (av_level <= AV_LOG_INFO)       ijk_level = FS_LOG_INFO;
    // AV_LOG_VERBOSE means detailed info
    else if (av_level <= AV_LOG_VERBOSE)    ijk_level = FS_LOG_INFO;
    else if (av_level <= AV_LOG_DEBUG)      ijk_level = FS_LOG_DEBUG;
    else if (av_level <= AV_LOG_TRACE)      ijk_level = FS_LOG_VERBOSE;
    else                                    ijk_level = FS_LOG_VERBOSE;
    return ijk_level;
}

inline static int log_level_ijk_to_av(int ijk_level)
{
    int av_level = FS_LOG_VERBOSE;
    if      (ijk_level >= FS_LOG_SILENT)   av_level = AV_LOG_QUIET;
    else if (ijk_level >= FS_LOG_FATAL)    av_level = AV_LOG_FATAL;
    else if (ijk_level >= FS_LOG_ERROR)    av_level = AV_LOG_ERROR;
    else if (ijk_level >= FS_LOG_WARN)     av_level = AV_LOG_WARNING;
    else if (ijk_level >= FS_LOG_INFO)     av_level = AV_LOG_INFO;
    // AV_LOG_VERBOSE means detailed info
    else if (ijk_level >= FS_LOG_DEBUG)    av_level = AV_LOG_DEBUG;
    else if (ijk_level >= FS_LOG_VERBOSE)  av_level = AV_LOG_TRACE;
    else if (ijk_level >= FS_LOG_DEFAULT)  av_level = AV_LOG_TRACE;
    else if (ijk_level >= FS_LOG_UNKNOWN)  av_level = AV_LOG_TRACE;
    else                                    av_level = AV_LOG_TRACE;
    return av_level;
}

static void ffp_log_callback_brief(void *ptr, int level, const char *fmt, va_list vl)
{
    if (level > av_log_get_level())
        return;

    int ffplv __unused = log_level_av_to_ijk(level);
    VLOG(ffplv, FS_LOG_TAG, fmt, vl);
}

static void ffp_log_callback_report(void *ptr, int level, const char *fmt, va_list vl)
{
    if (level > av_log_get_level())
        return;

    int ffplv __unused = log_level_av_to_ijk(level);

    va_list vl2;
    char line[1024];
    static int print_prefix = 1;

    va_copy(vl2, vl);
    // av_log_default_callback(ptr, level, fmt, vl);
    av_log_format_line(ptr, level, fmt, vl2, line, sizeof(line), &print_prefix);
    va_end(vl2);

    ALOG(ffplv, FS_LOG_TAG, "%s", line);
}

int ijkav_register_all(void);

int jik_log_callback_is_set = 0;

static const char *ijk_version_info(void)
{
    return FSPLAYER_VERSION;
}

static void show_ffmpeg_lib_int_version(const char *module, unsigned version)
{
#define FFP_VERSION_MODULE_NAME_LENGTH 13
    av_log(NULL, AV_LOG_DEBUG, "%-*s: %u.%u.%u\n",
           FFP_VERSION_MODULE_NAME_LENGTH, module,
           (unsigned int)FSVERSION_GET_MAJOR(version),
           (unsigned int)FSVERSION_GET_MINOR(version),
           (unsigned int)FSVERSION_GET_MICRO(version));
#undef FFP_VERSION_MODULE_NAME_LENGTH
}

void ffp_global_init(void)
{
    if (g_ffmpeg_global_inited)
        return;
#if CONFIG_AVDEVICE
    avdevice_register_all();
#endif
    
    if (!jik_log_callback_is_set) {
        av_log_set_callback(ffp_log_callback_brief);
    }
    
    av_log(NULL, AV_LOG_INFO, "fsplayer:%s\n",  ijk_version_info());
    av_log(NULL, AV_LOG_INFO, "FFmpeg:%s\n",    av_version_info());
    av_log_set_flags(AV_LOG_SKIP_REPEATED);
    
    show_ffmpeg_lib_int_version("libavutil",    avutil_version());
    show_ffmpeg_lib_int_version("libavcodec",   avcodec_version());
    show_ffmpeg_lib_int_version("libavformat",  avformat_version());
    show_ffmpeg_lib_int_version("libswscale",   swscale_version());
    show_ffmpeg_lib_int_version("libswresample",swresample_version());
    
    ijkav_register_all();

    avformat_network_init();

    g_ffmpeg_global_inited = true;
}

void ffp_global_uninit(void)
{
    if (!g_ffmpeg_global_inited)
        return;

    avformat_network_deinit();

    g_ffmpeg_global_inited = false;
}

void ffp_global_set_log_report(int use_report)
{
    jik_log_callback_is_set = 1;
    if (use_report) {
        av_log_set_callback(ffp_log_callback_report);
    } else {
        av_log_set_callback(ffp_log_callback_brief);
    }
}

int ffp_global_get_log_level(void)
{
    int avlv = av_log_get_level();
    return log_level_av_to_ijk(avlv);
}

void ffp_global_set_log_level(int log_level)
{
    int av_level = log_level_ijk_to_av(log_level);
    av_log_set_level(av_level);
}

static ijk_inject_callback s_inject_callback;
int ffp_inject_callback(void *opaque, int type, void *data, size_t data_size)
{
    if (s_inject_callback)
        return s_inject_callback(opaque, type, data, data_size);
    return 0;
}

void ffp_global_set_inject_callback(ijk_inject_callback cb)
{
    s_inject_callback = cb;
}


float ffp_get_property_float(FFPlayer *ffp, int id, float default_value)
{
    switch (id) {
        case FFP_PROP_FLOAT_VIDEO_DECODE_FRAMES_PER_SECOND:
            return ffp ? ffp->stat.vdps : default_value;
        case FFP_PROP_FLOAT_VIDEO_OUTPUT_FRAMES_PER_SECOND:
            return ffp ? ffp->stat.vfps : default_value;
        case FFP_PROP_FLOAT_PLAYBACK_RATE:
            return ffp ? ffp->pf_playback_rate : default_value;
        case FFP_PROP_FLOAT_AVDELAY:
            return ffp ? ffp->stat.avdelay : default_value;
        case FFP_PROP_FLOAT_VMDIFF:
            return ffp ? ffp->stat.vmdiff : default_value;
        case FFP_PROP_FLOAT_PLAYBACK_VOLUME:
            return ffp ? ffp->pf_playback_volume : default_value;
        case FFP_PROP_FLOAT_DROP_FRAME_RATE:
            return ffp ? ffp->stat.drop_frame_rate : default_value;
        case FFP_PROP_FLOAT_VIDEO_X_ROTATE_DEGREES:
            return ffp ? ffp->x_rotate_degrees : default_value;
        case FFP_PROP_FLOAT_VIDEO_Y_ROTATE_DEGREES:
            return ffp ? ffp->y_rotate_degrees : default_value;
        case FFP_PROP_FLOAT_VIDEO_Z_ROTATE_DEGREES:
            return ffp ? ffp->z_rotate_degrees : default_value;
        default:
            return default_value;
    }
}

void ffp_set_property_float(FFPlayer *ffp, int id, float value)
{
    switch (id) {
        case FFP_PROP_FLOAT_PLAYBACK_RATE:
            ffp_set_playback_rate(ffp, value);
            break;
        case FFP_PROP_FLOAT_PLAYBACK_VOLUME:
            ffp_set_playback_volume(ffp, value);
            break;
        case FFP_PROP_FLOAT_VIDEO_X_ROTATE_DEGREES:
        case FFP_PROP_FLOAT_VIDEO_Y_ROTATE_DEGREES:
        case FFP_PROP_FLOAT_VIDEO_Z_ROTATE_DEGREES:
            if (ffp) {
                if (id == FFP_PROP_FLOAT_VIDEO_X_ROTATE_DEGREES) {
                    ffp->x_rotate_degrees = value;
                } else if (id == FFP_PROP_FLOAT_VIDEO_Y_ROTATE_DEGREES) {
                    ffp->y_rotate_degrees = value;
                } else {
                    ffp->z_rotate_degrees = value;
                }
#if defined(__ANDROID__)
                /* 渲染器持有三轴旋转，播放中改也能下一帧生效 */
                if (ffp->vout) {
                    SDL_VoutAndroid_SetRotateDegrees(ffp->vout,
                                                     ffp->x_rotate_degrees,
                                                     ffp->y_rotate_degrees,
                                                     ffp->z_rotate_degrees);
                }
#endif
            }
            break;
        default:
            return;
    }
}

int64_t ffp_get_property_int64(FFPlayer *ffp, int id, int64_t default_value)
{
    switch (id) {
        case FFP_PROP_INT64_SELECTED_VIDEO_STREAM:
            if (!ffp || !ffp->is)
                return default_value;
            return ffp->is->video_stream;
        case FFP_PROP_INT64_SELECTED_AUDIO_STREAM:
            if (!ffp || !ffp->is)
                return default_value;
            return ffp->is->audio_stream;
        case FFP_PROP_INT64_SELECTED_TIMEDTEXT_STREAM:
            if (!ffp || !ffp->is)
                return default_value;
            VideoState *is = ffp->is;
            int idx = ff_sub_get_current_stream(is->ffSub, NULL);
            if (idx >= 0) {
                return idx;
            } else {
                return default_value;
            }
        case FFP_PROP_INT64_VIDEO_DECODER:
            if (!ffp)
                return default_value;
            if (ffp->node_vdec) {
                return ffp->node_vdec->vdec_type;
            } else {
                return default_value;
            }
        case FFP_PROP_INT64_AUDIO_DECODER:
            return FFP_PROPV_DECODER_AVCODEC;
        case FFP_PROP_INT64_VIDEO_RENDERER:
#if defined(__ANDROID__)
            return SDL_VoutAndroid_GetRendererType(ffp->vout);
#else
            return default_value;
#endif
        case FFP_PROP_INT64_VIDEO_SCALING_MODE:
            if (!ffp)
                return default_value;
            return ffp->video_scaling_mode;

        case FFP_PROP_INT64_VIDEO_CACHED_DURATION:
            if (!ffp)
                return default_value;
            return ffp->stat.video_cache.duration;
        case FFP_PROP_INT64_AUDIO_CACHED_DURATION:
            if (!ffp)
                return default_value;
            return ffp->stat.audio_cache.duration;
        case FFP_PROP_INT64_VIDEO_CACHED_BYTES:
            if (!ffp)
                return default_value;
            return ffp->stat.video_cache.bytes;
        case FFP_PROP_INT64_AUDIO_CACHED_BYTES:
            if (!ffp)
                return default_value;
            return ffp->stat.audio_cache.bytes;
        case FFP_PROP_INT64_VIDEO_CACHED_PACKETS:
            if (!ffp)
                return default_value;
            return ffp->stat.video_cache.packets;
        case FFP_PROP_INT64_AUDIO_CACHED_PACKETS:
            if (!ffp)
                return default_value;
            return ffp->stat.audio_cache.packets;
        case FFP_PROP_INT64_VIDEO_SAR_NUM:
            if (!ffp)
                return default_value;
            return ffp->stat.sar_num;
        case FFP_PROP_INT64_VIDEO_SAR_DEN:
            if (!ffp)
                return default_value;
            return ffp->stat.sar_den;
        case FFP_PROP_INT64_BIT_RATE:
            return ffp ? ffp->stat.bit_rate : default_value;
        case FFP_PROP_INT64_TCP_SPEED:
            return ffp ? SDL_SpeedSampler2GetSpeed(&ffp->stat.tcp_read_sampler) : default_value;
        case FFP_PROP_INT64_ASYNC_STATISTIC_BUF_BACKWARDS:
            if (!ffp)
                return default_value;
            return ffp->stat.buf_backwards;
        case FFP_PROP_INT64_ASYNC_STATISTIC_BUF_FORWARDS:
            if (!ffp)
                return default_value;
            return ffp->stat.buf_forwards;
        case FFP_PROP_INT64_ASYNC_STATISTIC_BUF_CAPACITY:
            if (!ffp)
                return default_value;
            return ffp->stat.buf_capacity;
        case FFP_PROP_INT64_LATEST_SEEK_LOAD_DURATION:
            return ffp ? ffp->stat.latest_seek_load_duration : default_value;
        case FFP_PROP_INT64_TRAFFIC_STATISTIC_BYTE_COUNT:
            return ffp ? ffp->stat.byte_count : default_value;
        case FFP_PROP_INT64_CACHE_STATISTIC_PHYSICAL_POS:
            if (!ffp)
                return default_value;
            return ffp->stat.cache_physical_pos;
       case FFP_PROP_INT64_CACHE_STATISTIC_FILE_FORWARDS:
            if (!ffp)
                return default_value;
            return ffp->stat.cache_file_forwards;
       case FFP_PROP_INT64_CACHE_STATISTIC_FILE_POS:
            if (!ffp)
                return default_value;
            return ffp->stat.cache_file_pos;
       case FFP_PROP_INT64_CACHE_STATISTIC_COUNT_BYTES:
            if (!ffp)
                return default_value;
            return ffp->stat.cache_count_bytes;
       case FFP_PROP_INT64_LOGICAL_FILE_SIZE:
            if (!ffp)
                return default_value;
            return ffp->stat.logical_file_size;
        case FFP_PROP_FLOAT_DROP_FRAME_COUNT:
            return ffp ? ffp->stat.drop_frame_count : default_value;
        case FFP_PROP_INT64_CHANNEL_CONFIG:
             if (!ffp)
                 return default_value;
             return ffp->channel_config;
        default:
            return default_value;
    }
}

void ffp_set_property_int64(FFPlayer *ffp, int id, int64_t value)
{
    switch (id) {
        // case FFP_PROP_INT64_SELECTED_VIDEO_STREAM:
        // case FFP_PROP_INT64_SELECTED_AUDIO_STREAM:
        case FFP_PROP_INT64_SHARE_CACHE_DATA:
            if (ffp) {
                if (value) {
                    ijkio_manager_will_share_cache_map(ffp->ijkio_manager_ctx);
                } else {
                    ijkio_manager_did_share_cache_map(ffp->ijkio_manager_ctx);
                }
            }
            break;
        case FFP_PROP_INT64_IMMEDIATE_RECONNECT:
            if (ffp) {
                ijkio_manager_immediate_reconnect(ffp->ijkio_manager_ctx);
            }
            break;
        case FFP_PROP_INT64_CHANNEL_CONFIG:
            if(ffp){
                ffp->channel_config = (int)value;
            }
            break;
        case FFP_PROP_INT64_VIDEO_SCALING_MODE:
            if (ffp) {
                ffp->video_scaling_mode = (int)value;
#if defined(__ANDROID__)
                /* 渲染器持有缩放模式，播放中改也能下一帧生效 */
                if (ffp->vout) {
                    SDL_VoutAndroid_SetScalingMode(ffp->vout, (int)value);
                }
#endif
            }
            break;
        default:
            break;
    }
}

IjkMediaMeta *ffp_get_meta_l(FFPlayer *ffp)
{
    if (!ffp)
        return NULL;

    return ffp->meta;
}

void ffp_set_audio_extra_delay(FFPlayer *ffp, const float delay)
{
    if (!ffp)
        return;
    VideoState *is = ffp->is;
    if (!is)
        return;
    ffp_set_clock_extral_delay(&is->audclk, delay);
}

float ffp_get_audio_extra_delay(FFPlayer *ffp)
{
    if (!ffp)
        return 0.0f;
    VideoState *is = ffp->is;
    if (!is)
        return 0.0f;
    return ffp_get_clock_extral_delay(&is->audclk);
}

void ffp_set_subtitle_extra_delay(FFPlayer *ffp, const float delay, int64_t * need_seek)
{
    if (!ffp || !ffp->is) {
        if (need_seek) {
            *need_seek = -1;
        }
        return;
    }
    SDL_LockMutex(ffp->is->play_mutex);
    VideoState *is = ffp->is;
    int64_t ms = ffp_get_current_position_l(ffp);
    int r = ff_sub_set_delay(is->ffSub, delay, ms/1000.0);
    SDL_UnlockMutex(ffp->is->play_mutex);
    if (need_seek) {
        *need_seek = -1;
    }
    if (r == 1) {
        if (need_seek) {
            *need_seek = ms > 500 ? ms - 500 : 0;
        }
    }
}

float ffp_get_subtitle_extra_delay(FFPlayer *ffp)
{
    if (!ffp)
        return 0.0f;
    VideoState *is = ffp->is;
    if (!is)
        return 0.0f;
    return ff_sub_get_delay(is->ffSub);
}

//add + active
int ffp_add_active_external_subtitle(FFPlayer *ffp, const char *file_name)
{
    if (!ffp || !ffp->is) {
        return 0;
    }
#if CONFIG_VIDEO_AVFILTER && 0
    //use subtitles filter
    char buffer[1024] = { 0 };
    int length = snprintf(buffer, sizeof(buffer), "subtitles=%s", file_name);
    if (length < 0 || length >= (int)sizeof(buffer)) {
        return -1;
    }
    ffp_reset_video_filter(ffp, av_strdup(buffer));
    return 1;
#endif
    
    if (ffp->subtitle_disable) {
        av_log(ffp, AV_LOG_ERROR, "subtitle is disabled,can't add stream: %s\n", file_name);
        return -1;
    }
    VideoState *is = ffp->is;
    
    int idx = -1;
    IjkMediaMeta *stream_meta = NULL;
    int r = ff_sub_add_ex_subtitle(is->ffSub, file_name, &stream_meta, &idx);
    if (r == 1) {
        //already exist,but also need reactive
        //succ,not send STREAM_CHANGED msg because would send after selected the new stream int vout thread.
        int ret = ff_sub_record_need_select_stream(is->ffSub, idx);
        if (ret == 1) {
            ffp_apply_subtitle_preference(ffp);
            if (is->paused) {
                is->force_refresh_sub_changed = 1;
            }
        }
        return 0;
    } else if (r == 0) {
        ijkmeta_lock(ffp->meta);
        ijkmeta_append_child_l(ffp->meta, stream_meta);
        ijkmeta_unlock(ffp->meta);
        //succ,not send STREAM_CHANGED msg because would send after selected the new stream int vout thread.
        int ret = ff_sub_record_need_select_stream(is->ffSub, idx);
        if (ret == 1) {
            ffp_apply_subtitle_preference(ffp);
            if (is->paused) {
                is->force_refresh_sub_changed = 1;
            }
        }
        return r;
    } else {
        //fail
    }
    return r;
}

//add only
int ffp_addOnly_external_subtitle(FFPlayer *ffp, const char *file_name)
{
    if (!ffp || !ffp->is) {
        return 0;
    }
    VideoState *is = ffp->is;
    IjkMediaMeta *stream_meta = NULL;
    int r = ff_sub_add_ex_subtitle(is->ffSub, file_name, &stream_meta, NULL);
    if (r == 0) {
        ijkmeta_lock(ffp->meta);
        ijkmeta_append_child_l(ffp->meta, stream_meta);
        ijkmeta_unlock(ffp->meta);
        ffp_notify_msg1(ffp, FFP_MSG_SELECTED_STREAM_CHANGED);
    }
    return r;
}

//add only
int ffp_addOnly_external_subtitles(FFPlayer *ffp, const char *file_names [], int count)
{
    if (!ffp || !ffp->is) {
        return 0;
    }
    VideoState *is = ffp->is;
    int ret = 0;
    for(int i = 0; i < count; i++) {
        const char *file = file_names[i];
        if (file) {
            IjkMediaMeta *stream_meta = NULL;
            if (ff_sub_add_ex_subtitle(is->ffSub, file, &stream_meta, NULL) == 0) {
                ijkmeta_lock(ffp->meta);
                ijkmeta_append_child_l(ffp->meta, stream_meta);
                ijkmeta_unlock(ffp->meta);
                ret ++;
            }
        } else {
            break;
        }
    }
    if (ret > 0) {
        ffp_notify_msg1(ffp, FFP_MSG_SELECTED_STREAM_CHANGED);
    }
    return ret;
}

int ffp_get_frame_cache_remaining(FFPlayer *ffp, int type)
{
    if (!ffp || !ffp->is) {
        return 0;
    }
    if (type == 1) {
        return frame_queue_nb_remaining(&ffp->is->sampq);
    } else if (type == 2) {
        return frame_queue_nb_remaining(&ffp->is->pictq);
    } else if (type == 3) {
        return ff_sub_frame_cache_remaining(ffp->is->ffSub);
    }
    return 0;
}

void ffp_set_deinterlace(FFPlayer *ffp, int deinterlace)
{
    if (!ffp)
        return;

    av_log(ffp, AV_LOG_DEBUG, "ffp_set_deinterlace: %d\n", deinterlace);
    ffp->deinterlace = deinterlace;
    ffp_set_option_int(ffp, FFP_OPT_CATEGORY_PLAYER, "deinterlace", deinterlace);

#if CONFIG_VIDEO_AVFILTER
    if (ffp->vf_mutex) {
        SDL_LockMutex(ffp->vf_mutex);
        ffp->vf_changed = 1;
        SDL_UnlockMutex(ffp->vf_mutex);
    }
#endif
}

int ffp_get_deinterlace(FFPlayer *ffp)
{
    if (!ffp)
        return 0;
    return ffp->deinterlace;
}

void *ffp_set_inject_opaque(FFPlayer *ffp, void *opaque);

void ffp_set_audio_sample_observer(FFPlayer *ffp, ijk_audio_samples_callback cb)
{
    if (!ffp) {
        return;
    }
    ffp->audio_samples_callback = cb;
}

void ffp_set_enable_accurate_seek(FFPlayer *ffp, int open)
{
    if (!ffp || !ffp->is) {
        return;
    }
    SDL_LockMutex(ffp->is->accurate_seek_mutex);
    if (!ffp->is->video_accurate_seek_req && !ffp->is->audio_accurate_seek_req &&!ffp->is->seek_req) {
        ffp->enable_accurate_seek = open;
    }
    SDL_UnlockMutex(ffp->is->accurate_seek_mutex);
}

int ffp_apply_subtitle_preference(FFPlayer *ffp)
{
    if (!ffp || !ffp->is) {
        return 0;
    }
    return ff_update_sub_preference(ffp->is->ffSub, &ffp->sp);
}

void ffp_set_subtitle_preference(FFPlayer *ffp, FSSubtitlePreference* sp)
{
    if (!ffp || !sp) {
        return;
    }
    
    ffp->sp = *sp;
    int r = ffp_apply_subtitle_preference(ffp);
    //if subtitle preference changed and the player is paused,record need refresh vout
    if (r && ffp->is && ffp->is->paused) {
        ffp->is->force_refresh_sub_changed = 1;
    }
}

const char * ffp_get_iformat_extensions(FFPlayer *ffp)
{
    if (!ffp || !ffp->is) {
        return NULL;
    }
    VideoState *is = ffp->is;
    if (!is->ic || !is->ic->iformat) {
        return NULL;
    }
    const char *iname = is->ic->iformat->name;
    void *iter = NULL;
    const AVInputFormat *in_fmt;
    int i = 0;
    while ((in_fmt = av_demuxer_iterate(&iter))) {
        i++;
        if (!strcmp(in_fmt->name, iname)) {
            return in_fmt->extensions;
        }
    }
    return NULL;
}

int ffp_start_mux(FFPlayer *ffp, const char *file_name)
{
    if (!ffp || !file_name) {
        return -1;
    }
    
    VideoState *is = ffp->is;
    if (!is || !is->ic || !ffp->prepared || is->paused || is->abort_request) {
        return -2;
    }
    
    if (ffp->movie_mixing) {
        return -3;
    }

    int ret = ff_create_muxer(&ffp->movie_muxer, file_name, is->ic, is->audio_stream, is->video_stream);
    if (ret) {
        return ret;
    }
    ret = ff_start_muxer(ffp->movie_muxer);
    if (!ret) {
        ffp->movie_mixing = 1;
    } else {
        ffp_stop_mux(ffp);
    }
    return ret;
}

int ffp_stop_mux(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    if (!is) {
        return -1;
    }
    ffp->movie_mixing = 0;
    ff_stop_muxer(ffp->movie_muxer);
    return ff_destroy_muxer(&ffp->movie_muxer);
}

int ffp_start_recorder(FFPlayer *ffp, const char *file_name)
{
    if (!ffp || !file_name) {
        return -1;
    }
    
    VideoState *is = ffp->is;
    if (!is || !is->ic || !ffp->prepared || is->paused || is->abort_request) {
        return -2;
    }
    
    if (ffp->movie_recording) {
        return -3;
    }

    int ret = ff_create_recorder(&ffp->movie_recorder, file_name, is->ic);
    if (ret) {
        return ret;
    }
    ret = ff_start_recorder(ffp->movie_recorder);
    if (!ret) {
        ffp->movie_recording = 1;
    } else {
        ffp_stop_recorder(ffp);
    }
    return ret;
}

int ffp_stop_recorder(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    if (!is) {
        return -1;
    }
    ffp->movie_recording = 0;
    ff_stop_recorder(ffp->movie_recorder);
    return ff_destroy_recorder(&ffp->movie_recorder);
}

void ffp_refresh_picture(FFPlayer *ffp)
{
    if (!ffp) {
        return;
    }
    
    VideoState *is = ffp->is;
    if (!is) {
        return;
    }
    
    is->force_refresh_pic = is->paused;
}
