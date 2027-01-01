/*
 * ff_ffplay_audio.c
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
#include "libavutil/avstring.h"
#include "libavutil/mem.h"
#include "libavutil/samplefmt.h"
#include "libavutil/time.h"
#include "libswresample/swresample.h"
#include "ijksdl/ijksdl_log.h"
#include "ff_ffplay_debug.h"
#include "ff_frame_queue.h"
#include "ff_packet_list.h"
#include "ff_recorder.h"
#if defined(__ANDROID__)
#include "ijksoundtouch/ijksoundtouch_wrap.h"
#endif

#if CONFIG_AUDIO_AVFILTER
static inline
int cmp_audio_fmts(enum AVSampleFormat fmt1, int64_t channel_count1,
                   enum AVSampleFormat fmt2, int64_t channel_count2)
{
    /* If channel count == 1, planar and non-planar formats are the same */
    if (channel_count1 == 1 && channel_count2 == 1)
        return av_get_packed_sample_fmt(fmt1) != av_get_packed_sample_fmt(fmt2);
    else
        return channel_count1 != channel_count2 || fmt1 != fmt2;
}

#endif

int ffp_audio_thread(void *arg)
{
    FFPlayer *ffp = arg;
    VideoState *is = ffp->is;
    AVFrame *frame = av_frame_alloc();
    Frame *af;
#if CONFIG_AUDIO_AVFILTER
    int last_serial = -1;
    int reconfigure;
#endif
    int got_frame = 0;
    AVRational tb;
    int ret = 0;
    int audio_accurate_seek_fail = 0;
    double frame_pts = 0;
    double audio_clock = 0;
    int64_t now = 0;
    double samples_duration = 0;
    
    if (!frame)
        return AVERROR(ENOMEM);

    do {
        ffp_audio_statistic_l(ffp);
        if ((got_frame = ffp_decoder_decode_frame(ffp, &is->auddec, frame, NULL)) < 0)
            goto the_end;
        if (got_frame) {
                tb = (AVRational){1, frame->sample_rate};
                monkey_log("decoder audio frame: %0.2f\n", frame->pts * av_q2d(tb));
                if (ffp->enable_accurate_seek && is->audio_accurate_seek_req && !is->seek_req) {
                    frame_pts = (frame->pts == AV_NOPTS_VALUE) ? NAN : frame->pts * av_q2d(tb);
                    now = av_gettime_relative() / 1000;
                    if (!isnan(frame_pts)) {
                        int64_t audio_seek_pos = is->seek_pos;
                        samples_duration = (double) frame->nb_samples / frame->sample_rate;
                        audio_clock = frame_pts + samples_duration;
                        is->accurate_seek_aframe_pts = audio_clock * 1000 * 1000;
                        int64_t deviation = is->seek_pos - (int64_t)(audio_clock * 1000 * 1000);
                        double audio_delay = is->audio_st ? ffp_get_clock_extral_delay(&is->audclk) : 0;
                        if (deviation > MAX_DEVIATION) {
                            /*
                             fix fast rewind and fast forward continually,however accurate seek may not ended,cause accurate seek timeout.
                             */
                            int force_reset_accurate_seek_time = 0;
                            if (is->drop_aframe_serial != is->audioq.serial) {
                                force_reset_accurate_seek_time = 1;
                                is->drop_aframe_serial = is->audioq.serial;
                            }
                            if (is->drop_aframe_count == 0 || force_reset_accurate_seek_time) {
                                SDL_LockMutex(is->accurate_seek_mutex);
                                is->drop_aframe_count = 0;
                                if (force_reset_accurate_seek_time) {
                                    is->accurate_seek_start_time = now;
                                    av_log(NULL, AV_LOG_INFO,"audio force reset accurate_seek time\n");
                                } else if (is->accurate_seek_start_time <= 0 && (is->video_stream < 0 || is->video_accurate_seek_req)) {
                                    is->accurate_seek_start_time = now;
                                }
                                SDL_UnlockMutex(is->accurate_seek_mutex);
                                
                                int64_t delta = is->seek_pos - frame_pts * 1000 * 1000 - MAX_DEVIATION;
                                double fps = 1.0 / samples_duration;
                                int need_drop = ceil(delta * fps / 1000 / 1000);
                                
                                av_log(NULL, AV_LOG_INFO, "audio accurate_seek start, target_pos=%0.3f, audio_clock=%0.3f, delay:%0.3f, estimate drop=%d, is->accurate_seek_start_time=%lld\n", is->seek_pos/1000000.0, audio_clock, audio_delay, need_drop, is->accurate_seek_start_time);
                            }
                            is->drop_aframe_count++;
                            /*
                             decode audio stream is faster, audio accurate seek finished in a flash.
                             some video stream decode is slow, accurate seek maybe timeout, thus video picture display in a flash, because video clock is later, so dropping frames need keep a safe distance.
                             */
                            while (audio_delay == 0 && is->video_accurate_seek_req && !is->abort_request) {
                                int64_t vpts = is->accurate_seek_vframe_pts;
                                int64_t deviation2 = vpts - audio_clock * 1000 * 1000;
                                int64_t deviation3 = vpts - is->seek_pos;
                                //video is behind audio grather than 1s;
                                if (deviation2 > -1000 * 1000 && deviation3 < 0) {
                                    break;
                                } else {
                                    av_log(NULL, AV_LOG_INFO, "audio accurate_seek waiting video\n");
                                    av_usleep(20 * 1000);
                                }
                                now = av_gettime_relative() / 1000;
                                if ((now - is->accurate_seek_start_time) > ffp->accurate_seek_timeout) {
                                    break;
                                }
                            }
                            
                            now = av_gettime_relative() / 1000;
                            if ((now - is->accurate_seek_start_time) <= ffp->accurate_seek_timeout) {
                                av_frame_unref(frame);
                                continue;  //continue drop more old frame
                            } else {
                                audio_accurate_seek_fail = 2;
                            }
                        } else {
                            int dropped = is->drop_aframe_count;
                            is->drop_aframe_count = 0;
                            
                            SDL_LockMutex(is->accurate_seek_mutex);
                            is->audio_accurate_seek_req = 0;
                            SDL_CondSignal(is->video_accurate_seek_cond);
                            
                            if (audio_seek_pos == is->seek_pos && is->video_accurate_seek_req && !is->abort_request) {
                                if (audio_seek_pos == is->seek_pos) {
                                    av_log(NULL, AV_LOG_INFO, "audio accurate_seek is ok, drop frame=%d, target diff=%0.3f, waitting video\n", dropped, is->seek_pos/1000000.0 - audio_clock);
                                }
                                SDL_CondWaitTimeout(is->audio_accurate_seek_cond, is->accurate_seek_mutex, ffp->accurate_seek_timeout);
                            } else {
                                av_log(NULL, AV_LOG_INFO, "accurate_seek is ok, audio drop frame=%d, target diff=%0.3f\n", dropped, is->seek_pos/1000000.0 - audio_clock);
                                ffp_calculate_accurate_seek_drop_diff(ffp);
                                ffp_notify_msg2(ffp, FFP_MSG_ACCURATE_SEEK_COMPLETE, (int)(audio_clock * 1000));
                            }
                            
                            if (audio_seek_pos != is->seek_pos && !is->abort_request) {
                                av_log(NULL, AV_LOG_INFO, "new seek is trigger, continue drop audio, is->seek_pos=%0.3f, audio_clock=%0.3f\n", is->seek_pos/1000000.0, audio_clock);
                                is->audio_accurate_seek_req = 1;
                                SDL_UnlockMutex(is->accurate_seek_mutex);
                                av_frame_unref(frame);
                                continue;
                            }
                            SDL_UnlockMutex(is->accurate_seek_mutex);
                        }
                    } else {
                        audio_accurate_seek_fail = 1;
                    }
                    if (audio_accurate_seek_fail) {
                        int dropped = is->drop_aframe_count;
                        is->drop_aframe_count = 0;
                        if (audio_accurate_seek_fail == 2) {
                            av_log(NULL, AV_LOG_WARNING, "audio accurate_seek is timeout, drop frame=%d, audio_clock=%lf\n", dropped, audio_clock);
                        } else {
                            if (is->accurate_seek_start_time > 0) {
                                av_log(NULL, AV_LOG_INFO, "audio accurate_seek is error, drop frame=%d, audio_clock=%lf\n", dropped, audio_clock);
                            } else {
                                av_log(NULL, AV_LOG_INFO, "audio accurate_seek is skipped, audio_clock=%lf\n", audio_clock);
                            }
                        }
                        SDL_LockMutex(is->accurate_seek_mutex);
                        is->audio_accurate_seek_req = 0;
                        SDL_CondSignal(is->video_accurate_seek_cond);
                        if (is->video_accurate_seek_req && !is->abort_request) {
                            SDL_CondWaitTimeout(is->audio_accurate_seek_cond, is->accurate_seek_mutex, ffp->accurate_seek_timeout);
                        } else {
                            ffp_calculate_accurate_seek_drop_diff(ffp);
                            ffp_notify_msg2(ffp, FFP_MSG_ACCURATE_SEEK_COMPLETE, (int)(audio_clock * 1000));
                        }
                        SDL_UnlockMutex(is->accurate_seek_mutex);
                    }
                    is->accurate_seek_start_time = 0;
                    audio_accurate_seek_fail = 0;
                }

#if CONFIG_AUDIO_AVFILTER
            reconfigure =
                cmp_audio_fmts(is->audio_filter_src.fmt, is->audio_filter_src.ch_layout.nb_channels,
                               frame->format, frame->ch_layout.nb_channels)    ||
                av_channel_layout_compare(&is->audio_filter_src.ch_layout, &frame->ch_layout) ||
                is->audio_filter_src.freq           != frame->sample_rate ||
                is->auddec.pkt_serial               != last_serial;

                if (reconfigure) {
                    SDL_LockMutex(ffp->af_mutex);
                    ffp->af_changed = 0;
                    char buf1[1024], buf2[1024];
                    av_channel_layout_describe(&is->audio_filter_src.ch_layout, buf1, sizeof(buf1));
                    av_channel_layout_describe(&frame->ch_layout, buf2, sizeof(buf2));
                    av_log(NULL, AV_LOG_DEBUG,
                           "Audio frame changed from rate:%d ch:%d fmt:%s layout:%s serial:%d to rate:%d ch:%d fmt:%s layout:%s serial:%d\n",
                           is->audio_filter_src.freq, is->audio_filter_src.ch_layout.nb_channels, av_get_sample_fmt_name(is->audio_filter_src.fmt), buf1, last_serial,
                           frame->sample_rate, frame->ch_layout.nb_channels, av_get_sample_fmt_name(frame->format), buf2, is->auddec.pkt_serial);
                    
                    is->audio_filter_src.fmt            = frame->format;
                    ret = av_channel_layout_copy(&is->audio_filter_src.ch_layout, &frame->ch_layout);
                    if (ret < 0)
                        goto the_end;
                    is->audio_filter_src.freq           = frame->sample_rate;
                    last_serial                         = is->auddec.pkt_serial;

                    if ((ret = ffp_configure_audio_filters(ffp, ffp->afilters, 1)) < 0) {
                        SDL_UnlockMutex(ffp->af_mutex);
                        goto the_end;
                    }
                    SDL_UnlockMutex(ffp->af_mutex);
                }

            if ((ret = av_buffersrc_add_frame(is->in_audio_filter, frame)) < 0)
                goto the_end;

            while ((ret = av_buffersink_get_frame_flags(is->out_audio_filter, frame, 0)) >= 0) {
                tb = av_buffersink_get_time_base(is->out_audio_filter);
#endif
                if (!(af = frame_queue_peek_writable(&is->sampq)))
                    goto the_end;
#if IS_FFMPEG_6
                FrameData *fd = frame->opaque_ref ? (FrameData*)frame->opaque_ref->data : NULL;
                af->pos = fd ? fd->pkt_pos : -1;
#else
                af->pos = frame->pkt_pos;
#endif
                af->pts = (frame->pts == AV_NOPTS_VALUE) ? NAN : frame->pts * av_q2d(tb);
                af->frame_serial = is->auddec.pkt_serial;
                af->duration = av_q2d((AVRational){frame->nb_samples, frame->sample_rate});

                av_frame_move_ref(af->frame, frame);
                frame_queue_push(&is->sampq);
                if (is->audioq.serial != af->frame_serial) {
                    ALOGD("push old audio frame:%d\n",af->frame_serial);
                }
#if CONFIG_AUDIO_AVFILTER
                if (is->audioq.serial != is->auddec.pkt_serial)
                    break;
            }
            if (ret == AVERROR_EOF)
                is->auddec.finished = is->auddec.pkt_serial;
#endif
        }
    } while (ret >= 0 || ret == AVERROR(EAGAIN) || ret == AVERROR_EOF);
 the_end:
#if CONFIG_AUDIO_AVFILTER
    avfilter_graph_free(&is->agraph);
#endif
    av_frame_free(&frame);
    return ret;
}


/* copy samples for viewing in editor window */
void ffp_update_sample_display(FFPlayer *ffp, uint8_t *samples, int samples_size)
{
    VideoState *is = ffp->is;
    //flush
    if (samples_size == -1) {
        is->sample_array_index = 0;
        if (ffp->audio_samples_callback) {
            ffp->audio_samples_callback(ffp->inject_opaque,
                                        NULL,
                                        -1,
                                        is->audio_src.freq,
                                        is->audio_src.ch_layout.nb_channels
                                        );
        }
        return;
    }
    
    //以下计算以 2 bytes（int16_t) 为单位
    int size, len;
    size = samples_size / sizeof(int16_t);
    while (size > 0) {
        len = SAMPLE_ARRAY_SIZE - is->sample_array_index;
        if (len > size)
            len = size;
        memcpy(is->sample_array + is->sample_array_index, samples, len * sizeof(int16_t));
        samples += len * sizeof(int16_t);
        is->sample_array_index += len;
        if (is->sample_array_index >= SAMPLE_ARRAY_SIZE)
            is->sample_array_index = 0;
        size -= len;
    }

    //以下计算以 byte（int8_t) 为单位
    if (ffp->audio_samples_callback) {
        int windowSize = 2048;
        int i = 0;
        for (; i < (is->sample_array_index * 2) / windowSize; i++) {
            ffp->audio_samples_callback(
                                        ffp->inject_opaque,
                                        (int16_t*)((int8_t*)is->sample_array + i * windowSize),
                                        windowSize,
                                        is->audio_tgt.freq,
                                        is->audio_src.ch_layout.nb_channels
                                        );
        }
        if (i > 0) {
            memcpy(is->sample_array, (int8_t*)is->sample_array + windowSize * i, is->sample_array_index * 2 - windowSize * i);
            is->sample_array_index -= (windowSize * i) / 2;
        }
    }
}

/* return the wanted number of samples to get better sync if sync_type is video
 * or external master clock */
static int synchronize_audio(VideoState *is, int nb_samples)
{
    int wanted_nb_samples = nb_samples;

    /* if not master, then we try to remove or add samples to correct the clock */
    if (ffp_get_master_sync_type(is) != AV_SYNC_AUDIO_MASTER) {
        double diff, avg_diff;
        int min_nb_samples, max_nb_samples;

        diff = ffp_get_clock_with_delay(&is->audclk) - ffp_get_master_clock_with_delay(is);

        if (!isnan(diff) && fabs(diff) < AV_NOSYNC_THRESHOLD) {
            is->audio_diff_cum = diff + is->audio_diff_avg_coef * is->audio_diff_cum;
            if (is->audio_diff_avg_count < AUDIO_DIFF_AVG_NB) {
                /* not enough measures to have a correct estimate */
                is->audio_diff_avg_count++;
            } else {
                /* estimate the A-V difference */
                avg_diff = is->audio_diff_cum * (1.0 - is->audio_diff_avg_coef);

                if (fabs(avg_diff) >= is->audio_diff_threshold) {
                    wanted_nb_samples = nb_samples + (int)(diff * is->audio_src.freq);
                    min_nb_samples = ((nb_samples * (100 - SAMPLE_CORRECTION_PERCENT_MAX) / 100));
                    max_nb_samples = ((nb_samples * (100 + SAMPLE_CORRECTION_PERCENT_MAX) / 100));
                    wanted_nb_samples = av_clip(wanted_nb_samples, min_nb_samples, max_nb_samples);
                }
                av_log(NULL, AV_LOG_TRACE, "diff=%f adiff=%f sample_diff=%d apts=%0.3f %f\n",
                        diff, avg_diff, wanted_nb_samples - nb_samples,
                        is->audio_clock, is->audio_diff_threshold);
            }
        } else {
            /* too big difference : may be initial PTS errors, so
               reset A-V filter */
            is->audio_diff_avg_count = 0;
            is->audio_diff_cum       = 0;
        }
    }

    return wanted_nb_samples;
}

/**
 * Decode one audio frame and return its uncompressed size.
 *
 * The processed audio frame is decoded, converted if required, and
 * stored in is->audio_buf, with size in bytes given by the return
 * value.
 */
static int audio_decode_frame(FFPlayer *ffp)
{
    VideoState *is = ffp->is;
    int data_size, resampled_data_size;
    av_unused double audio_clock0;
    int wanted_nb_samples;
    Frame *af;
#if defined(__ANDROID__)
    int translate_time = 1;
#endif

    if (is->paused)
        return -1;

    if (ffp->sync_av_start &&                       /* sync enabled */
        is->video_st &&                             /* has video stream */
        !__atomic_load_n(&is->viddec.first_frame_decoded, memory_order_acquire) && /* not hot */
        is->viddec.finished != is->videoq.serial) { /* not finished */
        /* waiting for first video frame */
        Uint64 now = SDL_GetTickHR();
        if (now < is->viddec.first_frame_decoded_time ||
            now > is->viddec.first_frame_decoded_time + 2000) {
            __atomic_store_n(&is->viddec.first_frame_decoded, 1, memory_order_release);
        } else {
            /* video pipeline is not ready yet */
            return -1;
        }
    }
    int live_audio_skip_count = 0;
    Uint64 live_skip_start_ms = 0;
reload:
    do {
#if defined(_WIN32) || defined(__APPLE__)
        while (frame_queue_nb_remaining(&is->sampq) == 0) {
            if ((av_gettime_relative() - ffp->audio_callback_time) > 1000000LL * is->audio_hw_buf_size / is->audio_tgt.bytes_per_sec / 2)
                return -1;
            av_usleep (1000);
        }
#endif
        if (!(af = frame_queue_peek_readable(&is->sampq)))
            return -1;
        frame_queue_next(&is->sampq);
        //skip old audio frames.
    } while (af->frame_serial != is->audioq.serial);

    if (ffp->infinite_buffer && ffp->sync_av_start &&
        !is->auddec.first_frame_decoded && is->video_st &&
        __atomic_load_n(&is->viddec.first_frame_decoded, memory_order_acquire) &&
        !isnan(is->viddec.first_frame_pts) && !isnan(af->pts) &&
        is->auddec.finished != is->audioq.serial) {
        double frame_dur = (af->frame->sample_rate > 0)
            ? (double)af->frame->nb_samples / af->frame->sample_rate
            : 0.0;
        double behind = is->viddec.first_frame_pts - (af->pts + frame_dur);
        if (behind > 0.0 && behind < AV_NOSYNC_THRESHOLD && live_audio_skip_count < 250) {
            if (!live_skip_start_ms)
                live_skip_start_ms = SDL_GetTickHR();
            if (SDL_GetTickHR() - live_skip_start_ms <= 200) {
                live_audio_skip_count++;
                goto reload;
            }
        }
    }
    if (live_audio_skip_count > 0) {
        ALOGI("live av start align: dropped %d pre-video audio frames (audio_pts=%.3f, video_pts=%.3f)\n",
              live_audio_skip_count, af->pts, is->viddec.first_frame_pts);
    }
    
    if (frame_queue_nb_remaining(&is->sampq) > 1) {
        Frame *next_af = frame_queue_peek_next(&is->sampq);
        int delta = 0;
        if (next_af->pts > 0 && af->pts > 0) {
            if (next_af->pts > af->pts) {
                delta = (int)(next_af->pts / af->pts);
            } else {
                delta = (int)(af->pts / next_af->pts);
            }
        }
        if (delta > 1000) {
            ffp_notify_msg2(ffp, FFP_MSG_WARNING, SALTATION_RETURN_VALUE);
        }
    }
    
    data_size = av_samples_get_buffer_size(NULL, af->frame->ch_layout.nb_channels,
                                           af->frame->nb_samples,
                                           af->frame->format, 1);
    
    wanted_nb_samples = synchronize_audio(is, af->frame->nb_samples);

    if (af->frame->format        != is->audio_src.fmt            ||
        av_channel_layout_compare(&af->frame->ch_layout, &is->audio_src.ch_layout) ||
        af->frame->sample_rate   != is->audio_src.freq           ||
        (wanted_nb_samples       != af->frame->nb_samples && !is->swr_ctx)) {
        AVDictionary *swr_opts = NULL;
        swr_free(&is->swr_ctx);
        int ret = swr_alloc_set_opts2(&is->swr_ctx,
                            &is->audio_tgt.ch_layout, is->audio_tgt.fmt, is->audio_tgt.freq,
                            &af->frame->ch_layout, af->frame->format, af->frame->sample_rate,
                            0, NULL);
        if (ret < 0) {
            av_log(NULL, AV_LOG_ERROR,
                   "swr_alloc_set_opts2 failed!\n");
            return -1;
        }
        av_dict_copy(&swr_opts, ffp->swr_opts, 0);
        
        if (af->frame->ch_layout.order == AV_CHANNEL_ORDER_NATIVE &&
            af->frame->ch_layout.nb_channels == 6 &&
            af->frame->ch_layout.u.mask & AV_CH_LAYOUT_5POINT1_BACK) {
            av_opt_set_double(is->swr_ctx, "center_mix_level", ffp->preset_5_1_center_mix_level, 0);
        }
        
        av_opt_set_dict(is->swr_ctx, &swr_opts);
        av_dict_free(&swr_opts);

        if (swr_init(is->swr_ctx) < 0) {
            av_log(NULL, AV_LOG_ERROR,
                   "Cannot create sample rate converter for conversion of %d Hz %s %d channels to %d Hz %s %d channels!\n",
                    af->frame->sample_rate, av_get_sample_fmt_name(af->frame->format), af->frame->ch_layout.nb_channels,
                    is->audio_tgt.freq, av_get_sample_fmt_name(is->audio_tgt.fmt), is->audio_tgt.ch_layout.nb_channels);
            swr_free(&is->swr_ctx);
            return -1;
        }
        
        if (av_channel_layout_copy(&is->audio_src.ch_layout, &af->frame->ch_layout) < 0)
            return -1;
        is->audio_src.freq = af->frame->sample_rate;
        is->audio_src.fmt = af->frame->format;
    }

    if (is->swr_ctx) {
        const uint8_t **in = (const uint8_t **)af->frame->extended_data;
        uint8_t **out = &is->audio_buf1;
        int out_count = (int)((int64_t)wanted_nb_samples * is->audio_tgt.freq / af->frame->sample_rate + 256);
        int out_size  = av_samples_get_buffer_size(NULL, is->audio_tgt.ch_layout.nb_channels, out_count, is->audio_tgt.fmt, 0);
        int len2;
        if (out_size < 0) {
            av_log(NULL, AV_LOG_ERROR, "av_samples_get_buffer_size() failed\n");
            return -1;
        }
        if (wanted_nb_samples != af->frame->nb_samples) {
            if (swr_set_compensation(is->swr_ctx, (wanted_nb_samples - af->frame->nb_samples) * is->audio_tgt.freq / af->frame->sample_rate,
                                        wanted_nb_samples * is->audio_tgt.freq / af->frame->sample_rate) < 0) {
                av_log(NULL, AV_LOG_ERROR, "swr_set_compensation() failed\n");
                return -1;
            }
        }
        av_fast_malloc(&is->audio_buf1, &is->audio_buf1_size, out_size);

        if (!is->audio_buf1)
            return AVERROR(ENOMEM);
        len2 = swr_convert(is->swr_ctx, out, out_count, in, af->frame->nb_samples);
        if (len2 < 0) {
            av_log(NULL, AV_LOG_ERROR, "swr_convert() failed\n");
            return -1;
        }
        if (len2 == out_count) {
            av_log(NULL, AV_LOG_WARNING, "audio buffer is probably too small\n");
            if (swr_init(is->swr_ctx) < 0)
                swr_free(&is->swr_ctx);
        }
        is->audio_buf = is->audio_buf1;
        int bytes_per_sample = av_get_bytes_per_sample(is->audio_tgt.fmt);
        resampled_data_size = len2 * is->audio_tgt.ch_layout.nb_channels * bytes_per_sample;
#if defined(__ANDROID__)
        if (ffp->soundtouch_enable && ffp->pf_playback_rate != 1.0f && !is->abort_request) {
            av_fast_malloc(&is->audio_new_buf, &is->audio_new_buf_size, out_size * translate_time);
            for (int i = 0; i < (resampled_data_size / 2); i++)
            {
                is->audio_new_buf[i] = (is->audio_buf1[i * 2] | (is->audio_buf1[i * 2 + 1] << 8));
            }

            int ret_len = ijk_soundtouch_translate(is->handle, is->audio_new_buf, (float)(ffp->pf_playback_rate), (float)(1.0f/ffp->pf_playback_rate),
                    resampled_data_size / 2, bytes_per_sample, is->audio_tgt.ch_layout.nb_channels, af->frame->sample_rate);
            if (ret_len > 0) {
                is->audio_buf = (uint8_t*)is->audio_new_buf;
                resampled_data_size = ret_len;
            } else {
                translate_time++;
                goto reload;
            }
        }
#endif
    } else {
        is->audio_buf = af->frame->data[0];
        resampled_data_size = data_size;
    }
    
    audio_clock0 = is->audio_clock;
    /* update the audio clock with the pts */
    if (!isnan(af->pts))
        is->audio_clock = af->pts + (double) af->frame->nb_samples / af->frame->sample_rate;
    else
        is->audio_clock = NAN;
    is->audio_clock_serial = af->frame_serial;
#ifdef FFP_SHOW_AUDIO_DELAY
    {
        static double last_clock;
        printf("audio: delay=%0.3f clock=%0.3f clock0=%0.3f\n",
               is->audio_clock - last_clock,
               is->audio_clock, audio_clock0);
        last_clock = is->audio_clock;
    }
#endif
    if (!is->auddec.first_frame_decoded) {
        ALOGD("avcodec/Audio: first frame decoded\n");
        ffp_notify_msg1(ffp, FFP_MSG_AUDIO_DECODED_START);
        is->auddec.first_frame_decoded_time = SDL_GetTickHR();
        is->auddec.first_frame_decoded = 1;
    }
    return resampled_data_size;
}

/* consume audio buffer */
double ffp_consume_audio_buffer(FFPlayer *ffp, double diff)
{
    VideoState *is = ffp->is;
    
    if (!ffp || !is) {
        return 0.0;
    }
    
    av_log(NULL, AV_LOG_DEBUG, "consume audio buffer:%0.3f\n", diff);
    
    const int sample = is->audio_tgt.bytes_per_sec / is->audio_tgt.freq;
    
    if (isnan(sample) || sample == 0) {
        return 0.0;
    }
    
    int len = diff * is->audio_tgt.bytes_per_sec;
    len = len / sample * sample;
    
    int audio_size, rest_len = 0;
    const int len_want = len;
    
    int gotFrame = 0;
    while (len > 0) {
        if (is->audio_buf_index >= is->audio_buf_size) {
            audio_size = audio_decode_frame(ffp);
            if (audio_size < 0) {
                /* if error, just output silence */
                is->audio_buf = NULL;
                is->audio_buf_size = SDL_AUDIO_MIN_BUFFER_SIZE / is->audio_tgt.frame_size * is->audio_tgt.frame_size;
            } else {
                gotFrame = 1;
                is->audio_buf_size = audio_size;
            }
            is->audio_buf_index = 0;
        }
        if (is->auddec.pkt_serial != is->audioq.serial) {
            is->audio_buf_index = is->audio_buf_size;
            gotFrame = 0;
            break;
        }
        rest_len = is->audio_buf_size - is->audio_buf_index;
        if (rest_len > len)
            rest_len = len;
        
        len -= rest_len;
        is->audio_buf_index += rest_len;
    }
    
    /* Let's assume the audio driver that is used by SDL has two periods. */
    if (!isnan(is->audio_clock)) {
        double pts = 0.0;
        if (!gotFrame && rest_len == 0) {
            if (!isnan(is->audclk.pts)) {
                //none audio frame,already used out. is->audio_clock is the lastest audio frame pts and audio_write_buf_size is audio_buf_size(512 = SDL_AUDIO_MIN_BUFFER_SIZE / is->audio_tgt.frame_size * is->audio_tgt.frame_size).
                //use last pts and increase by audio callback eated bytes.
                pts = is->audclk.pts + (double)(len_want) / is->audio_tgt.bytes_per_sec;
            }
        } else {
            int audio_write_buf_size = is->audio_buf_size - is->audio_buf_index;
            pts = is->audio_clock - (double)(audio_write_buf_size) / is->audio_tgt.bytes_per_sec - SDL_AoutGetLatencySeconds(ffp->aout);
        }
        
        ffp_set_clock_at(&is->audclk, pts, is->audio_clock_serial, ffp->audio_callback_time / 1000000.0);
        ffp_sync_clock_to_slave(&is->extclk, &is->audclk);
        
        //when use step play mode,we use video pts sync audio,so drop the behind audio.
        double video_pts = is->step ? is->vidclk.pts : ffp_get_clock_with_delay(&is->vidclk);
        if (!isnan(video_pts)) {
            //audio pts is behind,need fast forwad,otherwise cause video picture delay and not smoothly!
            double threshold = is->step ? AV_SYNC_THRESHOLD_MIN : AV_SYNC_THRESHOLD_MAX;
            double delta = video_pts - pts - ffp_get_clock_extral_delay(&is->audclk);
            if (delta > threshold) {
                av_log(NULL, AV_LOG_INFO, "audio is behind:%0.3f\n", delta);
                return delta;
            }
        }
        return 0.0;
    }
    return 0.0;
}

/* prepare a new audio buffer */
static void sdl_audio_callback(void *opaque, Uint8 *stream, int len)
{
    FFPlayer *ffp = opaque;
    if (!ffp) {
        return;
    }
    int audio_size, rest_len = 0;
    const int len_want = len;
    Uint8 *origin_stream = stream;
    VideoState *is = ffp->is;
    if (!is) {
        memset(stream, 0, len);
        return;
    }

    ffp->audio_callback_time = av_gettime_relative();

    if (ffp->pf_playback_rate_changed) {
        ffp->pf_playback_rate_changed = 0;
#if defined(__ANDROID__)
        if (!ffp->soundtouch_enable) {
            SDL_AoutSetPlaybackRate(ffp->aout, ffp->pf_playback_rate);
        }
#else
        SDL_AoutSetPlaybackRate(ffp->aout, ffp->pf_playback_rate);
#endif
    }
    if (ffp->pf_playback_volume_changed) {
        ffp->pf_playback_volume_changed = 0;
        SDL_AoutSetPlaybackVolume(ffp->aout, ffp->pf_playback_volume);
    }
    
    if (is->audio_accurate_seek_drop_diff > 0.0) {
        double drop_diff = is->audio_accurate_seek_drop_diff;
        is->audio_accurate_seek_drop_diff = 0.0;
        av_log(ffp, AV_LOG_INFO, "drop audio for after seek,diff:%0.3f\n", drop_diff);
        ffp_consume_audio_buffer(ffp, drop_diff);
    }

    /*
     #111 Fix B3: 音频迟开始(start-late：视频 0–20、音频 10–20)时，音频采样(pts 10+)会在呈现时间 0 就被
     输出，造成「全程有声 + 视频被跳变的 audclk 当从属时钟硬追而加速」。此处门控：当呈现时间(vidclk)
     尚未到达音频起始(音频流不覆盖当前 vidclk 位置)且音频内容在未来时，输出静音并直接返回——不消费
     audio_buf、不更新 audclk(保持 NaN)。于是 master 为 NaN→进度跟随 vidclk、compute_target_delay
     的 diff 为 NaN→视频自然 1x 播放；待 vidclk 推进到音频起始，门控打开，音频从起始出声、audclk 接管。
     仅 start-late 区间触发：音频已结束(end-early)因 auddec.finished 条件被排除；音频覆盖全程(end-late/
     正常对齐)因覆盖判断被排除。
     */
    if (!is->step && !is->audio_accurate_seek_req
        && is->video_st && is->audio_st
        && is->auddec.finished != is->audioq.serial) {
        //注意：不排除 step_on_seeking——seek 落到无音频区后、首帧视频显示前这段窗口
        //(step_on_seeking=1) 恰恰最需要门控静音，否则音频会在此漏出。
        //呈现位置参考：优先 vidclk；seek 刚完成、首帧视频未解出时 vidclk 仍为 NaN，
        //改用 extclk(seek 时已被设为目标位置、门控期间仅被 vidclk 同步)，避免该窗口漏出音频。
        double ref = ffp_get_clock(&is->vidclk);
        if (isnan(ref))
            ref = ffp_get_clock(&is->extclk);
        if (!isnan(ref)
            && !ffp_stream_covers_ts(is->audio_st, (int64_t)(ref * AV_TIME_BASE))) {
            double aclk = ffp_get_clock(&is->audclk);
            if (isnan(aclk) || aclk > ref) {
                memset(stream, 0, len);
                ffp_update_sample_display(ffp, NULL, -1);
                return;
            }
        }
    }

    int gotFrame = 0;
    while (len > 0) {
        if (is->audio_buf_index >= is->audio_buf_size) {
           audio_size = audio_decode_frame(ffp);
           if (audio_size < 0) {
                /* if error, just output silence */
               memset(stream, 0, len);
               is->audio_buf = NULL;
               is->audio_buf_size = 0;
               is->audio_buf_index = 0;
               break;
           } else {
               gotFrame = 1;
               is->audio_buf_size = audio_size;
               is->audio_buf_index = 0;
           }
        }
        if (is->auddec.pkt_serial != is->audioq.serial) {
            is->audio_buf_index = is->audio_buf_size;
            memset(stream, 0, len);
            // stream += len;
            // len = 0;
            SDL_AoutFlushAudio(ffp->aout);
            ffp_update_sample_display(ffp, NULL, -1);
            gotFrame = 0;
            break;
        }
        rest_len = is->audio_buf_size - is->audio_buf_index;
        if (rest_len > len)
            rest_len = len;
        if (!is->muted && is->audio_buf && is->audio_volume == SDL_MIX_MAXVOLUME) {
            memcpy(stream, (uint8_t *)is->audio_buf + is->audio_buf_index, rest_len);
            //give same data to upper.
            ffp_update_sample_display(ffp, is->audio_buf + is->audio_buf_index, rest_len);
        } else {
            memset(stream, 0, rest_len);
            if (!is->muted && is->audio_buf)
                SDL_MixAudio(stream, (uint8_t *)is->audio_buf + is->audio_buf_index, rest_len, is->audio_volume);
        }
        len -= rest_len;
        stream += rest_len;
        is->audio_buf_index += rest_len;
    }
    
    //双声道并且需要强制输出单一声道
    if(is->audio_tgt.ch_layout.nb_channels == 2 && ffp->channel_config != 0) {
        int sample_size =  av_get_bytes_per_sample(is->audio_tgt.fmt);
        Uint8 *sample_left,*sample_right;

        for(int i = 0; i < len_want; ) {
            sample_left = origin_stream + i;
            sample_right = origin_stream + i + sample_size;
            if(ffp->channel_config == 1){
                memcpy(sample_left, sample_right, sample_size);
            } else {
                memcpy(sample_right, sample_left, sample_size);
            }
            i += (sample_size * 2);
        }
    }

    /* Let's assume the audio driver that is used by SDL has two periods. */
    if (!isnan(is->audio_clock)) {
        double pts = 0.0;
        if (len_want - len == 0) {
            if (!isnan(is->audclk.pts)) {
                //none audio frame,already used out. is->audio_clock is the lastest audio frame pts and audio_write_buf_size is audio_buf_size(512 = SDL_AUDIO_MIN_BUFFER_SIZE / is->audio_tgt.frame_size * is->audio_tgt.frame_size).
                //use last pts and increase by audio callback eated bytes.
                pts = is->audclk.pts + (double)(len_want) / is->audio_tgt.bytes_per_sec;
                ffp_set_clock_at(&is->audclk, pts, is->audio_clock_serial, ffp->audio_callback_time / 1000000.0);
                ffp_sync_clock_to_slave(&is->extclk, &is->audclk);
            }
        } else {
            int audio_write_buf_size = is->audio_buf_size - is->audio_buf_index;
            pts = is->audio_clock - (double)(audio_write_buf_size) / is->audio_tgt.bytes_per_sec - SDL_AoutGetLatencySeconds(ffp->aout);
            
            ffp_set_clock_at(&is->audclk, pts, is->audio_clock_serial, ffp->audio_callback_time / 1000000.0);
            ffp_sync_clock_to_slave(&is->extclk, &is->audclk);
            
            //when use step play mode,we use video pts sync audio,so drop the behind audio.
            if (is->step && is->video_stream >= 0 && is->viddec.finished != is->videoq.serial && is->auddec.finished != is->audioq.serial && 0 == is->audio_accurate_seek_req) {
                double video_pts = is->vidclk.pts;
                double threshold = AV_SYNC_THRESHOLD_MIN;
                double diff = video_pts - ffp_get_clock(&is->audclk) - ffp_get_clock_extral_delay(&is->audclk);
                int auto_drop = !isnan(video_pts) && diff > threshold;
                if (auto_drop) {
                    av_log(NULL, AV_LOG_INFO, "drop audio for step,diff:%f\n", diff);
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
                    return;
                }
            }
        }

        if (gotFrame) {
            if (!ffp->first_audio_frame_rendered) {
                ffp->first_audio_frame_rendered = 1;
                ffp_notify_msg1(ffp, FFP_MSG_AUDIO_RENDERING_START);
            }
        }
    }

    if (is->latest_audio_seek_load_serial == is->audio_clock_serial) {
        int latest_audio_seek_load_serial = __atomic_exchange_n(&(is->latest_audio_seek_load_serial), -1, memory_order_seq_cst);
        if (latest_audio_seek_load_serial == is->audio_clock_serial) {
            if (ffp_get_master_sync_type(is) == AV_SYNC_AUDIO_MASTER) {
                ffp_notify_msg2(ffp, FFP_MSG_AUDIO_SEEK_RENDERING_START, 1);
            } else {
                ffp_notify_msg2(ffp, FFP_MSG_AUDIO_SEEK_RENDERING_START, 0);
            }
        }
    }

    if (ffp->render_wait_start && !ffp->start_on_prepared && is->pause_req) {
        while (is->pause_req && !is->abort_request) {
            SDL_Delay(20);
        }
    }
}

int ffp_audio_open(FFPlayer *opaque, AVChannelLayout *wanted_channel_layout, int wanted_sample_rate, struct AudioParams *audio_hw_params)
{
    FFPlayer *ffp = opaque;
    VideoState *is = ffp->is;
    SDL_AudioSpec wanted_spec, spec;
    const char *env;
    static const int next_nb_channels[] = {0, 0, 1, 6, 2, 6, 4, 6};
    static const int next_sample_rates[] = {0, 44100, 48000, 96000, 192000};
    int next_sample_rate_idx = FF_ARRAY_ELEMS(next_sample_rates) - 1;
    int wanted_nb_channels = wanted_channel_layout->nb_channels;
    
    env = SDL_getenv("SDL_AUDIO_CHANNELS");
    if (env) {
        wanted_nb_channels = atoi(env);
        av_channel_layout_uninit(wanted_channel_layout);
        av_channel_layout_default(wanted_channel_layout, wanted_nb_channels);
    }
    if (wanted_channel_layout->order != AV_CHANNEL_ORDER_NATIVE) {
        av_channel_layout_uninit(wanted_channel_layout);
        av_channel_layout_default(wanted_channel_layout, wanted_nb_channels);
    }
    wanted_nb_channels = wanted_channel_layout->nb_channels;
    wanted_spec.channels = wanted_nb_channels;
    wanted_spec.freq = wanted_sample_rate;
    if (wanted_spec.freq <= 0 || wanted_spec.channels <= 0) {
        av_log(NULL, AV_LOG_ERROR, "Invalid sample rate or channel count!\n");
        return -1;
    }
    while (next_sample_rate_idx && next_sample_rates[next_sample_rate_idx] >= wanted_spec.freq)
        next_sample_rate_idx--;
    wanted_spec.format = AUDIO_S16SYS;
    wanted_spec.silence = 0;
    wanted_spec.samples = FFMIN(0xFFFF, FFMAX(SDL_AUDIO_MIN_BUFFER_SIZE, 2 << av_log2(wanted_spec.freq / SDL_AoutGetAudioPerSecondCallBacks(ffp->aout))));
    wanted_spec.callback = sdl_audio_callback;
    wanted_spec.userdata = opaque;
    while (SDL_AoutOpenAudio(ffp->aout, &wanted_spec, &spec) < 0) {
        /* avoid infinity loop on exit. --by bbcallen */
        if (is->abort_request)
            return -1;
        av_log(NULL, AV_LOG_WARNING, "SDL_OpenAudio (%d channels, %d Hz)\n",
               wanted_spec.channels, wanted_spec.freq);
        wanted_spec.channels = next_nb_channels[FFMIN(7, wanted_spec.channels)];
        if (!wanted_spec.channels) {
            wanted_spec.freq = next_sample_rates[next_sample_rate_idx--];
            wanted_spec.channels = wanted_nb_channels;
            if (!wanted_spec.freq) {
                av_log(NULL, AV_LOG_ERROR,
                       "No more combinations to try, audio open failed\n");
                return -1;
            }
        }
        av_channel_layout_default(wanted_channel_layout, wanted_spec.channels);
    }
    if (spec.format != AUDIO_S16SYS) {
        av_log(NULL, AV_LOG_ERROR,
               "SDL advised audio format %d is not supported!\n", spec.format);
        return -1;
    }
    if (spec.channels != wanted_spec.channels) {
        av_channel_layout_uninit(wanted_channel_layout);
        av_channel_layout_default(wanted_channel_layout, spec.channels);
        if (wanted_channel_layout->order != AV_CHANNEL_ORDER_NATIVE) {
            av_log(NULL, AV_LOG_ERROR,
                   "SDL advised channel count %d is not supported!\n", spec.channels);
            return -1;
        }
    }

    audio_hw_params->fmt = AV_SAMPLE_FMT_S16;
    audio_hw_params->freq = spec.freq;
    if (av_channel_layout_copy(&audio_hw_params->ch_layout, wanted_channel_layout) < 0)
        return -1;
    audio_hw_params->frame_size = av_samples_get_buffer_size(NULL, audio_hw_params->ch_layout.nb_channels, 1, audio_hw_params->fmt, 1);
    audio_hw_params->bytes_per_sec = av_samples_get_buffer_size(NULL, audio_hw_params->ch_layout.nb_channels, audio_hw_params->freq, audio_hw_params->fmt, 1);
    if (audio_hw_params->bytes_per_sec <= 0 || audio_hw_params->frame_size <= 0) {
        av_log(NULL, AV_LOG_ERROR, "av_samples_get_buffer_size failed\n");
        return -1;
    }

    SDL_AoutSetDefaultLatencySeconds(ffp->aout, ((double)(2 * spec.size)) / audio_hw_params->bytes_per_sec);
    return spec.size;
}

