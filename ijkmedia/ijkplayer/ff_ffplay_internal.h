/*
 * ff_ffplay_internal.h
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

#ifndef FFPLAY__FF_FFPLAY_INTERNAL_H
#define FFPLAY__FF_FFPLAY_INTERNAL_H

#include "ff_ffplay.h"
#include "ff_version.h"

/* FIXME: work around NDKr8e or gcc4.7 bug: isnan() may not recognize double NAN */
#if defined(__ANDROID__)
#ifdef isnan
#undef isnan
#endif
#define isnan(x) __builtin_isnan((double)(x))
#endif

/* =========================================================================
 * Clock & A/V sync (ff_ffplay_clock.c)
 * ========================================================================= */
int    ffp_get_master_sync_type(VideoState *is);
void   ffp_update_master_sync_type(FFPlayer *ffp, int has_audio);

double ffp_get_clock(Clock *c);
double ffp_get_clock_with_delay(Clock *c);
void   ffp_set_clock_at(Clock *c, double pts, int serial, double time);
void   ffp_set_clock(Clock *c, double pts, int serial);
void   ffp_set_clock_extral_delay(Clock *c, float delay);
float  ffp_get_clock_extral_delay(Clock *c);
void   ffp_set_clock_speed(Clock *c, double speed);
void   ffp_init_clock(Clock *c, int *queue_serial, char *name);
void   ffp_sync_clock_to_slave(Clock *c, Clock *slave);
double ffp_get_master_clock(VideoState *is);
double ffp_get_master_clock_with_delay(VideoState *is);
void   ffp_check_external_clock_speed(VideoState *is);

/* =========================================================================
 * AVFilter pipeline (ff_ffplay_filter.c)
 * ========================================================================= */
#if CONFIG_VIDEO_AVFILTER
typedef struct FFVideoFilterContext FFVideoFilterContext;

void ffp_video_filter_free(FFVideoFilterContext **pctx);
int  ffp_video_filter_process(FFPlayer *ffp, FFVideoFilterContext **pctx,
                              AVFrame *frame, AVRational *p_frame_rate, AVRational *p_tb);
#endif

#if CONFIG_AUDIO_AVFILTER
int  ffp_configure_audio_filters(FFPlayer *ffp, const char *afilters, int force_output_format);
#endif

/* =========================================================================
 * Audio decode & output pipeline (ff_ffplay_audio.c)
 * ========================================================================= */
int    ffp_audio_thread(void *arg);
int    ffp_audio_open(FFPlayer *opaque, AVChannelLayout *wanted_channel_layout,
                      int wanted_sample_rate, struct AudioParams *audio_hw_params);
void   ffp_update_sample_display(FFPlayer *ffp, uint8_t *samples, int samples_size);
double ffp_consume_audio_buffer(FFPlayer *ffp, double diff);

/* =========================================================================
 * Video decode & refresh pipeline (ff_ffplay_video.c)
 * ========================================================================= */
int  ffp_video_thread_run(void *arg);
int  ffp_video_refresh_thread(void *arg);
int  ffp_get_z_rotate_degrees(AVStream *video_st);
void ffp_calculate_accurate_seek_drop_diff(FFPlayer *ffp);
int  ffp_on_video_picture_output(FFPlayer *ffp, AVFrame *frame, AVRational tb,
                                 AVRational frame_rate, void *opaque);

/* =========================================================================
 * Core player helpers shared across modules (ff_ffplay.c)
 * ========================================================================= */
int  ffp_decoder_decode_frame(FFPlayer *ffp, Decoder *d, AVFrame *frame, AVSubtitle *sub);
int  ffp_stream_covers_ts(AVStream *st, int64_t ts);
void ffp_audio_statistic_l(FFPlayer *ffp);
void ffp_video_statistic_l(FFPlayer *ffp);
int  ffp_apply_subtitle_stream_change(FFPlayer *ffp);
void ffp_stream_update_pause_l(FFPlayer *ffp);

/* =========================================================================
 * Hardware decoder & codec options (ff_ffplay_hwdec.c)
 * ========================================================================= */
#ifdef __APPLE__
int ffp_hw_decoder_init(AVCodecContext *ctx, const AVCodecHWConfig *config);
#endif

#if defined(__ANDROID__)
const char *ffp_android_mediacodec_decoder_name(enum AVCodecID id);
int         ffp_android_mediacodec_wanted(FFPlayer *ffp, enum AVCodecID id);
int         ffp_android_mediacodec_init(FFPlayer *ffp, AVCodecContext *avctx, const AVCodec *codec);
#endif

int ffp_filter_codec_opts(const AVDictionary *opts, enum AVCodecID codec_id,
                          AVFormatContext *s, AVStream *st, const AVCodec *codec,
                          AVDictionary **dst, AVDictionary **opts_used);
int ffp_setup_find_stream_info_opts(AVFormatContext *s,
                                    AVDictionary *local_codec_opts,
                                    AVDictionary ***dst);

#endif /* FFPLAY__FF_FFPLAY_INTERNAL_H */
