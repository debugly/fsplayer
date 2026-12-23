/*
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

/**
 * @file
 * simple media player based on the FFmpeg libraries
 */

#include "config.h"
#include <math.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <unistd.h>

#include "libavutil/avstring.h"
#include "libavutil/mathematics.h"
#include "libavutil/mem.h"
#include "libavutil/pixdesc.h"
#include "libavutil/dict.h"
#include "libavutil/samplefmt.h"
#include "libavutil/time.h"
#include "libavutil/bprint.h"
#include "libavutil/buffer.h"
#include "libavformat/avformat.h"
#if CONFIG_AVDEVICE
#include "libavdevice/avdevice.h"
#endif
#include "libswscale/swscale.h"
#include "libavutil/opt.h"
#include "libswresample/swresample.h"
#include "ff_version.h"
#if CONFIG_AUDIO_AVFILTER || CONFIG_VIDEO_AVFILTER
# include "libavcodec/avcodec.h"
# include "libavfilter/avfilter.h"
# include "libavfilter/buffersink.h"
# include "libavfilter/buffersrc.h"
#endif

#include "ijksdl/ijksdl_log.h"
#include "ijkavformat/ijkavformat.h"
#include "libavutil/display.h"
#include "ff_fferror.h"
#include "ff_ffpipeline.h"
#include "ff_ffpipenode.h"
#include "ff_ffplay_debug.h"
#include "ijkmeta.h"
#include "ijkversion.h"
#include "ijkplayer.h"
#include "ff_frame_queue.h"
#include "ff_packet_list.h"
#include "ff_subtitle.h"
#include "ijksdl/ijksdl_gpu.h"
#include <stdatomic.h>
#if defined(__ANDROID__)
#include "ijksoundtouch/ijksoundtouch_wrap.h"
#include "ijksdl/android/ijksdl_vout_android_vulkan.h"
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#ifndef AV_CODEC_FLAG2_FAST
#define AV_CODEC_FLAG2_FAST CODEC_FLAG2_FAST
#endif

#ifndef AV_CODEC_CAP_DR1
#define AV_CODEC_CAP_DR1 CODEC_CAP_DR1
#endif

// FIXME: 9 work around NDKr8e or gcc4.7 bug
// isnan() may not recognize some double NAN, so we test both double and float
#if defined(__ANDROID__)
#ifdef isnan
#undef isnan
#endif
#define isnan(x) __builtin_isnan((double)(x))
#endif

#if defined(__ANDROID__)
#define printf(...) ALOGD(__VA_ARGS__)
#endif

#define FFP_IO_STAT_STEP (50 * 1024)

#define FFP_BUF_MSG_PERIOD (3)

// static const AVOption ffp_context_options[] = ...
#include "ff_ffplay_options.h"
#include "ff_muxer.h"
#include "ff_recorder.h"

#define FSVERSION_GET_MAJOR(x)     ((x >> 16) & 0xFF)
#define FSVERSION_GET_MINOR(x)     ((x >>  8) & 0xFF)
#define FSVERSION_GET_MICRO(x)     ((x      ) & 0xFF)


//-1: no change. 0:close current. 1:opened new
int ffp_apply_subtitle_stream_change(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    int update_stream;
    int pre_stream;
    int r = ff_sub_update_stream_if_need(is->ffSub, &update_stream, &pre_stream);
    if (r > 0) {
        ijkmeta_lock(ffp->meta);
        ijkmeta_set_int64_l(ffp->meta, FSM_KEY_TIMEDTEXT_STREAM, update_stream);
        ijkmeta_unlock(ffp->meta);
        ffp_notify_msg1(ffp, FFP_MSG_SELECTED_STREAM_CHANGED);
        
        int type = ff_sub_current_stream_type(is->ffSub);
        if (type == 2) {
            //seek the extra subtitle
            float sec = ffp_get_current_position_l(ffp) / 1000 - 1;
            float delay = ff_sub_get_delay(is->ffSub);
            //when exchang stream force seek stream instead of ff_sub_set_delay
            ff_sub_seek_to(is->ffSub, delay, sec);
        }
    } else if (r == 0) {
        ijkmeta_lock(ffp->meta);
        ijkmeta_set_int64_l(ffp->meta, FSM_KEY_TIMEDTEXT_STREAM, -1);
        ijkmeta_unlock(ffp->meta);
        ffp_notify_msg1(ffp, FFP_MSG_SELECTED_STREAM_CHANGED);
    } else if (r < -1) {
        //when closed pre stream,need send stream changed msg.
        if (pre_stream >= 0) {
            ijkmeta_lock(ffp->meta);
            ijkmeta_set_int64_l(ffp->meta, FSM_KEY_TIMEDTEXT_STREAM, -1);
            ijkmeta_unlock(ffp->meta);
            ffp_notify_msg1(ffp, FFP_MSG_SELECTED_STREAM_CHANGED);
        }
        //send selecting new stream failed msg.
        ffp_notify_msg4(ffp, FFP_MSG_SELECTING_STREAM_FAILED, update_stream, pre_stream, &r, sizeof(r));
    }
    return r;
}

static void stream_toggle_pause_l(FFPlayer *ffp, int pause_on)
{
    VideoState *is = ffp->is;
    if (is->paused && !pause_on) {
        is->frame_timer += av_gettime_relative() / 1000000.0 - is->vidclk.last_updated;

        ffp_set_clock(&is->vidclk, ffp_get_clock(&is->vidclk), is->vidclk.clock_serial);
        ffp_set_clock(&is->audclk, ffp_get_clock(&is->audclk), is->audclk.clock_serial);
    } else {
    }
    ffp_set_clock(&is->extclk, ffp_get_clock(&is->extclk), is->extclk.clock_serial);
    if (is->step && (is->pause_req || is->buffering_on)) {
        is->paused = is->vidclk.paused = is->extclk.paused = pause_on;
    } else {
        is->paused = is->audclk.paused = is->vidclk.paused = is->extclk.paused = pause_on;
        SDL_AoutPauseAudio(ffp->aout, pause_on);
    }
}

void ffp_stream_update_pause_l(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    if (!is->step && (is->pause_req || is->buffering_on)) {
        stream_toggle_pause_l(ffp, 1);
    } else {
        stream_toggle_pause_l(ffp, 0);
    }
}

static void toggle_pause_l(FFPlayer *ffp, int pause_on)
{
    VideoState *is = ffp->is;
    //when using step mode ignore pause cmd,otherwize cause stream_toggle_pause_l(ffp, 0);
    if (is->step && pause_on) {
        return;
    }
    
    //pause->play and play->pause update clock;
    //we konw the get_clock return pts after pause.
    //during the period from last update clock to the current pause event, no one has updated the clock (pts),so after pause get_positon is on average 50ms slow(my test movie,audio pts update every 100ms)
    if ((is->pause_req && !pause_on) || (!is->pause_req && pause_on)) {
        ffp_set_clock(&is->vidclk, ffp_get_clock(&is->vidclk), is->vidclk.clock_serial);
        ffp_set_clock(&is->audclk, ffp_get_clock(&is->audclk), is->audclk.clock_serial);
    }
    
    is->pause_req = pause_on;
    ffp->auto_resume = !pause_on;
    ffp_stream_update_pause_l(ffp);
    is->step = 0;
}

void ffp_toggle_pause(FFPlayer *ffp, int pause_on)
{
    SDL_LockMutex(ffp->is->play_mutex);
    toggle_pause_l(ffp, pause_on);
    SDL_UnlockMutex(ffp->is->play_mutex);
}

void ffp_step_to_next_frame_l(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    is->step = 1;
    /* if the stream is paused unpause it, then step */
    if (is->paused)
        stream_toggle_pause_l(ffp, 0);
}

void ffp_step_to_next_frame(FFPlayer *ffp)
{
    SDL_LockMutex(ffp->is->play_mutex);
    ffp_step_to_next_frame_l(ffp);
    SDL_UnlockMutex(ffp->is->play_mutex);
}

static void ffp_track_statistic_l(FFPlayer *ffp, AVStream *st, PacketQueue *q, FrameQueue *fq, FFTrackCacheStatistic *cache)
{
    assert(cache);

    if (q) {
        cache->bytes   = q->size;
        cache->packets = q->nb_packets;
    }

    if (q && st && st->time_base.den > 0 && st->time_base.num > 0) {
        cache->duration = q->duration * av_q2d(st->time_base) * 1000 + (fq ? fq->duration * 1000 : 0);
    }
}

void ffp_audio_statistic_l(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    
    ffp_track_statistic_l(ffp, is->audio_st, &is->audioq, &is->sampq, &ffp->stat.audio_cache);
}

void ffp_video_statistic_l(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    ffp_track_statistic_l(ffp, is->video_st, &is->videoq, &is->pictq, &ffp->stat.video_cache);
}

static void update_playable_duration(FFPlayer *ffp)
{
    if (!ffp) {
        return;
    }
    VideoState *is           = ffp->is;
    if (!is) {
        return;
    }
    int     cached_duration_in_ms = -1;
    int64_t audio_cached_duration = -1;
    int64_t video_cached_duration = -1;
    
    if (is->audio_st) {
        audio_cached_duration = ffp->stat.audio_cache.duration;
    }
    
    if (is->video_st) {
        video_cached_duration = ffp->stat.video_cache.duration;
    }
    
    if (video_cached_duration > 0 && audio_cached_duration > 0) {
        cached_duration_in_ms = (int)FSMIN(video_cached_duration, audio_cached_duration);
    } else if (video_cached_duration > 0) {
        cached_duration_in_ms = (int)video_cached_duration;
    } else if (audio_cached_duration > 0) {
        cached_duration_in_ms = (int)audio_cached_duration;
    }
    
    if (cached_duration_in_ms >= 0) {
        int64_t buf_time_position = ffp_get_current_position_l(ffp) + cached_duration_in_ms;
        if (ffp->playable_duration_ms != buf_time_position) {
            ffp->playable_duration_ms = buf_time_position;
        }
    }
}

void ffp_statistic_l(FFPlayer *ffp)
{
    ffp_audio_statistic_l(ffp);
    ffp_video_statistic_l(ffp);
    //when paused player,need update playable statistics after seek
    update_playable_duration(ffp);
}

static const char *ffp_context_to_name(void *ptr)
{
    return "FFPlayer";
}

static void *ffp_context_child_next(void *obj, void *prev)
{
    return NULL;
}

//static const AVClass *ffp_context_child_class_next(const AVClass *prev)
//{
//    return NULL;
//}

const AVClass ffp_context_class = {
    .class_name       = "FFPlayer",
    .item_name        = ffp_context_to_name,
    .option           = ffp_context_options,
    .version          = LIBAVUTIL_VERSION_INT,
    .child_next       = ffp_context_child_next,
//    .child_class_next = ffp_context_child_class_next,
};

FFPlayer *ffp_create(void)
{
    FFPlayer* ffp = (FFPlayer*) av_mallocz(sizeof(FFPlayer));
    if (!ffp)
        return NULL;

    msg_queue_init(&ffp->msg_queue);
    ffp_reset_internal(ffp);
#if CONFIG_AUDIO_AVFILTER
    ffp->af_mutex = SDL_CreateMutex();
#endif
#if CONFIG_VIDEO_AVFILTER
    ffp->vf_mutex = SDL_CreateMutex();
#endif
    ffp->av_class = &ffp_context_class;
    ffp->meta = ijkmeta_create();

    av_opt_set_defaults(ffp);

    ffp->audio_samples_callback = NULL;
    return ffp;
}

/*
 * ffp_destroy 重入守卫（不改动 FFPlayer 结构体，避免 ABI/布局风险）。
 * 切换视频时 Java 侧 release() 与渲染线程/msg_loop 的收尾可能并发走到
 * ffp_destroy，第二次就是 use-after-free（stream_close 里 SDL_WaitThread
 * 访问已释放的 is；更早的表现是 heap 被写坏，av_mallocz 返回 0x200000000
 * 这种整数当指针用）。
 */
static pthread_mutex_t g_ffp_destroy_mutex = PTHREAD_MUTEX_INITIALIZER;
static void *g_ffp_destroying = NULL;

void ffp_destroy(FFPlayer *ffp)
{
    if (!ffp)
        return;

    pthread_mutex_lock(&g_ffp_destroy_mutex);
    if (g_ffp_destroying == ffp) {
        /* 已有另一个线程在销毁同一个 ffp，直接返回，不要碰任何字段 */
        pthread_mutex_unlock(&g_ffp_destroy_mutex);
        return;
    }
    g_ffp_destroying = ffp;
    pthread_mutex_unlock(&g_ffp_destroy_mutex);

    if (ffp->is) {
        av_log(NULL, AV_LOG_WARNING, "ffp_destroy_ffplayer: force ffp_stream_close()");
        ffp_stream_close(ffp);
        ffp->is = NULL;
    }

    SDL_VoutFreeP(&ffp->vout);
    SDL_AoutFreeP(&ffp->aout);
    SDL_GPUFreeP(&ffp->gpu);
    ffpipenode_free_p(&ffp->node_vdec);
    ffpipeline_free_p(&ffp->pipeline);
    ijkmeta_destroy_p(&ffp->meta);

    ffp_reset_internal(ffp);

    msg_queue_destroy(&ffp->msg_queue);

    av_free(ffp);

    /*
     * 必须在 av_free 之后再清标志：并发进来的第二个 ffp_destroy 就是靠这个标志
     * 才没去读已释放的 ffp。若在 free 前清，另一个线程会误以为没人销毁而继续跑。
     */
    pthread_mutex_lock(&g_ffp_destroy_mutex);
    g_ffp_destroying = NULL;
    pthread_mutex_unlock(&g_ffp_destroy_mutex);
}

void ffp_destroy_p(FFPlayer **pffp)
{
    if (!pffp)
        return;

    ffp_destroy(*pffp);
    *pffp = NULL;
}

static AVDictionary **ffp_get_opt_dict(FFPlayer *ffp, int opt_category)
{
    assert(ffp);

    switch (opt_category) {
        case FFP_OPT_CATEGORY_FORMAT:   return &ffp->format_opts;
        case FFP_OPT_CATEGORY_CODEC:    return &ffp->codec_opts;
        case FFP_OPT_CATEGORY_SWS:      return &ffp->sws_dict;
        case FFP_OPT_CATEGORY_PLAYER:   return &ffp->player_opts;
        case FFP_OPT_CATEGORY_SWR:      return &ffp->swr_opts;
        default:
            av_log(ffp, AV_LOG_ERROR, "unknown option category %d\n", opt_category);
            return NULL;
    }
}

static int app_func_event(AVApplicationContext *h, int message ,void *data, size_t size)
{
    if (!h || !h->opaque || !data)
        return 0;

    FFPlayer *ffp = (FFPlayer *)h->opaque;
    if (!ffp->inject_opaque)
        return 0;
    if (message == AVAPP_EVENT_IO_TRAFFIC && sizeof(AVAppIOTraffic) == size) {
        AVAppIOTraffic *event = (AVAppIOTraffic *)(intptr_t)data;
        if (event->bytes > 0) {
            ffp->stat.byte_count += event->bytes;
            SDL_SpeedSampler2Add(&ffp->stat.tcp_read_sampler, event->bytes);
        }
    } else if (message == AVAPP_EVENT_ASYNC_STATISTIC && sizeof(AVAppAsyncStatistic) == size) {
        AVAppAsyncStatistic *statistic =  (AVAppAsyncStatistic *) (intptr_t)data;
        ffp->stat.buf_backwards = statistic->buf_backwards;
        ffp->stat.buf_forwards = statistic->buf_forwards;
        ffp->stat.buf_capacity = statistic->buf_capacity;
    }
    return ffp_inject_callback(ffp->inject_opaque, message , data, size);
}

static int ijkio_app_func_event(IjkIOApplicationContext *h, int message ,void *data, size_t size)
{
    if (!h || !h->opaque || !data)
        return 0;

    FFPlayer *ffp = (FFPlayer *)h->opaque;
    if (!ffp->ijkio_inject_opaque)
        return 0;

    if (message == FSIOAPP_EVENT_CACHE_STATISTIC && sizeof(IjkIOAppCacheStatistic) == size) {
        IjkIOAppCacheStatistic *statistic =  (IjkIOAppCacheStatistic *) (intptr_t)data;
        ffp->stat.cache_physical_pos      = statistic->cache_physical_pos;
        ffp->stat.cache_file_forwards     = statistic->cache_file_forwards;
        ffp->stat.cache_file_pos          = statistic->cache_file_pos;
        ffp->stat.cache_count_bytes       = statistic->cache_count_bytes;
        ffp->stat.logical_file_size       = statistic->logical_file_size;
        return ffp_inject_callback(ffp->inject_opaque, message , data, size);
    }
    return 0;
}

void *ffp_set_ijkio_inject_opaque(FFPlayer *ffp, void *opaque)
{
    if (!ffp)
        return NULL;
    void *prev_weak_thiz = ffp->ijkio_inject_opaque;
    ffp->ijkio_inject_opaque = opaque;

    ijkio_manager_destroyp(&ffp->ijkio_manager_ctx);
    ijkio_manager_create(&ffp->ijkio_manager_ctx, ffp);
    ijkio_manager_set_callback(ffp->ijkio_manager_ctx, ijkio_app_func_event);
    ffp_set_option_int(ffp, FFP_OPT_CATEGORY_FORMAT, "ijkiomanager", (int64_t)(intptr_t)ffp->ijkio_manager_ctx);

    return prev_weak_thiz;
}

void *ffp_set_inject_opaque(FFPlayer *ffp, void *opaque)
{
    if (!ffp)
        return NULL;
    void *prev_weak_thiz = ffp->inject_opaque;
    ffp->inject_opaque = opaque;
    av_application_closep(&ffp->app_ctx);
    av_application_open(&ffp->app_ctx, ffp);
    ffp_set_option_intptr(ffp, FFP_OPT_CATEGORY_FORMAT, "ijkapplication", (intptr_t)ffp->app_ctx);
    //can't use int, av_dict_strtoptr is NULL in libavformat/http.c
    //ffp_set_option_int(ffp, FFP_OPT_CATEGORY_FORMAT, "ijkapplication", (int64_t)(intptr_t)ffp->app_ctx);
    ffp->app_ctx->func_on_app_event = app_func_event;
    return prev_weak_thiz;
}

void ffp_set_option(FFPlayer *ffp, int opt_category, const char *name, const char *value)
{
    if (!ffp)
        return;

    AVDictionary **dict = ffp_get_opt_dict(ffp, opt_category);
    av_dict_set(dict, name, value, 0);
}

void ffp_set_option_int(FFPlayer *ffp, int opt_category, const char *name, int64_t value)
{
    if (!ffp)
        return;

    AVDictionary **dict = ffp_get_opt_dict(ffp, opt_category);
    av_dict_set_int(dict, name, value, 0);
}

void ffp_set_option_intptr(FFPlayer *ffp, int opt_category, const char *name, uintptr_t value)
{
    if (!ffp)
        return;

    AVDictionary **dict = ffp_get_opt_dict(ffp, opt_category);
    av_dict_set_intptr(dict, name, value, 0);
}

#if CONFIG_VIDEO_AVFILTER
void ffp_reset_video_filter(FFPlayer *ffp, const char *filter) {
    SDL_LockMutex(ffp->vf_mutex);
    av_freep(&ffp->vfilters);
    if (filter) {
        ffp->vfilters = av_strdup(filter);
    }
    ffp->vf_changed = 1;
    SDL_UnlockMutex(ffp->vf_mutex);
}
#endif

int ffp_prepare_async_l(FFPlayer *ffp, const char *file_name)
{
    assert(ffp);
    assert(!ffp->is);
    assert(file_name);

    if (av_stristart(file_name, "rtmp", NULL) ||
        av_stristart(file_name, "rtsp", NULL)) {
        // There is total different meaning for 'timeout' option in rtmp
        av_log(ffp, AV_LOG_WARNING, "remove 'timeout' option for rtmp.\n");
        av_dict_set(&ffp->format_opts, "timeout", NULL, 0);
    }

    av_log(NULL, AV_LOG_INFO, "===== options =====\n");
    show_dict_pretty(ffp, "player-opts", ffp->player_opts);
    show_dict_pretty(ffp, "format-opts", ffp->format_opts);
    show_dict_pretty(ffp, "codec-opts ", ffp->codec_opts);
    show_dict_pretty(ffp, "sws-opts   ", ffp->sws_dict);
    show_dict_pretty(ffp, "swr-opts   ", ffp->swr_opts);
    av_log(NULL, AV_LOG_INFO, "===================\n");

#if defined(__ANDROID__)
    int option_result = av_opt_set_dict(ffp, &ffp->player_opts);
    if (option_result < 0)
        return option_result;
    if (SDL_VoutAndroid_PrepareRenderer(ffp->vout, ffp->video_renderer) < 0)
        return AVERROR(EINVAL);
    ffp->gpu = SDL_VoutAndroid_GetGPU(ffp->vout);
    if (!ffp->gpu) {
        ffp->subtitle_mix = 0;
        ALOGW("video renderer has no subtitle GPU context\n");
    }
#else
    av_opt_set_dict(ffp, &ffp->player_opts);
#endif
    if (!ffp->aout) {
        ffp->aout = ffpipeline_open_audio_output(ffp->pipeline, ffp);
        if (!ffp->aout)
            return -1;
    }
    
    ffp->vout->cvpixelbufferpool = ffp->cvpixelbufferpool;
    ffp->vout->overlay_format    = ffp->overlay_format;
#if CONFIG_VIDEO_AVFILTER
    ffp_reset_video_filter(ffp, ffp->vfilter0);
    if (ffp->deinterlace > 0) {
        ffp->vf_changed = 1;
    }
#endif

    VideoState *is = ffp_stream_open(ffp, file_name, NULL);
    if (!is) {
        av_log(NULL, AV_LOG_WARNING, "ffp_prepare_async_l: stream_open failed OOM");
        return EIJK_OUT_OF_MEMORY;
    }

    ffp->is = is;
    ffp->input_filename = av_strdup(file_name);
    return 0;
}

int ffp_start_from_l(FFPlayer *ffp, long msec)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is)
        return EIJK_NULL_IS_PTR;

    ffp->auto_resume = 1;
    ffp_toggle_buffering(ffp, 1);
    ffp_seek_to_l(ffp, msec);
    return 0;
}

int ffp_start_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is)
        return EIJK_NULL_IS_PTR;

    ffp_toggle_pause(ffp, 0);
    return 0;
}

int ffp_pause_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is)
        return EIJK_NULL_IS_PTR;

    ffp_toggle_pause(ffp, 1);
    return 0;
}

int ffp_is_paused_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is)
        return 1;

    return is->paused;
}

int ffp_stop_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (is) {
        is->abort_request = 1;
        ffp_toggle_pause(ffp, 1);
    }

    msg_queue_abort(&ffp->msg_queue);
    if (ffp->enable_accurate_seek && is && is->accurate_seek_mutex
        && is->audio_accurate_seek_cond && is->video_accurate_seek_cond) {
        SDL_LockMutex(is->accurate_seek_mutex);
        is->audio_accurate_seek_req = 0;
        is->video_accurate_seek_req = 0;
        SDL_CondSignal(is->audio_accurate_seek_cond);
        SDL_CondSignal(is->video_accurate_seek_cond);
        SDL_UnlockMutex(is->accurate_seek_mutex);
    }
    return 0;
}

int ffp_wait_stop_l(FFPlayer *ffp)
{
    assert(ffp);

    if (ffp->is) {
        ffp_stop_l(ffp);
        ffp_stream_close(ffp);
        ffp->is = NULL;
    }
    return 0;
}

int ffp_seek_to_l(FFPlayer *ffp, long msec)
{
    assert(ffp);
    VideoState *is = ffp->is;
    int64_t start_time = 0;
    int64_t seek_pos = milliseconds_to_fftime(msec);
    int64_t duration = milliseconds_to_fftime(ffp_get_duration_l(ffp));

    if (!is)
        return EIJK_NULL_IS_PTR;

    if (duration > 0 && seek_pos >= duration && ffp->enable_accurate_seek) {
        ffp_toggle_pause(ffp, 1);
        ffp_notify_msg1(ffp, FFP_MSG_COMPLETED);
        return 0;
    }

    start_time = is->ic->start_time;
    if (start_time > 0 && start_time != AV_NOPTS_VALUE)
        seek_pos += start_time;

    // FIXME: 9 seek by bytes
    // FIXME: 9 seek out of range
    // FIXME: 9 seekable
    
    if (ffp_stream_seek(is, seek_pos, 0, 0) == 0) {
        av_log(ffp, AV_LOG_DEBUG, "stream_seek %"PRId64"(%d) + %"PRId64", \n", seek_pos, (int)msec, start_time);
    } else {
        av_log(ffp, AV_LOG_INFO, "ignore stream_seek %"PRId64"(%d) + %"PRId64", \n", seek_pos, (int)msec, start_time);
        return EIJK_FAILED;
    }
    return 0;
}

long ffp_get_current_position_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is || !is->ic)
        return 0;

    int64_t start_time = is->ic->start_time;
    int64_t start_diff = 0;
    if (start_time > 0 && start_time != AV_NOPTS_VALUE)
        start_diff = fftime_to_milliseconds(start_time);

    int64_t pos = 0;
    double pos_clock = ffp_get_master_clock(is);
    /*
     #111 Fix B1: 音视频起止不对齐时，主时钟(音频)在某些区间不代表真实进度：
       - 音频已结束(end-early)：audclk 以墙钟空跑，不再是真实位置；
       - 音频尚未开始(start-late seek 到音频起始之前)：audclk 跳到音频首 pts，领先真实画面。
     这两种区间改用 vidclk 取进度，使进度条与画面一致。用「音频是否覆盖当前画面位置(vidclk)」区分：
     end-late seek 到音频独占区时音频仍覆盖画面(冻结的)末帧位置→保持 audclk，不受影响。正常对齐文件
     音频覆盖且未结束→保持 audclk，零回归。
     */
    if (is->audio_st && is->video_st && !isnan(pos_clock)) {
        double v = ffp_get_clock(&is->vidclk);
        if (!isnan(v)) {
            int audio_done = (is->auddec.finished == is->audioq.serial);
            int audio_covers_here = ffp_stream_covers_ts(is->audio_st, (int64_t)(v * AV_TIME_BASE));
            if (audio_done || !audio_covers_here)
                pos_clock = v;
        }
    }
    if (isnan(pos_clock)) {
        if (is->seek_buffering) {
            pos = fftime_to_milliseconds(is->seek_pos);
        } else {
            //when audio stream is over,use video clock position as current position
            pos_clock = ffp_get_clock(&is->vidclk);
            if (isnan(pos_clock)) {
                pos = fftime_to_milliseconds(is->seek_pos);
            } else {
                pos = pos_clock * 1000;
            }
        }
    } else {
        pos = pos_clock * 1000;
    }

    // If using REAL time and not ajusted, then return the real pos as calculated from the stream
    // the use case for this is primarily when using a custom non-seekable data source that starts
    // with a buffer that is NOT the start of the stream.  We want the get_current_position to
    // return the time in the stream, and not the player's internal clock.
    if (ffp->no_time_adjust) {
        return (long)pos;
    }

    if (pos < 0 || pos < start_diff)
        return 0;

    int64_t adjust_pos = pos - start_diff;
    return (long)adjust_pos;
}

long ffp_get_duration_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is || !is->ic)
        return 0;

    int64_t duration = fftime_to_milliseconds(is->ic->duration);
    if (duration < 0)
        return 0;

    return (long)duration;
}

long ffp_get_playable_duration_l(FFPlayer *ffp)
{
    assert(ffp);
    if (!ffp)
        return 0;
    //when read frame eof,the playable duration is close to but less than the total duration,cause the playable progress bar is never full.
    if (ffp->is && ffp->is->eof) {
        return ffp_get_duration_l(ffp);
    }
    return (long)ffp->playable_duration_ms;
}

void ffp_set_loop(FFPlayer *ffp, int loop)
{
    assert(ffp);
    if (!ffp)
        return;
    ffp->loop = loop;
}

int ffp_get_loop(FFPlayer *ffp)
{
    assert(ffp);
    if (!ffp)
        return 1;
    return ffp->loop;
}

static void ffp_toggle_buffering_l(FFPlayer *ffp, int buffering_on)
{
    if (!ffp->packet_buffering)
        return;

    VideoState *is = ffp->is;
    if (buffering_on && !is->buffering_on) {
        av_log(ffp, AV_LOG_DEBUG, "ffp_toggle_buffering_l: start\n");
        is->buffering_on = 1;
        ffp_stream_update_pause_l(ffp);
        if (is->seek_req) {
            is->seek_buffering = 1;
            ffp_notify_msg2(ffp, FFP_MSG_BUFFERING_START, 1);
        } else {
            ffp_notify_msg2(ffp, FFP_MSG_BUFFERING_START, 0);
        }
    } else if (!buffering_on && is->buffering_on){
        av_log(ffp, AV_LOG_DEBUG, "ffp_toggle_buffering_l: end\n");
        is->buffering_on = 0;
        ffp_stream_update_pause_l(ffp);
        
        if (is->seek_buffering) {
            is->seek_buffering = 0;
            ffp_notify_msg2(ffp, FFP_MSG_BUFFERING_END, 1);
        } else {
            ffp_notify_msg2(ffp, FFP_MSG_BUFFERING_END, 0);
        }
    }
}

void ffp_toggle_buffering(FFPlayer *ffp, int start_buffering)
{
    SDL_LockMutex(ffp->is->play_mutex);
    ffp_toggle_buffering_l(ffp, start_buffering);
    SDL_UnlockMutex(ffp->is->play_mutex);
}

void ffp_check_buffering_l(FFPlayer *ffp)
{
    VideoState *is            = ffp->is;
    int hwm_in_ms             = ffp->dcc.current_high_water_mark_in_ms; // use fast water mark for first loading
    int buf_size_percent      = -1;
    int buf_time_percent      = -1;
    int hwm_in_bytes          = ffp->dcc.high_water_mark_in_bytes;
    int need_start_buffering  = 0;
    int audio_time_base_valid = 0;
    int video_time_base_valid = 0;
    int64_t buf_time_position = -1;

    if(is->audio_st)
        audio_time_base_valid = is->audio_st->time_base.den > 0 && is->audio_st->time_base.num > 0;
    if(is->video_st)
        video_time_base_valid = is->video_st->time_base.den > 0 && is->video_st->time_base.num > 0;

    if (hwm_in_ms > 0) {
        int     cached_duration_in_ms = -1;
        int64_t audio_cached_duration = -1;
        int64_t video_cached_duration = -1;

        if (is->audio_st && audio_time_base_valid) {
            audio_cached_duration = ffp->stat.audio_cache.duration;
#ifdef FFP_SHOW_DEMUX_CACHE
            int audio_cached_percent = (int)av_rescale(audio_cached_duration, 1005, hwm_in_ms * 10);
            av_log(ffp, AV_LOG_DEBUG, "audio cache=%%%d milli:(%d/%d) bytes:(%d/%d) packet:(%d/%d)\n", audio_cached_percent,
                  (int)audio_cached_duration, hwm_in_ms,
                  is->audioq.size, hwm_in_bytes,
                  is->audioq.nb_packets, MIN_FRAMES);
#endif
        }

        if (is->video_st && video_time_base_valid) {
            video_cached_duration = ffp->stat.video_cache.duration;
#ifdef FFP_SHOW_DEMUX_CACHE
            int video_cached_percent = (int)av_rescale(video_cached_duration, 1005, hwm_in_ms * 10);
            av_log(ffp, AV_LOG_DEBUG, "video cache=%%%d milli:(%d/%d) bytes:(%d/%d) packet:(%d/%d)\n", video_cached_percent,
                  (int)video_cached_duration, hwm_in_ms,
                  is->videoq.size, hwm_in_bytes,
                  is->videoq.nb_packets, MIN_FRAMES);
#endif
        }

        if (video_cached_duration > 0 && audio_cached_duration > 0) {
            cached_duration_in_ms = (int)FSMIN(video_cached_duration, audio_cached_duration);
        } else if (video_cached_duration > 0) {
            cached_duration_in_ms = (int)video_cached_duration;
        } else if (audio_cached_duration > 0) {
            cached_duration_in_ms = (int)audio_cached_duration;
        }

        if (cached_duration_in_ms >= 0) {
            buf_time_position = ffp_get_current_position_l(ffp) + cached_duration_in_ms;
            ffp->playable_duration_ms = buf_time_position;

            buf_time_percent = (int)av_rescale(cached_duration_in_ms, 1005, hwm_in_ms * 10);
#ifdef FFP_SHOW_DEMUX_CACHE
            av_log(ffp, AV_LOG_DEBUG, "time cache=%%%d (%d/%d)\n", buf_time_percent, cached_duration_in_ms, hwm_in_ms);
#endif
#ifdef FFP_NOTIFY_BUF_TIME
            ffp_notify_msg3(ffp, FFP_MSG_BUFFERING_TIME_UPDATE, cached_duration_in_ms, hwm_in_ms);
#endif
        }
    }

    int cached_size = is->audioq.size + is->videoq.size;
    if (hwm_in_bytes > 0) {
        buf_size_percent = (int)av_rescale(cached_size, 1005, hwm_in_bytes * 10);
#ifdef FFP_SHOW_DEMUX_CACHE
        av_log(ffp, AV_LOG_DEBUG, "size cache=%%%d (%d/%d)\n", buf_size_percent, cached_size, hwm_in_bytes);
#endif
#ifdef FFP_NOTIFY_BUF_BYTES
        ffp_notify_msg3(ffp, FFP_MSG_BUFFERING_BYTES_UPDATE, cached_size, hwm_in_bytes);
#endif
    }

    int buf_percent = -1;
    if (buf_time_percent >= 0) {
        // alwas depend on cache duration if valid
        if (buf_time_percent >= 100)
            need_start_buffering = 1;
        buf_percent = buf_time_percent;
    } else {
        if (buf_size_percent >= 100)
            need_start_buffering = 1;
        buf_percent = buf_size_percent;
    }

    if (buf_time_percent >= 0 && buf_size_percent >= 0) {
        buf_percent = FFMIN(buf_time_percent, buf_size_percent);
    }
    if (buf_percent) {
#ifdef FFP_SHOW_BUF_POS
        av_log(ffp, AV_LOG_INFO, "buf pos=%"PRId64", %%%d\n", buf_time_position, buf_percent);
#endif
        ffp_notify_msg3(ffp, FFP_MSG_BUFFERING_UPDATE, (int)buf_time_position, buf_percent);
    }

    if (need_start_buffering) {
        if (hwm_in_ms < ffp->dcc.next_high_water_mark_in_ms) {
            hwm_in_ms = ffp->dcc.next_high_water_mark_in_ms;
        } else {
            hwm_in_ms *= 2;
        }

        if (hwm_in_ms > ffp->dcc.last_high_water_mark_in_ms)
            hwm_in_ms = ffp->dcc.last_high_water_mark_in_ms;

        ffp->dcc.current_high_water_mark_in_ms = hwm_in_ms;

        if (is->buffer_indicator_queue && is->buffer_indicator_queue->nb_packets > 0) {
            if (   (is->audioq.nb_packets >= MIN_MIN_FRAMES || is->audio_stream < 0 || is->audioq.abort_request)
                && (is->videoq.nb_packets >= MIN_MIN_FRAMES || is->video_stream < 0 || is->videoq.abort_request)) {
                ffp_toggle_buffering(ffp, 0);
            }
        }
    }
}

void ffp_set_playback_rate(FFPlayer *ffp, float rate)
{
    if (!ffp)
        return;

    av_log(ffp, AV_LOG_INFO, "Playback rate: %f\n", rate);
    ffp->pf_playback_rate = rate;
    ffp->pf_playback_rate_changed = 1;
}

void ffp_set_playback_volume(FFPlayer *ffp, float volume)
{
    if (!ffp)
        return;
    ffp->pf_playback_volume = volume;
    ffp->pf_playback_volume_changed = 1;
}

//return value :
//err: less than zero;
//changed: greater than zero;
//already ok: zero
static int ffp_set_internal_stream_selected(FFPlayer *ffp, int stream, int selected)
{
    VideoState        *is = ffp->is;
    AVFormatContext   *ic = NULL;
    AVCodecParameters *codecpar = NULL;
    if (!is)
        return -1;
    ic = is->ic;
    if (!ic)
        return -1;
    
    int type = ic->streams[stream]->codecpar->codec_type;
    int opened = 0,closed = 0;
    
    switch (type) {
        case AVMEDIA_TYPE_VIDEO:
        {
            if (selected && stream == is->video_stream) {
                av_log(ffp, AV_LOG_INFO, "video stream has already been selected: %d\n", stream);
                return 0;
            }
            if (is->video_stream >= 0) {
                av_log(ffp, AV_LOG_INFO, "will close video stream : %d\n", is->video_stream);
                ffp_stream_component_close(ffp, is->video_stream);
                closed = 1;
            }
            if (selected) {
                av_log(ffp, AV_LOG_INFO, "will open video stream : %d\n", stream);
                opened = ffp_stream_component_open(ffp, stream) == 0;
            }
        }
            break;
        case AVMEDIA_TYPE_AUDIO:
        {
            if (selected && stream == is->audio_stream) {
                av_log(ffp, AV_LOG_INFO, "auido stream has already been selected: %d\n", stream);
                return 0;
            }
            if (is->audio_stream >= 0) {
                av_log(ffp, AV_LOG_INFO, "will close audio stream : %d\n", is->audio_stream);
                ffp_stream_component_close(ffp, is->audio_stream);
                closed = 1;
            }
            if (selected) {
                av_log(ffp, AV_LOG_INFO, "will open audio stream : %d\n", stream);
                //keep play rate and volume.
                ffp->pf_playback_rate_changed = 1;
                ffp->pf_playback_volume_changed = 1;
                opened = ffp_stream_component_open(ffp, stream) == 0;
            }
        }
            break;
        case AVMEDIA_TYPE_SUBTITLE:
        {
            if (ffp->subtitle_disable) {
                av_log(ffp, AV_LOG_ERROR, "subtitle is disabled,can't selecte stream: %d\n", stream);
                return 0;
            }
            int current = ff_sub_get_current_stream(is->ffSub, NULL);
            if (selected && stream == current) {
                av_log(ffp, AV_LOG_INFO, "subtitle stream has already been selected: %d\n", stream);
                return 0;
            }
            
            if (current >= 0 && current < ic->nb_streams) {
                AVStream *st = ic->streams[current];
                st->discard = AVDISCARD_ALL;
            }
            
            if (selected) {
                //let av_read_frame not discard
                AVStream *st = ic->streams[stream];
                st->discard = AVDISCARD_DEFAULT;
            }
            
            int r = ff_sub_record_need_select_stream(is->ffSub, selected ? stream : -1);
            if (r == 1) {
                ffp_apply_subtitle_preference(ffp);
                if (is->paused) {
                    is->force_refresh_sub_changed = 1;
                }
            }
            return r;
        }
        default:
            av_log(ffp, AV_LOG_ERROR, "select invalid stream %d of video type %d\n", stream, codecpar->codec_type);
            return -1;
    }
    
    if (opened || closed) {
        int idx = opened ? stream : -1;
        ffp_ijkmeta_set_stream(ffp, type, idx);
        ffp_notify_msg1(ffp, FFP_MSG_SELECTED_STREAM_CHANGED);
    }
    return 1;
}

//return value :
//err: less than zero;
//already ok: zero
//greater than zero;means top caller need seek;
int ffp_set_stream_selected(FFPlayer *ffp, int stream, int selected)
{
    VideoState *is = ffp->is;
    if (!is)
        return -1;
    AVFormatContext *ic = is->ic;
    if (!ic)
        return -2;
    
    if (stream >= 0 && stream < ic->nb_streams) {
        return ffp_set_internal_stream_selected(ffp, stream, selected);
    } else if (ffp->subtitle_disable) {
        av_log(ffp, AV_LOG_ERROR, "subtitle is disabled, can't selecte stream: %d\n", stream);
        return 0;
    } else {
        int r = ff_sub_record_need_select_stream(is->ffSub, selected ? stream : -1);
        if (r == 1) {
            ffp_apply_subtitle_preference(ffp);
            if (is->paused) {
                is->force_refresh_sub_changed = 1;
            }
            return 0;
        } else if (r == 0) {
            av_log(ffp, AV_LOG_INFO, "keep current selected ex subtile stream index: %d\n", stream);
        } else {
            av_log(ffp, AV_LOG_INFO, "can't selecet ext stream index: %d\n", stream);
        }
        return r;
    }
}

int ffp_reload_video_stream(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    if (!is)
        return -1;
    AVFormatContext *ic = is->ic;
    if (!ic)
        return -2;
    
    int stream = is->video_stream;
    if (stream < 0) {
        // Try to find the first video stream if none is currently active
        for (int i = 0; i < ic->nb_streams; i++) {
            if (ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                stream = i;
                break;
            }
        }
    }
    
    if (stream >= 0) {
        av_log(ffp, AV_LOG_INFO, "ffp_reload_video_stream: reloading stream %d\n", stream);
        
        // 1. Get current position/playback time before closing the component
        long current_pos = ffp_get_current_position_l(ffp);

        // Sync dynamic player options from options dictionary to struct fields
        av_opt_set_dict(ffp, &ffp->player_opts);
        
        if (is->video_stream >= 0) {
            ffp_stream_component_close(ffp, is->video_stream);
        }
        int opened = ffp_stream_component_open(ffp, stream) == 0;
        if (opened) {
            // 2. Seek back to current position to trigger decoding from nearest keyframe
            ffp_seek_to_l(ffp, current_pos);
            return 1;
        }
        return -3;
    }
    return 0;
}

#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
/*
 * 请求视频硬解解码器从关键帧缓存重启（issue #68）。
 *
 * 用于 App 从后台回到前台等场景：iOS 会回收 VideoToolbox 会话，此时解码器
 * 必须从关键帧重新开始解码。这里不给解码器做破坏性重建，只在 VideoState 上
 * 置一个请求标志，由视频解码线程在处理下一个封包前自行 flush 并重放关键帧
 * 缓存（decoder_decode_frame），从而立即恢复出图。
 *
 * 返回 1 表示已提交请求；缓存是否可用由解码线程判断，0 表示播放器不存在。
 */
int ffp_restart_video_decoder_from_keyframe(FFPlayer *ffp)
{
    VideoState *is = ffp ? ffp->is : NULL;
    if (!is)
        return 0;

    // Do not read decoder-owned fields here. The decoder thread validates the
    // cache when it consumes this request; no stream rebuild or seek is needed.
    __atomic_store_n(&is->video_restart_from_keyframe_req, 1, memory_order_release);
    return 1;
}
#endif

