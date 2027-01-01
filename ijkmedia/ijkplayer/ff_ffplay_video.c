/*
 * ff_ffplay_video.c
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
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "libavutil/bprint.h"
#include "libavutil/display.h"
#include "libavutil/mem.h"
#include "libavutil/pixdesc.h"
#include "libavutil/time.h"
#include "libswscale/swscale.h"
#include "ijksdl/ijksdl_log.h"
#include "ijksdl/ijksdl_gpu.h"
#include "ff_ffplay_debug.h"
#include "ff_ffpipenode.h"
#include "ff_frame_queue.h"
#include "ff_packet_list.h"
#include "ff_subtitle.h"
#include "ff_recorder.h"
#include "ff_heic_tile.h"
#if defined(__ANDROID__)
#include "ijksdl/android/ijksdl_vout_android_vulkan.h"
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#endif

static void free_picture(Frame *vp)
{
    if (vp->bmp) {
        SDL_VoutFreeYUVOverlay(vp->bmp);
        vp->bmp = NULL;
    }
}


static void video_image_display2(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    Frame *vp = frame_queue_peek_last(&is->pictq);
    if (vp->bmp) {
        SDL_TextureOverlay *sub_overlay = NULL;
        if (is->step_on_seeking) {
            //ignore subtitle
        } else if (is->ffSub) {
            int r = ffp_apply_subtitle_stream_change(ffp);
            //has stream
            if (ffp->subtitle_mix && ff_sub_get_current_stream(is->ffSub, NULL) >= 0) {
                int got = ff_sub_get_texture(is->ffSub, vp->pts, ffp->gpu, &sub_overlay);
                //when got equal to -100 means the ass subtitle frame not ready,need retry!
                if (!sub_overlay && (r > 0 || got == FF_SUB_PENDING) && is->pause_req) {
                    //give one more chance
                    is->force_refresh_sub_changed = 1;
                    av_usleep(3*1000);
                    return;
                }
            }
        }
        
        if (ffp->render_wait_start && !ffp->start_on_prepared && is->pause_req) {
            if (!ffp->first_video_frame_rendered) {
                ffp->first_video_frame_rendered = 1;
                ffp_notify_msg1(ffp, FFP_MSG_VIDEO_RENDERING_START);
            }
            while (is->pause_req && !is->abort_request) {
                SDL_Delay(20);
            }
        }
        SDL_VoutDisplayYUVOverlay(ffp->vout, vp, sub_overlay);
        SDL_TextureOverlay_Release(&sub_overlay);
        
        ffp->stat.vfps = SDL_SpeedSamplerAdd(&ffp->vfps_sampler, FFP_SHOW_VFPS_FFPLAY, "vfps[ffplay]");
        if (!ffp->first_video_frame_rendered) {
            ffp->first_video_frame_rendered = 1;
            ffp_notify_msg1(ffp, FFP_MSG_VIDEO_RENDERING_START);
        }

        if (is->latest_video_seek_load_serial == vp->frame_serial) {
            int latest_video_seek_load_serial = __atomic_exchange_n(&(is->latest_video_seek_load_serial), -1, memory_order_seq_cst);
            if (latest_video_seek_load_serial == vp->frame_serial) {
                ffp->stat.latest_seek_load_duration = (av_gettime() - is->latest_seek_load_start_at) / 1000;
                if (ffp_get_master_sync_type(is) == AV_SYNC_VIDEO_MASTER) {
                    ffp_notify_msg2(ffp, FFP_MSG_VIDEO_SEEK_RENDERING_START, 1);
                } else {
                    ffp_notify_msg2(ffp, FFP_MSG_VIDEO_SEEK_RENDERING_START, 0);
                }
            }
        }
    }
}


/* display the current picture, if any */
static void video_display2(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    if (is->video_st)
        video_image_display2(ffp);
}


static double compute_target_delay(FFPlayer *ffp, double delay, VideoState *is)
{
    double sync_threshold, diff = 0;
    
    /* skip or repeat frame. We take into account the
       delay to compute the threshold. I still don't know
       if it is the best guess */
    sync_threshold = FFMAX(AV_SYNC_THRESHOLD_MIN, FFMIN(AV_SYNC_THRESHOLD_MAX, delay));
    
    /* update delay to follow master synchronisation source */
    if (ffp_get_master_sync_type(is) != AV_SYNC_VIDEO_MASTER) {
        /* if video is slave, we try to correct big delays by
           duplicating or deleting a frame */
        
        switch (ffp_get_master_sync_type(is)) {
            case AV_SYNC_VIDEO_MASTER:
                diff = 0;
                break;
            case AV_SYNC_AUDIO_MASTER:
            {
                if (is->eof && is->auddec.finished == is->audioq.serial && frame_queue_nb_remaining(&is->sampq) == 0) {
                    //auido is done,but video has many frames,maybe the is->frame_timer + delay is greather  than current time,cause repaet current video frame forever.
                    delay = delay / ffp->pf_playback_rate;
                    diff = 0;
                } else {
                    diff = ffp_get_clock(&is->vidclk) - ffp_get_clock_with_delay(&is->audclk);
                }
            }
                break;
            default:
                diff = ffp_get_clock(&is->vidclk) - ffp_get_clock_with_delay(&is->extclk);
                break;
        }
    
        /* -- by bbcallen: replace is->max_frame_duration with AV_NOSYNC_THRESHOLD */
        if (!isnan(diff) && fabs(diff) < AV_NOSYNC_THRESHOLD) {
            if (diff <= -sync_threshold)
                delay = FFMAX(0, delay + diff);
            else if (diff >= sync_threshold && delay > AV_SYNC_FRAMEDUP_THRESHOLD)
                delay = delay + diff;
            else if (diff >= sync_threshold)
                delay = 2 * delay;
        }
    }
    //for only video stream movie,using playbackRate speed play.
    else if (fabsf(ffp->pf_playback_rate) > 0.00001){
        delay = delay / ffp->pf_playback_rate;
    }

    if (ffp) {
        ffp->stat.avdelay = delay;
        ffp->stat.vmdiff  = diff;
    }
#ifdef FFP_SHOW_AUDIO_DELAY
    av_log(NULL, AV_LOG_INFO, "video: delay=%0.3f A-V=%f\n",
            delay, -diff);
#endif

    return delay;
}

static double vp_duration(VideoState *is, Frame *vp, Frame *nextvp)
{
    if (vp->frame_serial == nextvp->frame_serial) {
        double duration = nextvp->pts - vp->pts;
        if (isnan(duration) || duration <= 0 || duration > is->max_frame_duration)
            return vp->duration;
        else
            return duration;
    } else {
        return 0.0;
    }
}

static void update_video_pts(VideoState *is, double pts, int64_t pos, int serial)
{
    /* update current video pts */
    ffp_set_clock(&is->vidclk, pts, serial);
    ffp_sync_clock_to_slave(&is->extclk, &is->vidclk);
}

/* called to display each frame */
static void video_refresh(FFPlayer *opaque, double *remaining_time)
{
    FFPlayer *ffp = opaque;
    VideoState *is = ffp->is;
    double time;
    
    //applay subtitle preference changed when the palyer was paused.
    if (is->paused && (is->force_refresh_sub_changed || is->force_refresh_pic)) {
        is->force_refresh_sub_changed = 0;
        is->force_refresh_pic = 0;
        video_display2(ffp);
        return;
    } else {
        is->force_refresh_pic = 0;
    }
    
    if (!is->paused && ffp_get_master_sync_type(is) == AV_SYNC_EXTERNAL_CLOCK && is->realtime)
        ffp_check_external_clock_speed(is);

    if (!ffp->display_disable && is->show_mode != SHOW_MODE_VIDEO && is->audio_st) {
        time = av_gettime_relative() / 1000000.0;
        if (is->force_refresh || is->last_vis_time + ffp->rdftspeed < time) {
            video_display2(ffp);
            is->last_vis_time = time;
        }
        *remaining_time = FFMIN(*remaining_time, is->last_vis_time + ffp->rdftspeed - time);
    }
    
    if (ffp->audio_disable && ffp->display_disable) {
        frame_queue_next(&is->pictq);
        ff_sub_drop_old_frames(is->ffSub);
        return;
    }
    
    if (is->video_st) {
retry:
        if (frame_queue_nb_remaining(&is->pictq) == 0) {
            /*
             fix fix after seek near the end of the video, not play problem.
             when no picture to display in the queue and video is finished,
             need send AFTER_SEEK notifi,because top level is paused.
             */
            if (is->viddec.finished == is->videoq.serial && is->viddec.after_seek_frame) {
                int du = (int)(SDL_GetTickHR() - is->viddec.start_seek_time);
                is->viddec.after_seek_frame = 0;
                ffp_notify_msg2(ffp, FFP_MSG_AFTER_SEEK_FIRST_FRAME, du);
            }
            //when no video frame can step display,need pause play,otherwise cause FFP_MSG_COMPLETED.
            if (is->eof && is->viddec.finished == is->videoq.serial) {
                SDL_LockMutex(ffp->is->play_mutex);
                if (is->step) {
                    is->step = 0;
                    if (!is->paused)
                        ffp_stream_update_pause_l(ffp);
                } else if (is->step_on_seeking) {
                    is->step_on_seeking = 0;
                }
                SDL_UnlockMutex(ffp->is->play_mutex);
            }
        } else {
            double last_duration, duration, delay;
            Frame *vp, *lastvp;

            /* dequeue the picture */
            lastvp = frame_queue_peek_last(&is->pictq);
            vp = frame_queue_peek(&is->pictq);

            //when fast seek,we want update video frame,no drop frame. but we can't identify seek is continuously.
            if (vp->frame_serial != is->videoq.serial) {
                frame_queue_next(&is->pictq);
                ff_sub_drop_old_frames(is->ffSub);
                goto retry;
            }

            if (lastvp->frame_serial != vp->frame_serial)
                is->frame_timer = av_gettime_relative() / 1000000.0;

            if (is->paused && !is->step_on_seeking)
                goto display;
            /*
             fix after finish seek, video picture display slowly a few seconds bug.
             video and audio pts are NAN,usually video is firstly display,at this time video picture delay is zero, so we wait until audio clock right,because we need use auido sync video.
             check audioq.duration avoid video picture wait audio forever.
             */
            if (!is->step_on_seeking && !is->step && ffp_get_master_sync_type(is) == AV_SYNC_AUDIO_MASTER && !is->audio_accurate_seek_req) {
                if (is->audio_stream >= 0 && isnan(ffp_get_master_clock(is)) && is->auddec.finished != is->audioq.serial && vp->pts > 0 && is->audioq.duration > 1
                    //#111 Fix B3: start-late 门控期间 audclk 为 NaN 是预期的(音频尚未到起始)，此时不应挂起视频等待；
                    //仅当音频应覆盖当前画面位置却 master 仍为 NaN(真正的 seek 后等待)才等待。
                    && ffp_stream_covers_ts(is->audio_st, (int64_t)(vp->pts * AV_TIME_BASE))) {
                    av_usleep(1000);
                    av_log(NULL,AV_LOG_DEBUG,"wait master clock,video pts is:%0.3f,serial:%d\n", vp->pts, vp->frame_serial);
                    goto display;
                }
            }
            
            /* compute nominal last_duration */
            last_duration = vp_duration(is, lastvp, vp);
            delay = compute_target_delay(ffp, last_duration, is);
            
            //This strategy is only used when the audio track delay is set and not step and not step_on_seeking, otherwise step play failed.
            double audio_delay = is->audio_st ? ffp_get_clock_extral_delay(&is->audclk) : 0;
            if (!is->step && !is->step_on_seeking && audio_delay != 0) {
                //video is later,so use drop frame instead of dispaly quickly
                if (ffp->stat.vmdiff < -AV_SYNC_THRESHOLD_MAX && delay < 0.001) {
                    av_log(NULL,AV_LOG_INFO,"video is later,drop video:%0.3f,audio clk:%0.3f\n", vp->pts, ffp_get_clock_with_delay(&is->audclk));
                    SDL_LockMutex(is->pictq.mutex);
                    if (!isnan(vp->pts))
                        update_video_pts(is, vp->pts, vp->pos, vp->frame_serial);
                    SDL_UnlockMutex(is->pictq.mutex);
                    frame_queue_next(&is->pictq);
                    goto retry;
                }
                //audio is later, so keep current frame for waiting
                else if (ffp->stat.vmdiff > AV_SYNC_THRESHOLD_MIN*2) {
                    SDL_LockMutex(is->pictq.mutex);
                    if (!isnan(vp->pts))
                        update_video_pts(is, lastvp->pts, lastvp->pos, lastvp->frame_serial);
                    SDL_UnlockMutex(is->pictq.mutex);
                    
                    av_log(NULL,AV_LOG_DEBUG,"vmdiff is %0.3f, repeat video:%0.3f,audio clk:%0.3f\n", ffp->stat.vmdiff, lastvp->pts, ffp_get_clock_with_delay(&is->audclk));
                    goto display;
                }
            }

            /*
             #111 Fix B2: 音视频起止时间戳不对齐时，seek 到「音频独占区间」后视频会出现两种异常：
               (1) 视频已结束，但队列里还有落后 master 很多的残帧被逐帧缓慢重放；
               (2) 视频内容在更靠后的位置，画面领先 master 很多却被按从属时钟慢速爬行推进。
             仅在大间隙(>AV_GAP)、audio 为主时钟、非 step/seek、master 有效时介入，正常亚秒级同步不受影响：
               - 视频远落后 master 且视频已结束 → 快速丢残帧到末帧后冻结；
               - 视频远领先 master 且音频仍在供给 → 冻结当前帧等待音频追上。
             用 finished 门限区分子场景：end-early seek(音频已结束)不触发 HOLD；start-late 从头播放
             (视频未结束)不触发 DROP。
             */
            if (!is->step && !is->step_on_seeking && audio_delay == 0 && is->audio_st
                && ffp_get_master_sync_type(is) == AV_SYNC_AUDIO_MASTER
                && !is->audio_accurate_seek_req && !isnan(ffp_get_master_clock(is))) {
                const double FSAVSYNC_AV_GAP = 1.0;
                double master = ffp_get_master_clock(is);
                double avdiff = ffp_get_clock(&is->vidclk) - ffp_get_clock_with_delay(&is->audclk);
                //视频流是否覆盖当前 master 位置：不覆盖说明 master 已越过视频末尾，画面里的帧是陈旧残帧
                int video_covers_master = ffp_stream_covers_ts(is->video_st, (int64_t)(master * AV_TIME_BASE));
                int audio_coming = (is->auddec.finished != is->audioq.serial);
                if (!isnan(avdiff) && avdiff < -FSAVSYNC_AV_GAP && !video_covers_master
                    && (frame_queue_nb_remaining(&is->pictq) > 1 || is->viddec.finished != is->videoq.serial)) {
                    //master 已越过视频末尾：画面残帧远落后音频，直接丢弃快速逼近末帧，不逐帧缓慢重放。
                    //仅当"队列只剩 1 帧且视频已结束"（真正的末帧）才落到正常路径显示并冻结。
                    SDL_LockMutex(is->pictq.mutex);
                    if (!isnan(vp->pts))
                        update_video_pts(is, vp->pts, vp->pos, vp->frame_serial);
                    SDL_UnlockMutex(is->pictq.mutex);
                    frame_queue_next(&is->pictq);
                    ff_sub_drop_old_frames(is->ffSub);
                    goto retry;
                } else if (!isnan(avdiff) && avdiff > FSAVSYNC_AV_GAP && audio_coming) {
                    //画面领先音频很多且音频仍在供给：冻结当前帧等音频追上，避免爬行
                    SDL_LockMutex(is->pictq.mutex);
                    if (!isnan(lastvp->pts))
                        update_video_pts(is, lastvp->pts, lastvp->pos, lastvp->frame_serial);
                    SDL_UnlockMutex(is->pictq.mutex);
                    goto display;
                }
            }

            time= av_gettime_relative() / 1000000.0;
            if (isnan(is->frame_timer) || time < is->frame_timer)
                is->frame_timer = time;
            if (time < is->frame_timer + delay) {
                *remaining_time = FFMIN(is->frame_timer + delay - time, *remaining_time);
                goto display;
            }

            is->frame_timer += delay;
            if (delay > 0 && time - is->frame_timer > AV_SYNC_THRESHOLD_MAX)
                is->frame_timer = time;

            SDL_LockMutex(is->pictq.mutex);
            if (!isnan(vp->pts))
                update_video_pts(is, vp->pts, vp->pos, vp->frame_serial);
            SDL_UnlockMutex(is->pictq.mutex);

            if (!is->step_on_seeking && frame_queue_nb_remaining(&is->pictq) > 1) {
                Frame *nextvp = frame_queue_peek_next(&is->pictq);
                
                int delta = 0;
                if (nextvp->pts > 0 && vp->pts > 0) {
                    if (nextvp->pts > vp->pts) {
                        delta = (int)(nextvp->pts / vp->pts);
                    } else {
                        delta = (int)(vp->pts / nextvp->pts);
                    }
                }
                
                if (delta > 1000) {
                    ffp_notify_msg2(ffp, FFP_MSG_WARNING, SALTATION_RETURN_VALUE);
                }
                
                duration = vp_duration(is, vp, nextvp);
                if(!is->step && (ffp->framedrop > 0 || (ffp->framedrop && ffp_get_master_sync_type(is) != AV_SYNC_VIDEO_MASTER)) && time > is->frame_timer + duration) {
                    frame_queue_next(&is->pictq);
                    ff_sub_drop_old_frames(is->ffSub);
                    goto retry;
                }
            }
            
            frame_queue_next(&is->pictq);
            is->force_refresh = 1;

            SDL_LockMutex(ffp->is->play_mutex);
            if (is->step) {
                if (is->audio_st) {
                    //when use step play mode,we use video pts sync audio,so drop the behind audio.
                    //audio pts is behind,need fast forwad,otherwise cause video picture delay and not smoothly!
                    double diff = 0.01;
                    int counter = 3;
                    while (counter--) {
                        if (diff >= 0.01) {
                            diff = ffp_consume_audio_buffer(ffp, diff);
                        } else {
                            break;
                        }
                    }
                    SDL_AoutFlushAudio(ffp->aout);
                    ffp_update_sample_display(ffp, NULL, -1);
                }
                
                is->step = 0;
                if (!is->paused)
                    ffp_stream_update_pause_l(ffp);
            } else if (is->step_on_seeking) {
                is->step_on_seeking = 0;
            }
            SDL_UnlockMutex(ffp->is->play_mutex);
        }
display:
        /* display picture */
        if (!ffp->display_disable && is->force_refresh && is->show_mode == SHOW_MODE_VIDEO && is->pictq.rindex_shown)
            video_display2(ffp);
    }
    is->force_refresh = 0;
    
    if (ffp->show_status == 1 && AV_LOG_INFO > av_log_get_level()) {
        AVBPrint buf;
        static int64_t last_time;
        int64_t cur_time;
        int aqsize, vqsize, sqsize __unused;
        double av_diff;

        cur_time = av_gettime_relative();
        if (!last_time || (cur_time - last_time) >= 30000) {
            aqsize = 0;
            vqsize = 0;
            sqsize = 0;
            if (is->audio_st)
                aqsize = is->audioq.size;
            if (is->video_st)
                vqsize = is->videoq.size;
            sqsize = 0;
            av_diff = 0;
            if (is->audio_st && is->video_st)
                av_diff = ffp_get_clock_with_delay(&is->audclk) - ffp_get_clock_with_delay(&is->vidclk);
            else if (is->video_st)
                av_diff = ffp_get_master_clock_with_delay(is) - ffp_get_clock_with_delay(&is->vidclk);
            else if (is->audio_st)
                av_diff = ffp_get_master_clock_with_delay(is) - ffp_get_clock_with_delay(&is->audclk);
            
            av_bprint_init(&buf, 0, AV_BPRINT_SIZE_AUTOMATIC);
                        av_bprintf(&buf,
                                  "%7.2f %s:%7.3f fd=%4d aq=%5dKB vq=%5dKB sq=%5dB \r",
                                  ffp_get_master_clock_with_delay(is),
                                  (is->audio_st && is->video_st) ? "A-V" : (is->video_st ? "M-V" : (is->audio_st ? "M-A" : "   ")),
                                  av_diff,
                                  is->frame_drops_early + is->frame_drops_late,
                                  aqsize / 1024,
                                  vqsize / 1024,
                                  sqsize);
            av_log(NULL, AV_LOG_INFO, "%s", buf.str);
            av_bprint_finalize(&buf, NULL);
            
            last_time = cur_time;
        }
    }
}

/* allocate a picture (needs to do that in main thread to avoid
   potential locking problems */
static void alloc_picture(FFPlayer *ffp, int src_format)
{
    VideoState *is = ffp->is;
    Frame *vp;
    vp = &is->pictq.queue[is->pictq.windex];

    free_picture(vp);

    vp->bmp = SDL_Vout_CreateOverlay(vp->width,
                                     vp->height,
                                     src_format,
                                   ffp->vout);
    /* RV16, RV32 contains only one plane */
    if (!vp->bmp)
    {
        /* SDL allocates a buffer smaller than requested if the video
         * overlay hardware is unable to support the requested size. */
        av_log(NULL, AV_LOG_FATAL,
               "Error: the video system does not support an image\n"
                        "size of %dx%d pixels. Try using -lowres or -vf \"scale=w:h\"\n"
                        "to reduce the image size.\n", vp->width, vp->height );
        free_picture(vp);
    }

    SDL_LockMutex(is->pictq.mutex);
    vp->allocated = 1;
    SDL_CondSignal(is->pictq.cond);
    SDL_UnlockMutex(is->pictq.mutex);
}

static double get_rotation(int32_t *displaymatrix)
{
    double theta = 0;
    if (displaymatrix)
        theta = -round(av_display_rotation_get((int32_t*) displaymatrix));

    theta -= 360*floor(theta/360 + 0.9/360);

    if (fabs(theta - 90*round(theta/90)) > 2)
        av_log(NULL, AV_LOG_WARNING, "Odd rotation angle.\n"
               "If you want to help, upload a sample "
               "of this file to https://streams.videolan.org/upload/ "
               "and contact the ffmpeg-devel mailing list. (ffmpeg-devel@ffmpeg.org)");

    return theta;
}

static int get_degree_with_rotation(double rotation)
{
    int degree = abs((int)((int64_t)round(fabs(rotation)) % 360));
    switch (degree) {
        case 0:
        case 90:
        case 180:
        case 270:
            break;
        case 360:
            degree = 0;
            break;
        default:
            ALOGW("Unknown rotate degress: %d\n", degree);
            degree = 0;
            break;
    }

    return degree;
}

static int get_degree_with_displaymatrix(int32_t *displaymatrix)
{
    double rotation = get_rotation(displaymatrix);
    return get_degree_with_rotation(rotation);
}

int ffp_get_z_rotate_degrees(AVStream *video_st)
{
    if (!video_st)
        return 0;
    int32_t *displaymatrix = NULL;
#if IS_FFMPEG_6
    const AVPacketSideData *sideData = av_packet_side_data_get(video_st->codecpar->coded_side_data, video_st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (sideData && sideData->size >= 36) {
        displaymatrix = (int32_t *)sideData->data;
    }
#else
    displaymatrix = (int32_t *)av_stream_get_side_data(video_st, AV_PKT_DATA_DISPLAYMATRIX, NULL);
#endif
    if (displaymatrix == NULL) {
        return 0;
    }
    return get_degree_with_displaymatrix(displaymatrix);
}

//after seek when audio pts is behind,need fast forwad,otherwise cause video picture delay and not smoothly!
void ffp_calculate_accurate_seek_drop_diff(FFPlayer *ffp) {
    if (!ffp || !ffp->is) return;
    VideoState *is = ffp->is;
    if (is->video_stream < 0 || is->audio_stream < 0) return;

    double video_pts = NAN;
    double audio_pts = NAN;

    if (is->accurate_seek_vframe_pts > 0) {
        video_pts = is->accurate_seek_vframe_pts / 1000000.0;
    }
    if (is->accurate_seek_aframe_pts > 0) {
        audio_pts = is->accurate_seek_aframe_pts / 1000000.0;
    }

    if (isnan(video_pts) || video_pts <= 0 || isnan(audio_pts) || audio_pts <= 0) {
        return;
    }

    double diff = video_pts - audio_pts;
    if (diff > 0) {
        if (diff > 0.5) {
            av_log(ffp, AV_LOG_INFO, "seek_drop_diff is big (%0.3f), no drop\n", diff);
        } else {
            is->audio_accurate_seek_drop_diff = diff;
            av_log(ffp, AV_LOG_INFO, "seek_drop_diff is %0.3fs, scheduling drop\n", diff);
        }
    } else {
        //av_log(ffp, AV_LOG_DEBUG, "seek_drop_diff: audio_pts(%0.3f) >= video_pts(%0.3f) by %0.3fs, no drop needed\n", audio_pts, video_pts, -diff);
    }
}

static int convert_frame_format(SDL_Vout *vout, AVFrame *src_frame, const AVFrame **outFrame) {
    const int src_format = src_frame->format;
    Uint32 overlay_format = vout->overlay_format;
#if defined(__ANDROID__)
    // 安卓侧把 RGB 系（老的 ANativeWindow/GLES 通路用的格式）请求归一成"让 Vout 自己选"：
    // ijkplayer-example 的 IjkVideoView 默认就传 fcc-rv32（它的 "Auto Select"），
    // 而现在的 Vulkan 渲染器直接消费 YUV/10bit/硬解帧、在着色器里转 RGB，不做 CPU 转换。
    // 不归一的话会掉进下面 switch 的 default 分支，每帧返回 -1000 被丢掉（整屏黑）。
    if (SDL_FCC_RV32 == overlay_format || SDL_FCC_RV24 == overlay_format
        || SDL_FCC_RV16 == overlay_format) {
        overlay_format = SDL_FCC__GLES2;
    }
#endif
    if (SDL_FCC__GLES2 == overlay_format) {
    #if defined(__ANDROID__)
        overlay_format = SDL_FCC_YV12;
    #elif defined(__APPLE__)
        // 源帧是否带 alpha（webm/VP9 的 yuva420p、ProRes4444 的 yuva444p10、qtrle 的 argb、
        // rawvideo 的 yuva* 等）。这类帧要转 32BGRA，Metal 侧 bgraFragmentShader 会把 alpha
        // 透传，再配合 attach.hasAlpha 打开的混合即可显示「透明视频」；落到 default 分支会被
        // 转成 NV12，alpha 直接丢掉（issue #56）。
        const AVPixFmtDescriptor *src_alpha_pfd = av_pix_fmt_desc_get(src_format);
        const int src_has_alpha = src_alpha_pfd && (src_alpha_pfd->flags & AV_PIX_FMT_FLAG_ALPHA);
    #if TARGET_OS_OSX
        if (src_format == AV_PIX_FMT_UYVY422) {
            overlay_format = SDL_FCC_UYVY;
        } else if (src_format == AV_PIX_FMT_YUYV422) {
            overlay_format = SDL_FCC_YUV2;
        } else
    #endif
        // 带 alpha 的帧统一走 32BGRA：BGRA/BGR0/ARGB/0RGB 已有各自的直通通路，
        // YUVA444P16/AYUV64 走 AYUV64，其余（yuva420p/yuva444p10/12/16 ...）在这里改道。
        if (src_has_alpha &&
            src_format != AV_PIX_FMT_ARGB && src_format != AV_PIX_FMT_0RGB &&
            src_format != AV_PIX_FMT_BGRA && src_format != AV_PIX_FMT_BGR0 &&
            src_format != AV_PIX_FMT_YUVA444P16 && src_format != AV_PIX_FMT_AYUV64) {
            overlay_format = SDL_FCC_BGRA;
        } else
        // avoid Metal display garbage color when render 3 texture on Intel Iris Graphics；intel 10.14 has the bug,some higher os hasn't
        #if TARGET_CPU_ARM64
            if (src_format == AV_PIX_FMT_YUV420P && src_frame->color_range == AVCOL_RANGE_JPEG) {
                overlay_format = SDL_FCC_J420;
            } else if (src_format == AV_PIX_FMT_YUV420P) {
                overlay_format = SDL_FCC_I420;
            } else if (src_format == AV_PIX_FMT_YUVJ420P) {
                overlay_format = SDL_FCC_J420;
            } else if (src_format == AV_PIX_FMT_YUV420P10) {
                overlay_format = SDL_FCC_P010;
            } else if (src_format == AV_PIX_FMT_YUV422P10) {
                overlay_format = SDL_FCC_P010;
            } else if (src_format == AV_PIX_FMT_YUV444P10) {
                overlay_format = SDL_FCC_P010;
            } else if (src_format == AV_PIX_FMT_YUV444P16 || src_format == AV_PIX_FMT_P416) {
                overlay_format = SDL_FCC_P416;
            } else if (src_format == AV_PIX_FMT_YUV422P16 || src_format == AV_PIX_FMT_P216) {
                overlay_format = SDL_FCC_P216;
            } else if (src_format == AV_PIX_FMT_YUVA444P16 || src_format == AV_PIX_FMT_AYUV64) {
                overlay_format = SDL_FCC_AYUV64;
            } else
        #endif
            {
                const AVPixFmtDescriptor *pfd = av_pix_fmt_desc_get(src_format);
                if (pfd->nb_components > 0) {
                    if (pfd->comp[0].depth == 10) {
                        overlay_format = SDL_FCC_P010;
                    } else {
                        switch (src_format) {
                            case AV_PIX_FMT_BGRA:
                                overlay_format = SDL_FCC_BGRA;
                                break;
                            case AV_PIX_FMT_BGR0:
                                overlay_format = SDL_FCC_BGR0;
                                break;
                            case AV_PIX_FMT_ARGB: {
                                overlay_format = SDL_FCC_ARGB;
                                break;
                            }
                            case AV_PIX_FMT_0RGB: {
                                overlay_format = SDL_FCC_0RGB;
                                break;
                            }
                            default: {
                                if (pfd->flags & AV_PIX_FMT_FLAG_RGB) {
                                    overlay_format = SDL_FCC_BGR0;
                                } else {
                                    overlay_format = SDL_FCC_NV12;
                                }
                                break;
                            }
                        }
                    }
                }
            }
        #endif
        //
        vout->overlay_format = overlay_format;
    }

#if defined(__ANDROID__)
    /* Both Android renderers accept these planar formats directly. Keep the
     * frame's quantization range and bit depth on the automatic YV12 path. */
    if (overlay_format == SDL_FCC_YV12 &&
        (src_format == AV_PIX_FMT_YUVJ420P || src_format == AV_PIX_FMT_YUV420P10LE))
        return SDL_VoutConvertFrame(vout, src_format, src_frame, outFrame);
#endif
    
    enum AVPixelFormat dst_format = AV_PIX_FMT_NONE;
    switch (overlay_format) {
        case SDL_FCC_J420:
        case SDL_FCC_I420:
        case SDL_FCC_YV12:
        {
            if (overlay_format == SDL_FCC_J420) {
                dst_format = AV_PIX_FMT_YUVJ420P;
            } else {
                dst_format = AV_PIX_FMT_YUV420P;
            }
            break;
        }
        case SDL_FCC_NV12: {
            dst_format = AV_PIX_FMT_NV12;
            break;
        }
        case SDL_FCC_BGRA: {
            dst_format = AV_PIX_FMT_BGRA;
            break;
        }
        case SDL_FCC_BGR0: {
            dst_format = AV_PIX_FMT_BGR0;
            break;
        }
        case SDL_FCC_ARGB: {
            dst_format = AV_PIX_FMT_ARGB;
            break;
        }
        case SDL_FCC_0RGB: {
            dst_format = AV_PIX_FMT_0RGB;
            break;
        }
        case SDL_FCC_UYVY: {
            dst_format = AV_PIX_FMT_UYVY422;
            break;
        }
        case SDL_FCC_YUV2: {
            dst_format = AV_PIX_FMT_YUYV422;
            break;
        }
        case SDL_FCC_P010: {
            dst_format = AV_PIX_FMT_P010;
        }
            break;
        case SDL_FCC_P416: {
            dst_format = AV_PIX_FMT_P416;
        }
            break;
        case SDL_FCC_P216: {
            dst_format = AV_PIX_FMT_P216;
        }
            break;
        case SDL_FCC_AYUV64: {
            dst_format = AV_PIX_FMT_AYUV64;
        }
            break;
        default:
            ALOGE("unknow overly format:%.4s(0x%x)\n", (char*)&overlay_format, overlay_format);
            return -1000;
            break;
    }
    
    return SDL_VoutConvertFrame(vout, dst_format, src_frame, outFrame);
}

static int queue_picture(FFPlayer *ffp, AVFrame *src_frame, double pts, double duration, int64_t pos, int serial)
{
    VideoState *is = ffp->is;
    Frame *vp;
    int video_accurate_seek_fail = 0;
    int64_t now = 0;
    
    monkey_log(NULL, AV_LOG_INFO,"xql video queue_picture\n");
    
    /*
     去掉了 && !is->step_on_seeking，因为解码可能非常快，在 step_on_seeking 期间，就把视频frame queue 填满了，但实际上跳过了精准过滤，接着处于等待队列不满状态，可只有播放才会消耗队列；
     (seek 后，开启精准seek时，则 video_accurate_seek_req = 1;)
     此时音频精准seek在继续，判断 video_accurate_seek_req = 1，进而陷入无条件等待视频精准seek结束，直到达到设定的精准seek超时阈值。
     */
    if (ffp->enable_accurate_seek && is->video_accurate_seek_req && !is->seek_req) {
        if (!isnan(pts)) {
            int64_t video_seek_pos = is->seek_pos;
            double audio_delay = is->audio_st ? ffp_get_clock_extral_delay(&is->audclk) : 0;
            int64_t target_pos = is->seek_pos + audio_delay * 1000 * 1000;
            int64_t deviation = target_pos - (int64_t)(pts * 1000 * 1000);
            is->accurate_seek_vframe_pts = pts * 1000 * 1000;
            if (deviation > MAX_DEVIATION) {
                now = av_gettime_relative() / 1000;
                /*
                 fix fast rewind and fast forward continually,however accurate seek may not ended,cause accurate seek timeout.
                 */
                int force_reset_accurate_seek_time = 0;
                if (is->drop_vframe_serial != is->videoq.serial) {
                    force_reset_accurate_seek_time = 1;
                    is->drop_vframe_serial = is->videoq.serial;
                }
                if (is->drop_vframe_count == 0 || force_reset_accurate_seek_time) {
                    SDL_LockMutex(is->accurate_seek_mutex);
                    is->drop_vframe_count = 0;
                    if (force_reset_accurate_seek_time) {
                        is->accurate_seek_start_time = now;
                        av_log(NULL, AV_LOG_INFO,"video force reset accurate_seek time\n");
                    } else if (is->accurate_seek_start_time <= 0 && (is->audio_stream < 0 || is->audio_accurate_seek_req)) {
                        is->accurate_seek_start_time = now;
                    }
                    SDL_UnlockMutex(is->accurate_seek_mutex);
                    
                    int64_t delta = deviation - MAX_DEVIATION;
                    double fps = ffp->stat.vfps_probe;
                    int need_drop = ceil(delta * fps / AV_TIME_BASE);
                    
                    av_log(NULL, AV_LOG_INFO, "video accurate_seek start, is->seek_pos=%0.3f, first pts=%0.3f, estimate drop=%d is->accurate_seek_start_time=%lld\n", target_pos/1000000.0, pts, need_drop, is->accurate_seek_start_time);
                }
                is->drop_vframe_count++;

//                while (is->audio_accurate_seek_req && !is->abort_request) {
//                    int64_t apts = is->accurate_seek_aframe_pts;
//                    int64_t deviation2 = apts - pts * 1000 * 1000;
//                    int64_t deviation3 = apts - is->seek_pos;
//
//                    if (deviation2 > -100 * 1000 && deviation3 < 0) {
//                        break;
//                    } else {
//                        av_usleep(20 * 1000);
//                    }
//                    now = av_gettime_relative() / 1000;
//                    if ((now - is->accurate_seek_start_time) > ffp->accurate_seek_timeout) {
//                        break;
//                    }
//                }

                if ((now - is->accurate_seek_start_time) <= ffp->accurate_seek_timeout) {
                    return 1;  // drop some old frame when do accurate seek
                } else {
                    video_accurate_seek_fail = 2;  // if KEY_FRAME interval too big, disable accurate seek
                }
            } else {
                if (video_seek_pos == is->seek_pos) {
                    int dropped = is->drop_vframe_count;
                    is->drop_vframe_count = 0;
                    
                    SDL_LockMutex(is->accurate_seek_mutex);
                    is->video_accurate_seek_req = 0;
                    SDL_CondSignal(is->audio_accurate_seek_cond);
                    
                    if (video_seek_pos == is->seek_pos && is->audio_accurate_seek_req && !is->abort_request) {
                        av_log(NULL, AV_LOG_INFO, "video accurate_seek is ok, drop frame=%d, target diff=%0.3f, waiting audio\n", dropped, is->seek_pos/1000000.0 - pts);
                        SDL_CondWaitTimeout(is->video_accurate_seek_cond, is->accurate_seek_mutex, ffp->accurate_seek_timeout);
                    } else {
                        av_log(NULL, AV_LOG_INFO, "accurate_seek is ok, video drop frame=%d, target diff=%0.3f\n", dropped, is->seek_pos/1000000.0 - pts);
                        ffp_calculate_accurate_seek_drop_diff(ffp);
                        ffp_notify_msg2(ffp, FFP_MSG_ACCURATE_SEEK_COMPLETE, (int)(pts * 1000));
                    }
                    
                    if (video_seek_pos != is->seek_pos && !is->abort_request) {
                        av_log(NULL, AV_LOG_INFO, "new seek is trigger, continue drop video, is->seek_pos=%0.3f, pts=%0.3f\n", is->seek_pos/1000000.0, pts);
                        is->video_accurate_seek_req = 1;
                        SDL_UnlockMutex(is->accurate_seek_mutex);
                        return 1;
                    }
                    
                    SDL_UnlockMutex(is->accurate_seek_mutex);
                }
            }
        } else {
            video_accurate_seek_fail = 1;
        }

        if (video_accurate_seek_fail) {
            int dropped = is->drop_vframe_count;
            if (video_accurate_seek_fail == 2) {
                av_log(NULL, AV_LOG_WARNING, "video accurate_seek is timeout, drop frame=%d, pts=%lf\n", dropped, pts);
            } else {
                if (is->accurate_seek_start_time > 0) {
                    av_log(NULL, AV_LOG_INFO, "video accurate_seek is error, drop frame=%d, pts=%lf\n", dropped, pts);
                } else {
                    av_log(NULL, AV_LOG_INFO, "video accurate_seek is skipped,pts=%lf\n", pts);
                }
            }
            is->drop_vframe_count = 0;
            SDL_LockMutex(is->accurate_seek_mutex);
            is->video_accurate_seek_req = 0;
            SDL_CondSignal(is->audio_accurate_seek_cond);
            
            if (is->audio_accurate_seek_req && !is->abort_request) {
                SDL_CondWaitTimeout(is->video_accurate_seek_cond, is->accurate_seek_mutex, ffp->accurate_seek_timeout);
            } else {
                ffp_calculate_accurate_seek_drop_diff(ffp);
                if (!isnan(pts)) {
                    ffp_notify_msg2(ffp, FFP_MSG_ACCURATE_SEEK_COMPLETE, (int)(pts * 1000));
                } else {
                    ffp_notify_msg2(ffp, FFP_MSG_ACCURATE_SEEK_COMPLETE, 0);
                }
            }
            SDL_UnlockMutex(is->accurate_seek_mutex);
        }
        is->accurate_seek_start_time = 0;
        video_accurate_seek_fail = 0;
        is->accurate_seek_vframe_pts = 0;
    }

#if defined(DEBUG_SYNC)
    printf("frame_type=%c pts=%0.3f\n",
           av_get_picture_type_char(src_frame->pict_type), pts);
#endif

    monkey_log("will put frame, dropped vframe_count=%d, pts=%lf\n", is->drop_vframe_count, pts);
    
    if (!(vp = frame_queue_peek_writable(&is->pictq)))
        return -1;

    //软解时，根据上层指定的 overlay-format 进行格式转换；
    //硬解帧（VideoToolbox / MediaCodec）保留原始帧，由渲染器直接消费
    if (src_frame->format != AV_PIX_FMT_VIDEOTOOLBOX &&
        src_frame->format != AV_PIX_FMT_MEDIACODEC) {
        const AVFrame *outFrame = NULL;
        if (convert_frame_format(ffp->vout, src_frame, &outFrame)) {
            return -2;
        }
        src_frame = (AVFrame *)outFrame;
    }
    
    int cmp_w = src_frame->width;
    int cmp_h = src_frame->height;
    int disp_w = src_frame->width;
    int disp_h = src_frame->height;
    
#if IS_TILEGRID_HEIC_ENABLED
    /* HEIC tile-grid: decode 输出是每个 tile 的独立 AVFrame，
     * 但 overlay 应当承载整张 canvas；将 tile 的宽高改写为 canvas 宽高
     * 以避免 alloc_picture 在 tile 切换时反复重建 overlay。
     */
    /* cmp_w/h: buffer/canvas size that drives alloc_picture (tile-grid uses the
       padded canvas). disp_w/h: display size the renderer scales to (SDL_VoutOverlay->w/h
       before the hoist; tile-grid uses the grid's display dims, not the padded canvas). */
    if (src_frame->opaque_ref &&
        src_frame->opaque_ref->size >= (int)sizeof(FSTileGridMetadata)) {
        FSTileGridMetadata *tmeta = (FSTileGridMetadata *)src_frame->opaque_ref->data;
        if (tmeta->nb_tiles > 0 && tmeta->canvas_w > 0 && tmeta->canvas_h > 0) {
            cmp_w  = tmeta->canvas_w;
            cmp_h  = tmeta->canvas_h;
            disp_w = tmeta->w;
            disp_h = tmeta->h;
        }
    }
#endif
    
    /* alloc or resize hardware picture buffer */
    if (!vp->bmp || !vp->allocated ||
        vp->width  != cmp_w ||
        vp->height != cmp_h ||
        vp->format != src_frame->format) {

        vp->allocated = 0;
        vp->width = cmp_w;
        vp->height = cmp_h;
        vp->format = src_frame->format;

        /* the allocation must be done in the main thread to avoid
           locking problems. */
        if (src_frame->format == AV_PIX_FMT_YUV420P && src_frame->color_range == AVCOL_RANGE_JPEG) {
            alloc_picture(ffp, AV_PIX_FMT_YUVJ420P);
        } else {
            alloc_picture(ffp, src_frame->format);
        }

        if (is->videoq.abort_request)
            return -1;
    }

    /* Display dims carried to the renderer (formerly SDL_VoutOverlay->w/h),
       refreshed every frame like the overlay's func_fill_frame did. */
    // Report presentation geometry, not the padded allocation canvas. For HEIC
    // tile grids these differ; the UI uses this size to calculate its aspect ratio.
    // Also notify when only display geometry changes and the allocation is reused.
    if (vp->disp_w != disp_w || vp->disp_h != disp_h)
        ffp_notify_msg3(ffp, FFP_MSG_VIDEO_SIZE_CHANGED, disp_w, disp_h);
    vp->disp_w = disp_w;
    vp->disp_h = disp_h;
    
    /* if the frame is not skipped, then display it */
    if (vp->bmp) {
        /* get a pointer on the bitmap */
        SDL_VoutLockYUVOverlay(vp->bmp);

        // FIXME: set swscale options
        if (SDL_VoutFillFrameYUVOverlay(vp->bmp, src_frame) < 0) {
            av_log(NULL, AV_LOG_FATAL, "Cannot initialize the conversion context\n");
            return -3;
        }
#if IS_TILEGRID_HEIC_ENABLED
        /* HEIC tile-grid: 如果 overlay 还在累积 tile，不要 push 到渲染队列，
         * 保留 writable 槽位给下一个 tile 继续写入。
         */
        int isPending = SDL_VoutOverlay_IsTilePending(vp->bmp);

        /* update the bitmap content */
        SDL_VoutUnlockYUVOverlay(vp->bmp);

        if (isPending) {
            return 0;
        }
#else
        /* update the bitmap content */
        SDL_VoutUnlockYUVOverlay(vp->bmp);
#endif
        vp->pts = pts;
        vp->duration = duration;
        vp->pos = pos;
        vp->frame_serial = serial;
        vp->fps = ffp->stat.vfps_probe;
        vp->sar = av_guess_sample_aspect_ratio(is->ic, is->video_st, src_frame);
        ffp->stat.sar_num = vp->sar.num;
        ffp->stat.sar_den = vp->sar.den;
        
        av_frame_unref(vp->frame);
        if (av_frame_ref(vp->frame, src_frame) < 0)
            return -3;
        
        if (ffp->autorotate) {
            //fill video ratate degrees
            AVFrameSideData *sd = av_frame_get_side_data(src_frame, AV_FRAME_DATA_DISPLAYMATRIX);
            if (sd && sd->size >= 36) {
//                For example, if the jpeg contains exif information
//                and the rotation direction is included in the exif,
//                the displaymatrix will be set on the side_data of the frame when decoding.
//                However, when ffplay is used to play the image,
//                only the side data in the stream will be determined.
//                It does not check whether the frame also contains rotation information,
//                causing it to play in the wrong direction
                int32_t *displaymatrix = (int32_t *)sd->data;
                int degrees = get_degree_with_displaymatrix(displaymatrix);
                vp->auto_z_rotate_degrees = - degrees;
            } else {
                vp->auto_z_rotate_degrees = - ffp->vout->z_rotate_degrees;
            }
        }
        
        frame_queue_push(&is->pictq);
        /*
         paused player firstly,then seek stream,because frame queue is full,waiting readable slot;
         after seek file,flushed packet queue,step to display next frame,will buffet out frame queue,because the frame queue's serial is not equal videoq's serail.
         the frame which before seek will push to queue! cause send FFP_MSG_AFTER_SEEK_FIRST_FRAME ahead!
         */
        if (is->videoq.serial == serial) {
            if (!is->viddec.first_frame_decoded) {
                ALOGD("Video: first frame decoded\n");
                ffp_notify_msg1(ffp, FFP_MSG_VIDEO_DECODED_START);
                is->viddec.first_frame_pts = pts;
                is->viddec.first_frame_decoded_time = SDL_GetTickHR();
                __atomic_store_n(&is->viddec.first_frame_decoded, 1, memory_order_release);
            } else if (is->viddec.after_seek_frame) {
                int du = (int)(SDL_GetTickHR() - is->viddec.start_seek_time);
                is->viddec.after_seek_frame = 0;
                ffp_notify_msg2(ffp, FFP_MSG_AFTER_SEEK_FIRST_FRAME, du);
            }
        } else {
            ALOGD("push old video frame:%d\n",serial);
        }
    }
    return 0;
}


static int get_video_frame(FFPlayer *ffp, AVFrame *frame)
{
    VideoState *is = ffp->is;
    int got_picture;

    ffp_video_statistic_l(ffp);
    if ((got_picture = ffp_decoder_decode_frame(ffp, &is->viddec, frame, NULL)) < 0)
        return got_picture;

    if (got_picture) {
        double dpts = NAN;

        if (frame->pts != AV_NOPTS_VALUE)
            dpts = av_q2d(is->video_st->time_base) * frame->pts;

        frame->sample_aspect_ratio = av_guess_sample_aspect_ratio(is->ic, is->video_st, frame);

        if (!is->step_on_seeking && (ffp->framedrop > 0 || (ffp->framedrop && ffp_get_master_sync_type(is) != AV_SYNC_VIDEO_MASTER))) {
            ffp->stat.decode_frame_count++;
            if (frame->pts != AV_NOPTS_VALUE) {
                double diff = dpts - ffp_get_master_clock_with_delay(is);
                if (!isnan(diff) && fabs(diff) < AV_NOSYNC_THRESHOLD &&
                    diff - is->frame_last_filter_delay < 0 &&
                    is->viddec.pkt_serial == is->vidclk.clock_serial &&
                    is->videoq.nb_packets) {
                    is->frame_drops_early++;
                    is->continuous_frame_drops_early++;
                    if (is->continuous_frame_drops_early > ffp->framedrop) {
                        is->continuous_frame_drops_early = 0;
                    } else {
                        ffp->stat.drop_frame_count++;
                        ffp->stat.drop_frame_rate = (float)(ffp->stat.drop_frame_count) / (float)(ffp->stat.decode_frame_count);
                        av_frame_unref(frame);
                        got_picture = 0;
                    }
                }
            }
        }
    }

    return got_picture;
}


int ffp_on_video_picture_output(FFPlayer *ffp, AVFrame *frame, AVRational tb, AVRational frame_rate, void *opaque)
{
    VideoState *is = (VideoState *)opaque;
    FrameData *fd;
    double pts, duration;

#if IS_FFMPEG_6
    fd = frame->opaque_ref ? (FrameData*)frame->opaque_ref->data : NULL;
    int64_t pos = fd ? fd->pkt_pos : -1;
#else
    int64_t pos = frame->pkt_pos;
#endif
    duration = (frame_rate.num && frame_rate.den ? av_q2d((AVRational){frame_rate.den, frame_rate.num}) : 0);
    pts = (frame->pts == AV_NOPTS_VALUE) ? NAN : frame->pts * av_q2d(tb);

    return queue_picture(ffp, frame, pts, duration, pos, is->viddec.pkt_serial);
}

static int ffplay_video_thread(void *arg)
{
    FFPlayer *ffp = (FFPlayer *)arg;
    VideoState *is = ffp->is;
    AVFrame *frame = av_frame_alloc();
    int ret = 0;
    int convert_frame_count = 0;
    AVRational tb = {0, 0};
    AVRational frame_rate = {0, 0};
#if CONFIG_VIDEO_AVFILTER
    FFVideoFilterContext *vf_ctx = NULL;
#endif

    if (!frame) {
        return AVERROR(ENOMEM);
    }

    for (;;) {
        ret = get_video_frame(ffp, frame);
        if (ret < 0)
            goto the_end;
        if (!ret)
            continue;
        
        if (is->video_st) {
            tb = is->video_st->time_base;
            frame_rate = av_guess_frame_rate(is->ic, is->video_st, NULL);
        }
#if CONFIG_VIDEO_AVFILTER
        ret = ffp_video_filter_process(ffp, &vf_ctx, frame, &frame_rate, &tb);
#else
        ret = ffp_on_video_picture_output(ffp, frame, tb, frame_rate, is);
        av_frame_unref(frame);
#endif
        if (ret < 0)
            goto the_end;
    }

 the_end:
#if CONFIG_VIDEO_AVFILTER
    ffp_video_filter_free(&vf_ctx);
#endif
    av_log(NULL, AV_LOG_INFO, "convert image convert_frame_count = %d,err = %d\n", convert_frame_count, ret);
    av_frame_free(&frame);
    return ret;
}

int ffp_video_thread_run(void *arg)
{
    FFPlayer *ffp = (FFPlayer *)arg;
    int       ret = 0;

    if (ffp->node_vdec) {
        ret = ffpipenode_run_sync(ffp->node_vdec);
    }
    return ret;
}


int ffp_video_refresh_thread(void *arg)
{
    FFPlayer *ffp = arg;
    VideoState *is = ffp->is;
    double remaining_time = 0.0;
    while (!is->abort_request) {
        if (remaining_time > 0.0)
            av_usleep((int)(int64_t)(remaining_time * 1000000.0));
        remaining_time = REFRESH_RATE;
        if (is->show_mode != SHOW_MODE_NONE && (!is->paused || is->force_refresh || is->step_on_seeking || is->force_refresh_sub_changed || is->force_refresh_pic))
            video_refresh(ffp, &remaining_time);
    }
    //clean GLView's attach,because the attach retained sub_overlay;
    //otherwise sub_overlay will be free in main thread!
    SDL_VoutDisplayYUVOverlay(ffp->vout, NULL, NULL);
    ff_sub_desctoy_objs(is->ffSub);
    return 0;
}

int ffp_video_thread(FFPlayer *ffp)
{
    return ffplay_video_thread(ffp);
}

