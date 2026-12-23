/*
 * ff_ffplay_clock.c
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
#include "ff_ffplay_debug.h"
#include <math.h>
#include <string.h>
#include "libavutil/time.h"

int ffp_get_master_sync_type(VideoState *is)
{
    return __atomic_load_n(&is->av_sync_type, __ATOMIC_RELAXED);
}

void ffp_update_master_sync_type(FFPlayer *ffp, int has_audio)
{
    int master = AV_SYNC_AUDIO_MASTER;
    if (!has_audio)
        master = ffp->external_clock_no_audio ? AV_SYNC_EXTERNAL_CLOCK : AV_SYNC_VIDEO_MASTER;
    __atomic_store_n(&ffp->is->av_sync_type, master, __ATOMIC_RELAXED);
}

static double _get_clock_apply_delay(Clock *c, int apply)
{
    if (*c->queue_serial != c->clock_serial)
        return NAN;
    if (c->paused) {
        return c->pts + (apply ? c->extra_delay : 0);
    } else {
        double time = av_gettime_relative() / 1000000.0;
        return c->pts_drift + time - (time - c->last_updated) * (1.0 - c->speed) + (apply ? c->extra_delay : 0);
    }
}

double ffp_get_clock(Clock *c)
{
    return _get_clock_apply_delay(c, 0);
}

double ffp_get_clock_with_delay(Clock *c)
{
    return _get_clock_apply_delay(c, 1);
}

void ffp_set_clock_at(Clock *c, double pts, int serial, double time)
{
    c->pts = pts;
    c->last_updated = time;
    c->pts_drift = c->pts - time;
    c->clock_serial = serial;
    if (isnan(pts)) {
        av_log(NULL, AV_LOG_DEBUG, "set %s clock %f\n", c->name, c->pts);
    }
#ifdef FFP_SHOW_SYNC_CLOCK
    else {
        av_log(NULL, AV_LOG_INFO, "set %s clock %f\n", c->name, c->pts);
    }
#endif
}

void ffp_set_clock(Clock *c, double pts, int serial)
{
    double time = av_gettime_relative() / 1000000.0;
    ffp_set_clock_at(c, pts, serial, time);
}

void ffp_set_clock_extral_delay(Clock *c, float delay)
{
    c->extra_delay = delay;
}

float ffp_get_clock_extral_delay(Clock *c)
{
    return c ? c->extra_delay : 0.0;
}

void ffp_set_clock_speed(Clock *c, double speed)
{
    ffp_set_clock(c, ffp_get_clock(c), c->clock_serial);
    c->speed = speed;
}

void ffp_init_clock(Clock *c, int *queue_serial, char *name)
{
    c->speed = 1.0;
    c->paused = 0;
    c->queue_serial = queue_serial;
    strcpy(c->name, name);
    ffp_set_clock(c, NAN, -1);
}

void ffp_sync_clock_to_slave(Clock *c, Clock *slave)
{
    double clock = ffp_get_clock(c);
    double slave_clock = ffp_get_clock(slave);
    if (!isnan(slave_clock) && (isnan(clock) || fabs(clock - slave_clock) > AV_NOSYNC_THRESHOLD))
        ffp_set_clock(c, slave_clock, slave->clock_serial);
}

static double _get_master_clock_apply_delay(VideoState *is, int apply)
{
    double val;

    switch (ffp_get_master_sync_type(is)) {
        case AV_SYNC_VIDEO_MASTER:
            val = _get_clock_apply_delay(&is->vidclk, apply);
            break;
        case AV_SYNC_AUDIO_MASTER:
            val = _get_clock_apply_delay(&is->audclk, apply);
            break;
        default:
            val = _get_clock_apply_delay(&is->extclk, apply);
            break;
    }
    return val;
}

double ffp_get_master_clock_with_delay(VideoState *is)
{
    return _get_master_clock_apply_delay(is, 1);
}

/* get the current master clock value */
double ffp_get_master_clock(VideoState *is)
{
    return _get_master_clock_apply_delay(is, 0);
}

void ffp_check_external_clock_speed(VideoState *is)
{
   if ((is->video_stream >= 0 && is->videoq.nb_packets <= EXTERNAL_CLOCK_MIN_FRAMES) ||
       (is->audio_stream >= 0 && is->audioq.nb_packets <= EXTERNAL_CLOCK_MIN_FRAMES)) {
       ffp_set_clock_speed(&is->extclk, FFMAX(EXTERNAL_CLOCK_SPEED_MIN, is->extclk.speed - EXTERNAL_CLOCK_SPEED_STEP));
   } else if ((is->video_stream < 0 || is->videoq.nb_packets > EXTERNAL_CLOCK_MAX_FRAMES) &&
              (is->audio_stream < 0 || is->audioq.nb_packets > EXTERNAL_CLOCK_MAX_FRAMES)) {
       ffp_set_clock_speed(&is->extclk, FFMIN(EXTERNAL_CLOCK_SPEED_MAX, is->extclk.speed + EXTERNAL_CLOCK_SPEED_STEP));
   } else {
       double speed = is->extclk.speed;
       if (speed != 1.0)
           ffp_set_clock_speed(&is->extclk, speed + EXTERNAL_CLOCK_SPEED_STEP * (1.0 - speed) / fabs(1.0 - speed));
   }
}
