/*
 * ff_ffplay_filter.c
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
#include <stdio.h>
#include <string.h>
#include "libavutil/avstring.h"
#include "libavutil/bprint.h"
#include "libavutil/dict.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"
#include "libavutil/samplefmt.h"
#include "libavutil/time.h"

#if CONFIG_AUDIO_AVFILTER || CONFIG_VIDEO_AVFILTER
static int configure_filtergraph(AVFilterGraph *graph, const char *filtergraph,
                                 AVFilterContext *source_ctx, AVFilterContext *sink_ctx)
{
    int ret, i;
    int nb_filters = graph->nb_filters;
    AVFilterInOut *outputs = NULL, *inputs = NULL;

    if (filtergraph) {
        av_log(NULL, AV_LOG_INFO, "Video filtergraph:%s", filtergraph);
        outputs = avfilter_inout_alloc();
        inputs  = avfilter_inout_alloc();
        if (!outputs || !inputs) {
            ret = AVERROR(ENOMEM);
            goto fail;
        }

        outputs->name       = av_strdup("in");
        outputs->filter_ctx = source_ctx;
        outputs->pad_idx    = 0;
        outputs->next       = NULL;

        inputs->name        = av_strdup("out");
        inputs->filter_ctx  = sink_ctx;
        inputs->pad_idx     = 0;
        inputs->next        = NULL;

        if ((ret = avfilter_graph_parse_ptr(graph, filtergraph, &inputs, &outputs, NULL)) < 0)
            goto fail;
    } else {
        if ((ret = avfilter_link(source_ctx, 0, sink_ctx, 0)) < 0)
            goto fail;
    }

    /* Reorder the filters to ensure that inputs of the custom filters are merged first */
    for (i = 0; i < graph->nb_filters - nb_filters; i++)
        FFSWAP(AVFilterContext*, graph->filters[i], graph->filters[i + nb_filters]);

    ret = avfilter_graph_config(graph, NULL);
fail:
    avfilter_inout_free(&outputs);
    avfilter_inout_free(&inputs);
    return ret;
}
#endif

#if CONFIG_VIDEO_AVFILTER

struct FFVideoFilterContext {
    AVFilterGraph   *graph;
    AVFilterContext *filt_in;
    AVFilterContext *filt_out;
    int              last_w;
    int              last_h;
    enum AVPixelFormat last_format;
    int              last_serial;
};

static FFVideoFilterContext *ffp_video_filter_create(void)
{
    FFVideoFilterContext *ctx = av_mallocz(sizeof(FFVideoFilterContext));
    if (!ctx)
        return NULL;
    ctx->last_w = 0;
    ctx->last_h = 0;
    ctx->last_format = -2;
    ctx->last_serial = -1;
    return ctx;
}

void ffp_video_filter_free(FFVideoFilterContext **pctx)
{
    if (!pctx || !*pctx)
        return;
    FFVideoFilterContext *ctx = *pctx;
    avfilter_graph_free(&ctx->graph);
    av_freep(pctx);
}

static int configure_video_filters(FFPlayer *ffp, AVFilterGraph *graph, VideoState *is, const char *vfilters, AVFrame *frame)
{
    char sws_flags_str[512] = "";
    char buffersrc_args[256] = "";
    int ret;
    AVFilterContext *filt_src = NULL, *filt_out = NULL, *last_filter = NULL;
    AVCodecParameters *codecpar = is->video_st->codecpar;
    AVRational fr = av_guess_frame_rate(is->ic, is->video_st, NULL);
    AVBufferSrcParameters *par = av_buffersrc_parameters_alloc();
    if (!par)
        return AVERROR(ENOMEM);

    if (!vfilters || !vfilters[0]) {
        av_freep(&par);
        return AVERROR(EINVAL);
    }

    const AVDictionaryEntry *e = NULL;
#if IS_FFMPEG_6
    while ((e = av_dict_iterate(ffp->sws_dict, e)))
#else
    while ((e = av_dict_get(ffp->sws_dict, "", e, AV_DICT_IGNORE_SUFFIX)))
#endif
    {
        if (!strcmp(e->key, "sws_flags")) {
            av_strlcatf(sws_flags_str, sizeof(sws_flags_str), "%s=%s:", "flags", e->value);
        } else
            av_strlcatf(sws_flags_str, sizeof(sws_flags_str), "%s=%s:", e->key, e->value);
    }
    if (strlen(sws_flags_str))
        sws_flags_str[strlen(sws_flags_str)-1] = '\0';

    graph->scale_sws_opts = av_strdup(sws_flags_str);

    snprintf(buffersrc_args, sizeof(buffersrc_args),
             "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d:"
             "colorspace=%d:range=%d",
             frame->width, frame->height, frame->format,
             is->video_st->time_base.num, is->video_st->time_base.den,
             codecpar->sample_aspect_ratio.num, FFMAX(codecpar->sample_aspect_ratio.den, 1),
             frame->colorspace, frame->color_range);
    if (fr.num && fr.den)
        av_strlcatf(buffersrc_args, sizeof(buffersrc_args), ":frame_rate=%d/%d", fr.num, fr.den);

    if ((ret = avfilter_graph_create_filter(&filt_src,
                                            avfilter_get_by_name("buffer"),
                                            "ffplay_buffer", buffersrc_args, NULL,
                                            graph)) < 0)
        goto fail;
    //not sure set par is necessory
    par->hw_frames_ctx = frame->hw_frames_ctx;
    ret = av_buffersrc_parameters_set(filt_src, par);
    if (ret < 0)
        goto fail;

    ret = avfilter_graph_create_filter(&filt_out,
                                       avfilter_get_by_name("buffersink"),
                                       "ffplay_buffersink", NULL, NULL, graph);
    if (ret < 0)
        goto fail;

    last_filter = filt_out;

    if ((ret = configure_filtergraph(graph, vfilters, filt_src, last_filter)) < 0)
        goto fail;

    is->in_video_filter  = filt_src;
    is->out_video_filter = filt_out;

fail:
    av_freep(&par);
    return ret;
}

static int ffp_assemble_video_filters(FFPlayer *ffp, char *buf, size_t buf_size)
{
    if (!buf || buf_size == 0)
        return 0;

    buf[0] = '\0';

    if (ffp->vfilters && ffp->vfilters[0]) {
        av_strlcpy(buf, ffp->vfilters, buf_size);
    }

    if (ffp->deinterlace > 0) {
        if (buf[0])
            av_strlcatf(buf, buf_size, ",");

        switch (ffp->deinterlace) {
            case 1:
                // bwdif: SIMD-accelerated (NEON/AVX2), optimal performance and quality
                av_strlcatf(buf, buf_size, "bwdif=mode=0:parity=-1:deint=0");
                break;
            case 2:
                // yadif: classic software spatial/temporal deinterlacing
                av_strlcatf(buf, buf_size, "yadif=mode=0:parity=-1:deint=0");
                break;
            case 3:
                // field: simple field extraction with ultra-low CPU usage
                av_strlcatf(buf, buf_size, "field=type=top");
                break;
            default:
                av_strlcatf(buf, buf_size, "bwdif=mode=0:parity=-1:deint=0");
                break;
        }
    }

    return (int)strlen(buf);
}

int ffp_video_filter_process(FFPlayer *ffp, FFVideoFilterContext **pctx, AVFrame *frame, AVRational *p_frame_rate, AVRational *p_tb)
{
    VideoState *is = ffp->is;
    int ret = 0;

    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(frame->format);
    int is_hw = (desc && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL))
    || frame->format == AV_PIX_FMT_VIDEOTOOLBOX
    || frame->hw_frames_ctx != NULL;

    if (is_hw) {
        if (ffp->vf_changed > 0) {
            static int hw_log_once = 0;
            if (!hw_log_once) {
                av_log(ffp, AV_LOG_WARNING, "can't enable video filter,video frame is HW accelerated (%d), bypassing software AVFilter!\n", frame->format);
                hw_log_once = 1;
            }
        }
        return ffp_on_video_picture_output(ffp, frame, *p_tb, *p_frame_rate, is);
    }

    FFVideoFilterContext *vf_ctx = *pctx;
    int need_reconfigure = 0;

    if (ffp->vf_changed) {
        need_reconfigure = 1;
    } else if (vf_ctx && vf_ctx->graph) {
        if (   vf_ctx->last_w != frame->width
            || vf_ctx->last_h != frame->height
            || vf_ctx->last_format != frame->format
            || vf_ctx->last_serial != is->viddec.pkt_serial) {
            need_reconfigure = 1;
        }
    }

    if (need_reconfigure) {
        char vfilters[1024] = "";
        SDL_LockMutex(ffp->vf_mutex);
        int vfilters_len = ffp_assemble_video_filters(ffp, vfilters, sizeof(vfilters));
        ffp->vf_changed = 0;
        SDL_UnlockMutex(ffp->vf_mutex);

        if (vfilters_len > 0) {
            if (!*pctx) {
                *pctx = ffp_video_filter_create();
                if (!*pctx)
                    return AVERROR(ENOMEM);
            }
            vf_ctx = *pctx;

            SDL_LockMutex(ffp->vf_mutex);
            av_log(NULL, AV_LOG_INFO,
                   "Video frame changed from size:%dx%d format:%s serial:%d to size:%dx%d format:%s serial:%d\n",
                   vf_ctx->last_w, vf_ctx->last_h,
                   (const char *)av_x_if_null(av_get_pix_fmt_name(vf_ctx->last_format), "none"), vf_ctx->last_serial,
                   frame->width, frame->height,
                   (const char *)av_x_if_null(av_get_pix_fmt_name(frame->format), "none"), is->viddec.pkt_serial);
            avfilter_graph_free(&vf_ctx->graph);
            vf_ctx->graph = avfilter_graph_alloc();
            if (!vf_ctx->graph) {
                SDL_UnlockMutex(ffp->vf_mutex);
                return AVERROR(ENOMEM);
            }
            if ((ret = configure_video_filters(ffp, vf_ctx->graph, is, vfilters, frame)) < 0) {
                SDL_UnlockMutex(ffp->vf_mutex);
                return ret;
            }
            vf_ctx->filt_in  = is->in_video_filter;
            vf_ctx->filt_out = is->out_video_filter;
            vf_ctx->last_w = frame->width;
            vf_ctx->last_h = frame->height;
            vf_ctx->last_format = frame->format;
            vf_ctx->last_serial = is->viddec.pkt_serial;
            *p_frame_rate = av_buffersink_get_frame_rate(vf_ctx->filt_out);
            SDL_UnlockMutex(ffp->vf_mutex);
        } else if (*pctx) {
            SDL_LockMutex(ffp->vf_mutex);
            ffp_video_filter_free(pctx);
            vf_ctx = NULL;
            SDL_UnlockMutex(ffp->vf_mutex);
        }
    }

    if (vf_ctx && vf_ctx->graph) {
        ret = av_buffersrc_add_frame(vf_ctx->filt_in, frame);
        if (ret < 0)
            return ret;

        while (ret >= 0) {
            is->frame_last_returned_time = av_gettime_relative() / 1000000.0;

            ret = av_buffersink_get_frame_flags(vf_ctx->filt_out, frame, 0);
            if (ret < 0) {
                if (ret == AVERROR_EOF)
                    is->viddec.finished = is->viddec.pkt_serial;
                ret = 0;
                break;
            }

            is->frame_last_filter_delay = av_gettime_relative() / 1000000.0 - is->frame_last_returned_time;
            if (fabs(is->frame_last_filter_delay) > AV_NOSYNC_THRESHOLD / 10.0)
                is->frame_last_filter_delay = 0;
            *p_tb = av_buffersink_get_time_base(vf_ctx->filt_out);
            ret = ffp_on_video_picture_output(ffp, frame, *p_tb, *p_frame_rate, is);
            if (is->videoq.serial != is->viddec.pkt_serial)
                break;
        }
        return ret;
    } else {
        return ffp_on_video_picture_output(ffp, frame, *p_tb, *p_frame_rate, is);
    }
}
#endif /* CONFIG_VIDEO_AVFILTER */

#if CONFIG_AUDIO_AVFILTER
int ffp_configure_audio_filters(FFPlayer *ffp, const char *afilters, int force_output_format)
{
    VideoState *is = ffp->is;
    static const enum AVSampleFormat sample_fmts[] = { AV_SAMPLE_FMT_S16, AV_SAMPLE_FMT_NONE };
    int sample_rates[2] = { 0, -1 };
    AVFilterContext *filt_asrc = NULL, *filt_asink = NULL;
    char aresample_swr_opts[512] = "";
    AVBPrint bp;
    char asrc_args[256];
    int ret;
    char afilters_args[4096];

    avfilter_graph_free(&is->agraph);
    if (!(is->agraph = avfilter_graph_alloc()))
        return AVERROR(ENOMEM);
    //just use single thread per graph
    int filter_nbthreads = 1;
    is->agraph->nb_threads = filter_nbthreads;

    av_bprint_init(&bp, 0, AV_BPRINT_SIZE_AUTOMATIC);
    const AVDictionaryEntry *e = NULL;
#if IS_FFMPEG_6
    while ((e = av_dict_iterate(ffp->swr_opts, e)))
#else
    while ((e = av_dict_get(ffp->swr_opts, "", e, AV_DICT_IGNORE_SUFFIX)))
#endif
        av_strlcatf(aresample_swr_opts, sizeof(aresample_swr_opts), "%s=%s:", e->key, e->value);

    if (strlen(aresample_swr_opts))
        aresample_swr_opts[strlen(aresample_swr_opts)-1] = '\0';
    av_opt_set(is->agraph, "aresample_swr_opts", aresample_swr_opts, 0);

    av_channel_layout_describe_bprint(&is->audio_filter_src.ch_layout, &bp);

    ret = snprintf(asrc_args, sizeof(asrc_args),
                   "sample_rate=%d:sample_fmt=%s:time_base=%d/%d:channel_layout=%s",
                   is->audio_filter_src.freq, av_get_sample_fmt_name(is->audio_filter_src.fmt),
                   1, is->audio_filter_src.freq, bp.str);

    ret = avfilter_graph_create_filter(&filt_asrc,
                                       avfilter_get_by_name("abuffer"), "ffplay_abuffer",
                                       asrc_args, NULL, is->agraph);
    if (ret < 0)
        goto end;

    filt_asink = avfilter_graph_alloc_filter(is->agraph, avfilter_get_by_name("abuffersink"), "ffplay_abuffersink");
    if (!filt_asink) {
        ret = AVERROR(ENOMEM);
        goto end;
    }

    if ((ret = av_opt_set_int_list(filt_asink, "sample_fmts", sample_fmts,  AV_SAMPLE_FMT_NONE, AV_OPT_SEARCH_CHILDREN)) < 0)
        goto end;
    if ((ret = av_opt_set_int(filt_asink, "all_channel_counts", 1, AV_OPT_SEARCH_CHILDREN)) < 0)
        goto end;

    if (force_output_format) {
        av_bprint_clear(&bp);
        av_channel_layout_describe_bprint(&is->audio_tgt.ch_layout, &bp);
        sample_rates   [0] = is->audio_tgt.freq;
        if ((ret = av_opt_set_int(filt_asink, "all_channel_counts", 0, AV_OPT_SEARCH_CHILDREN)) < 0)
            goto end;
        if ((ret = av_opt_set(filt_asink, "ch_layouts", bp.str, AV_OPT_SEARCH_CHILDREN)) < 0)
            goto end;
        if ((ret = av_opt_set_int_list(filt_asink, "sample_rates"   , sample_rates   ,  -1, AV_OPT_SEARCH_CHILDREN)) < 0)
            goto end;
    }

    if ((ret = avfilter_init_str(filt_asink, NULL)) < 0)
        goto end;

    afilters_args[0] = 0;
    if (afilters)
        snprintf(afilters_args, sizeof(afilters_args), "%s", afilters);
#ifdef FFP_AVFILTER_PLAYBACK_RATE
    if (fabsf(ffp->pf_playback_rate) > 0.00001 &&
        fabsf(ffp->pf_playback_rate - 1.0f) > 0.00001) {
        if (afilters_args[0])
            av_strlcatf(afilters_args, sizeof(afilters_args), ",");

        av_log(ffp, AV_LOG_INFO, "af_rate=%f\n", ffp->pf_playback_rate);
        av_strlcatf(afilters_args, sizeof(afilters_args), "atempo=%f", ffp->pf_playback_rate);
    }
#endif

    if ((ret = configure_filtergraph(is->agraph, afilters_args[0] ? afilters_args : NULL, filt_asrc, filt_asink)) < 0)
        goto end;

    is->in_audio_filter  = filt_asrc;
    is->out_audio_filter = filt_asink;

end:
    if (ret < 0)
        avfilter_graph_free(&is->agraph);
    av_bprint_finalize(&bp, NULL);
    return ret;
}
#endif /* CONFIG_AUDIO_AVFILTER */
