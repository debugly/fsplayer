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


/* for internal usage */
static void ffp_toggle_buffering_l(FFPlayer *ffp, int start_buffering);
static void ffp_check_buffering_l(FFPlayer *ffp);

#include "ff_heic_tile.h"

static int packet_queue_get_or_buffering(FFPlayer *ffp, PacketQueue *q, AVPacket *pkt, int *serial, int *finished)
{
    assert(finished);
    if (!ffp->packet_buffering)
        return packet_queue_get(q, pkt, 1, serial);

    while (1) {
        int new_packet = packet_queue_get(q, pkt, 0, serial);
        if (new_packet < 0)
            return -1;
        else if (new_packet == 0) {
            if (q->is_buffer_indicator && !*finished)
                ffp_toggle_buffering(ffp, 1);
            new_packet = packet_queue_get(q, pkt, 1, serial);
            if (new_packet < 0)
                return -1;
        }

        if (*finished == *serial) {
            av_packet_unref(pkt);
            continue;
        }
        else
            break;
    }

    return 1;
}

/*
 fix crash by xql: seek continually beyound duration.
 * thread #36, stop reason = EXC_BAD_ACCESS (code=1, address=0x3948cffd0)
   * frame #0: 0x000000010650e31c FSPlayer`av_freep(arg=0x00000003948cffd0) at mem.c:231:5 [opt]
     frame #1: 0x0000000106335878 FSPlayer`ff_videotoolbox_uninit(avctx=<unavailable>) at videotoolbox.c:439:9 [opt]
     frame #2: 0x0000000106335a30 FSPlayer`videotoolbox_uninit(avctx=0x000000034c53bbe0) at videotoolbox.c:1008:5 [opt]
     frame #3: 0x00000001066ec734 FSPlayer`avcodec_close(avctx=0x000000034c53bbe0) at utils.c:1093:13 [opt]
     frame #4: 0x00000001062bf6a0 FSPlayer`avcodec_free_context(pavctx=0x0000000338297c50) at options.c:178:5 [opt]
     frame #5: 0x0000000106019e5c FSPlayer`decoder_destroy(d=0x0000000338297c40) at ff_ffplay_def.c:43:5
     frame #6: 0x0000000105fd47c8 FSPlayer`stream_component_close(ffp=0x0000000334267bd0, stream_index=1) at ff_ffplay.c:669:9
     frame #7: 0x0000000105fb45e0 FSPlayer`stream_close(ffp=0x0000000334267bd0) at ff_ffplay.c:708:9
     frame #8: 0x0000000105fbe5e4 FSPlayer`ffp_wait_stop_l(ffp=0x0000000334267bd0) at ff_ffplay.c:4523:9
     frame #9: 0x000000010606ab6c FSPlayer`ijkmp_shutdown_l(mp=0x000000033425ff30) at ijkplayer.c:301:9
     frame #10: 0x000000010606abac FSPlayer`ijkmp_shutdown(mp=0x000000033425ff30) at ijkplayer.c:308:12
     frame #11: 0x00000001060381ac FSPlayer`-[FSPlayer shutdownWaitStop:](self=0x00000003295fbeb0, _cmd="shutdownWaitStop:", mySelf=0x00000003295fbeb0) at FSPlayer.m:591:5
     frame #12: 0x000000019ff61470 Foundation`__NSThread__start__ + 716
     frame #13: 0x00000001045d95d4 libsystem_pthread.dylib`_pthread_start + 148
 * thread #36, stop reason = EXC_BAD_ACCESS (code=1, address=0x3948cffd0)
   * frame #0: 0x000000010650e31c FSPlayer`av_freep(arg=0x00000003948cffd0) at mem.c:231:5 [opt]
     frame #1: 0x0000000106335878 FSPlayer`ff_videotoolbox_uninit(avctx=<unavailable>) at videotoolbox.c:439:9 [opt]
     frame #2: 0x0000000106335a30 FSPlayer`videotoolbox_uninit(avctx=0x000000034c53bbe0) at videotoolbox.c:1008:5 [opt]
     frame #3: 0x00000001066ec734 FSPlayer`avcodec_close(avctx=0x000000034c53bbe0) at utils.c:1093:13 [opt]
     frame #4: 0x00000001062bf6a0 FSPlayer`avcodec_free_context(pavctx=0x0000000338297c50) at options.c:178:5 [opt]
     frame #5: 0x0000000106019e5c FSPlayer`decoder_destroy(d=0x0000000338297c40) at ff_ffplay_def.c:43:5
     frame #6: 0x0000000105fd47c8 FSPlayer`stream_component_close(ffp=0x0000000334267bd0, stream_index=1) at ff_ffplay.c:669:9
     frame #7: 0x0000000105fb45e0 FSPlayer`stream_close(ffp=0x0000000334267bd0) at ff_ffplay.c:708:9
     frame #8: 0x0000000105fbe5e4 FSPlayer`ffp_wait_stop_l(ffp=0x0000000334267bd0) at ff_ffplay.c:4523:9
     frame #9: 0x000000010606ab6c FSPlayer`ijkmp_shutdown_l(mp=0x000000033425ff30) at ijkplayer.c:301:9
     frame #10: 0x000000010606abac FSPlayer`ijkmp_shutdown(mp=0x000000033425ff30) at ijkplayer.c:308:12
     frame #11: 0x00000001060381ac FSPlayer`-[FSPlayer shutdownWaitStop:](self=0x00000003295fbeb0, _cmd="shutdownWaitStop:", mySelf=0x00000003295fbeb0) at FSPlayer.m:591:5
     frame #12: 0x000000019ff61470 Foundation`__NSThread__start__ + 716
     frame #13: 0x00000001045d95d4 libsystem_pthread.dylib`_pthread_start + 148
 */
#if defined(__ANDROID__)
/*
 * 给一个 Annex-B 包补上 AUD（Access Unit Delimiter）。
 *
 * MediaCodec 解码器（至少 TV 模拟器上的 c2.goldfish.h264.decoder）靠 AUD 划分
 * 访问单元：MP4 里不带 AUD，喂给它 Annex-B 会出现"入队全部成功、输入缓冲也
 * 全部回收，却一帧输出都没有"；TS 能正常解码只是因为 mpegts 封装自带 AUD。
 * AUD 是标准 NAL，不需要它的解码器也会忽略，所以无脑补上。
 *
 * primary_pic_type 取 0xf0（任意 slice 类型）。
 */
static int packet_prepend_aud(AVPacket *pkt)
{
    static const uint8_t aud[6] = { 0x00, 0x00, 0x00, 0x01, 0x09, 0xf0 };
    AVPacket *np;
    int ret;

    if (!pkt || pkt->size < 4)
        return 0;
    /* 已经是 AUD 开头（0x00000001 0x09）就不用补 */
    if (pkt->data[0] == 0 && pkt->data[1] == 0 && pkt->data[2] == 0 &&
        pkt->data[3] == 1 && pkt->size > 4 && (pkt->data[4] & 0x1f) == 9)
        return 0;

    np = av_packet_alloc();
    if (!np)
        return AVERROR(ENOMEM);

    ret = av_new_packet(np, pkt->size + (int)sizeof(aud));
    if (ret < 0) {
        av_packet_free(&np);
        return ret;
    }

    memcpy(np->data, aud, sizeof(aud));
    memcpy(np->data + sizeof(aud), pkt->data, pkt->size);
    av_packet_copy_props(np, pkt);
    np->pts          = pkt->pts;
    np->dts          = pkt->dts;
    np->duration     = pkt->duration;
    np->stream_index = pkt->stream_index;
    np->flags        = pkt->flags;

    av_packet_unref(pkt);
    av_packet_move_ref(pkt, np);
    av_packet_free(&np);
    return 0;
}
#endif

#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
/* Called only by the decoder thread, which owns the packet cache. */
static int decoder_replay_cached_keyframe(Decoder *d)
{
    if (!d->avctx->hw_device_ctx || !d->kpkt_cache_has_keyframe ||
        d->kpkt_cache_count == 0 || d->kpkt_replay_total > 0 || d->kpkt_restart_count >= 3)
        return 0;

    avcodec_flush_buffers(d->avctx);
    if (d->bsf)
        av_bsf_flush(d->bsf);
    av_packet_unref(d->pkt);
    d->packet_pending = 0;
    d->replay_discard_through_pts = d->last_output_pts;
    d->kpkt_replay_index = 0;
    d->kpkt_replay_total = d->kpkt_cache_count;
    d->kpkt_restart_count++;
    av_log(d->avctx, AV_LOG_INFO, "replay %d cached video packets after pts=%" PRId64 "\n",
           d->kpkt_replay_total, d->replay_discard_through_pts);
    return 1;
}
#endif

int ffp_decoder_decode_frame(FFPlayer *ffp, Decoder *d, AVFrame *frame, AVSubtitle *sub) {
    
    int status = 0;
    for (;;) {

#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
        // Consume the request atomically; cache inspection stays on this thread.
        if (d->avctx->codec_type == AVMEDIA_TYPE_VIDEO && ffp->is &&
            __atomic_exchange_n(&ffp->is->video_restart_from_keyframe_req, 0, memory_order_acq_rel)) {
            if (d->queue->serial == d->pkt_serial)
                decoder_replay_cached_keyframe(d);
        }
#endif
        
        if (d->queue->serial == d->pkt_serial) {
            
            int ret = AVERROR(EAGAIN);
            do {
                if (d->queue->abort_request) {
                    status = -1;
                    goto abort_end;
                }

                switch (d->avctx->codec_type) {
                    case AVMEDIA_TYPE_VIDEO:
                        ret = avcodec_receive_frame(d->avctx, frame);
                        if (ret >= 0) {
                            int vdec_type = (frame->format == AV_PIX_FMT_VIDEOTOOLBOX ||
                                             frame->format == AV_PIX_FMT_MEDIACODEC)
                                                ? FFP_PROPV_DECODER_AVCODEC_HW
                                                : FFP_PROPV_DECODER_AVCODEC;
                            
                            if (ffp->node_vdec->vdec_type == FFP_PROPV_DECODER_UNKNOWN) {
                                ffp->node_vdec->vdec_type = vdec_type;
                                ffp_notify_msg2(ffp, FFP_MSG_VIDEO_DECODER_OPEN, vdec_type);
                            } else if (ffp->node_vdec->vdec_type != vdec_type) {
                                av_log(d->avctx, AV_LOG_ERROR, "wtf?video codec type changed from %d->%d\n",ffp->node_vdec->vdec_type,vdec_type);
                                ffp->node_vdec->vdec_type = vdec_type;
                                ffp_notify_msg2(ffp, FFP_MSG_VIDEO_DECODER_OPEN, vdec_type);
                            }
                            
//                            static Uint64 bein = 0;
//                            if (bein == 0) {
//                                bein = SDL_GetTickHR();
//                            }
//                            static int count = 0;
//                            count++;
//
//                            /*
//                             vdec 2000 frame cost:
//                             加速：23.699ms 23.782ms 23.755ms
//                                  23.647ms 23.660ms 23.735ms
//                             */
//                            if (count == 2000) {
//                                printf("vdec 2000 frame cost:%0.3fms\n",(SDL_GetTickHR() - bein)/1000.0);
//                                exit(0);
//                            }
                            
                            ffp->stat.vdps = SDL_SpeedSamplerAdd(&ffp->vdps_sampler, FFP_SHOW_VDPS_AVCODEC, "vdps[avcodec]");
                            if (ffp->decoder_reorder_pts == -1) {
                                frame->pts = frame->best_effort_timestamp;
                            } else if (!ffp->decoder_reorder_pts) {
                                frame->pts = frame->pkt_dts;
                            }

#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
                            if (d->replay_discard_through_pts != AV_NOPTS_VALUE &&
                                (frame->pts == AV_NOPTS_VALUE || frame->pts <= d->replay_discard_through_pts)) {
                                av_frame_unref(frame);
                                continue;
                            }
                            if (d->replay_discard_through_pts != AV_NOPTS_VALUE)
                                av_log(d->avctx, AV_LOG_INFO, "video replay caught up: previous=%" PRId64 " next=%" PRId64 "\n",
                                       d->replay_discard_through_pts, frame->pts);
                            d->replay_discard_through_pts = AV_NOPTS_VALUE;
                            d->last_output_pts = frame->pts;
                            d->hw_failed_count = 0;
                            d->kpkt_restart_count = 0;
#endif
                            
                            if (ffp->copy_hw_frame) {
                                if (frame->format == AV_PIX_FMT_VIDEOTOOLBOX) {
                                    /* retrieve data from GPU to CPU */
                                    AVFrame *sw_frame = av_frame_alloc();
                                    //use av_hwframe_map instead of av_hwframe_transfer_data
                                    if ((ret = av_hwframe_map(sw_frame, frame, 0)) < 0) {
                                        fprintf(stderr, "Error transferring the data to system memory\n");
                                    }
                                    av_frame_unref(frame);
                                    av_frame_move_ref(frame, sw_frame);
                                    av_frame_free(&sw_frame);
                                }
                            }
                        }
                        break;
                    case AVMEDIA_TYPE_AUDIO:
                        ret = avcodec_receive_frame(d->avctx, frame);
                        if (ret >= 0) {
                            AVRational tb = (AVRational){1, frame->sample_rate};
                            if (frame->pts != AV_NOPTS_VALUE)
                                frame->pts = av_rescale_q(frame->pts, d->avctx->pkt_timebase, tb);
                            else if (d->next_pts != AV_NOPTS_VALUE)
                                frame->pts = av_rescale_q(d->next_pts, d->next_pts_tb, tb);
                            if (frame->pts != AV_NOPTS_VALUE) {
                                d->next_pts = frame->pts + frame->nb_samples;
                                d->next_pts_tb = tb;
                            }
                        }
                        break;
                    default:
                        break;
                }
                if (ret == AVERROR_EOF) {
                    d->finished = d->pkt_serial;
                    avcodec_flush_buffers(d->avctx);
                    if (d->bsf)
                        av_bsf_flush(d->bsf);
                    status = 0;
                    goto abort_end;
                }
                if (ret >= 0) {
                    status = 1;
                    goto abort_end;
                }
            } while (ret != AVERROR(EAGAIN));
        } else {
            if (d->queue->abort_request) {
                status = -1;
                goto abort_end;
            }
        }
        
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
        int pkt_from_queue = 0;
#endif
        do {
            if (d->queue->nb_packets == 0)
                SDL_CondSignal(d->empty_queue_cond);

#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
            /* seek/flush 导致序列号变化时，放弃未完成的重放并清空关键帧缓存 */
            if (d->kpkt_replay_total > 0 && d->queue->serial != d->pkt_serial) {
                decoder_kpkt_cache_reset(d);
            }
#endif

            if (d->packet_pending) {
                d->packet_pending = 0;
            }
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
            else if (d->kpkt_replay_index < d->kpkt_replay_total) {
                /* ijkplayer 式硬解恢复：重放缓存里从关键帧开始的封包 */
                av_packet_unref(d->pkt);
                if (av_packet_ref(d->pkt, &d->kpkt_cache[d->kpkt_replay_index]) < 0) {
                    av_log(d->avctx, AV_LOG_ERROR, "failed to ref cached packet for replay\n");
                    d->kpkt_replay_index = 0;
                    d->kpkt_replay_total = 0;
                    continue;
                }
                d->pkt_serial = d->queue->serial;
                d->kpkt_replay_index++;
            }
#endif
            else {
                int old_serial = d->pkt_serial;
                if (packet_queue_get_or_buffering(ffp, d->queue, d->pkt, &d->pkt_serial, &d->finished) < 0) {
                    status = -1;
                    goto abort_end;
                }
                    
                if (old_serial != d->pkt_serial) {
                    avcodec_flush_buffers(d->avctx);
                    if (d->bsf)
                        av_bsf_flush(d->bsf);
                    d->finished = 0;
                    d->hw_failed_count = 0;
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
                    d->kpkt_restart_count = 0;
                    d->last_output_pts = AV_NOPTS_VALUE;
                    d->replay_discard_through_pts = AV_NOPTS_VALUE;
                    decoder_kpkt_cache_reset(d);
#endif
                    d->next_pts = d->start_pts;
                    d->next_pts_tb = d->start_pts_tb;
                }
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
                pkt_from_queue = 1;
#endif
            }
            if (d->queue->serial == d->pkt_serial)
                break;
            av_packet_unref(d->pkt);
        } while (1);

#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
        /* 重放结束，回到正常取包流程 */
        if (d->kpkt_replay_index >= d->kpkt_replay_total) {
            d->kpkt_replay_index = 0;
            d->kpkt_replay_total = 0;
        }

        /* 缓存最近关键帧之后的硬解封包，供硬解会话失效时重放 */
        if (pkt_from_queue && d->avctx->hw_device_ctx
            && d->avctx->codec_type == AVMEDIA_TYPE_VIDEO) {
            decoder_kpkt_cache_append(d, d->pkt);
        }
#endif

        if (d->avctx->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            int got_frame = 0;
            int ret = avcodec_decode_subtitle2(d->avctx, sub, &got_frame, d->pkt);
            if (ret < 0) {
                ret = AVERROR(EAGAIN);
            } else {
                if (got_frame && !d->pkt->data) {
                    d->packet_pending = 1;
                }
                ret = got_frame ? 0 : (d->pkt->data ? AVERROR(EAGAIN) : AVERROR_EOF);
            }
            av_packet_unref(d->pkt);
        } else {
            if (d->queue->abort_request){
                status = -1;
                goto abort_end;
            }
            
            if (ffp->movie_mixing) {
                if (d->avctx->codec_type == AVMEDIA_TYPE_VIDEO) {
                    ff_write_video_muxer(ffp->movie_muxer, d->pkt);
                } else if (d->avctx->codec_type == AVMEDIA_TYPE_AUDIO) {
                    ff_write_audio_muxer(ffp->movie_muxer, d->pkt);
                }
            }
#if IS_FFMPEG_6
            if (d->pkt->buf && !d->pkt->opaque_ref) {
                FrameData *fd;
                d->pkt->opaque_ref = av_buffer_allocz(sizeof(*fd));
                if (!d->pkt->opaque_ref)
                    return AVERROR(ENOMEM);
                fd = (FrameData*)d->pkt->opaque_ref->data;
                fd->pkt_pos = d->pkt->pos;
            }
#endif
            if (d->bsf) {
                int bsf_ret = av_bsf_send_packet(d->bsf, d->pkt);
                if (bsf_ret < 0) {
                    av_log(d->avctx, AV_LOG_ERROR, "bsf send_packet failed:%d\n", bsf_ret);
                    av_packet_unref(d->pkt);
                    continue;
                }
                bsf_ret = av_bsf_receive_packet(d->bsf, d->pkt);
                if (bsf_ret == AVERROR(EAGAIN))
                    continue;
                if (bsf_ret < 0) {
                    av_log(d->avctx, AV_LOG_ERROR, "bsf receive_packet failed:%d\n", bsf_ret);
                    av_packet_unref(d->pkt);
                    continue;
                }
                #if defined(__ANDROID__)
                if (d->bsf_insert_aud && packet_prepend_aud(d->pkt) < 0) {
                    av_packet_unref(d->pkt);
                    continue;
                }
                #endif
            }
            int send = avcodec_send_packet(d->avctx, d->pkt);
            if (send == AVERROR(EAGAIN)) {
                av_log(d->avctx, AV_LOG_ERROR, "Receive_frame and send_packet both returned EAGAIN, which is an API violation.\n");
                d->packet_pending = 1;
            } else {
                av_packet_unref(d->pkt);
                
                if (send != 0) {
                    char errbuf[128] = { '\0' };
                    av_strerror(send, errbuf, sizeof(errbuf));
                    av_log(d->avctx, AV_LOG_ERROR, "avcodec_send_packet failed:%s(%d).\n",errbuf,send);
                }
                
                if (send == AVERROR(ENOSYS)) {
                    //Function not implemented: av1 hw accelerate decoder not implemented before M3 PRO
                    if (d->avctx->hw_device_ctx) {
                        ffp_notify_msg2(ffp, FFP_MSG_VIDEO_DECODER_FATAL, send);
                    }
                } else if (send == AVERROR_INVALIDDATA
                    || send == AVERROR_UNKNOWN
                    || send == AVERROR_EXTERNAL
                    || send == AVERROR(EINVAL)) {
                    //Samsung Wonderland Two HDR UHD 4K HDR10.ts decode first frame return AVERROR_INVALIDDATA
                    //hw accel decode failed greater than twice.
#if FFP_APPLE_MOBILE_HWDEC_RECOVERY
                    if (d->avctx->hw_device_ctx) {
                        d->hw_failed_count++;
                        // A stale VideoToolbox session may reject the first
                        // replay packet. Retry from its keyframe immediately,
                        // rather than feeding the rest of that GOP as P/B frames.
                        d->kpkt_replay_index = 0;
                        d->kpkt_replay_total = 0;
                        if (!decoder_replay_cached_keyframe(d) && d->hw_failed_count > 2)
                            ffp_notify_msg2(ffp, FFP_MSG_VIDEO_DECODER_FATAL, send);
                    }
#else
                    if (d->avctx->hw_device_ctx && ++d->hw_failed_count > 2)
                        ffp_notify_msg2(ffp, FFP_MSG_VIDEO_DECODER_FATAL, send);
#endif
                } else if (send == AVERROR_PATCHWELCOME) {
                    //ffmpeg 4.0 can't decode tiff raw fmt.
                    VideoState *is = ffp->is;
                    if (!is->viddec.first_frame_decoded) {
                        //save the error,when complete play,pass the error to caller.
                        ffp->error = send;
                    }
                } else {
                    //do what?
                }
            }
        }
    }
abort_end:
    if (d->queue->abort_request && status == -1) {
        av_log(NULL, AV_LOG_INFO, "will destroy avcodec:%s,flush buffers.\n",avcodec_get_name(d->avctx->codec_id));
        avcodec_send_packet(d->avctx, NULL);
        avcodec_flush_buffers(d->avctx);
    }
    return status;
}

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

static void stream_component_close(FFPlayer *ffp, int stream_index)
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
        decoder_destroy(&is->viddec);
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

static void stream_close(FFPlayer *ffp)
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
        stream_component_close(ffp, is->audio_stream);
    if (is->video_stream >= 0)
        stream_component_close(ffp, is->video_stream);
    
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
static int stream_seek(VideoState *is, int64_t pos, int64_t rel, int by_bytes)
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

static void toggle_pause(FFPlayer *ffp, int pause_on)
{
    SDL_LockMutex(ffp->is->play_mutex);
    toggle_pause_l(ffp, pause_on);
    SDL_UnlockMutex(ffp->is->play_mutex);
}

static void step_to_next_frame_l(FFPlayer *ffp)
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
    step_to_next_frame_l(ffp);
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

static void ffp_statistic_l(FFPlayer *ffp)
{
    ffp_audio_statistic_l(ffp);
    ffp_video_statistic_l(ffp);
    //when paused player,need update playable statistics after seek
    update_playable_duration(ffp);
}

static void _ijkmeta_set_stream(FFPlayer* ffp, int type, int stream)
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
static int stream_component_open(FFPlayer *ffp, int stream_index)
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
            _ijkmeta_set_stream(ffp, avctx->codec_type, stream_index);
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
        /*
         * MP4 的 AVCC -> MediaCodec 要的 Annex-B 由这里自己挂的过滤器完成
         * （avcodec_open2 内部那份在 MP4 上不生效，见 decoder_bsf_init）。
         */
        if (strstr(codec->name, "_mediacodec"))
            decoder_bsf_init(&is->viddec, avctx, st);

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
        _ijkmeta_set_stream(ffp, avctx->codec_type, stream_index);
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
    //  step_to_next_frame_l(ffp);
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
            err = avformat_find_stream_info(ic, opts);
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

    /* open the streams */
    if (st_index[AVMEDIA_TYPE_AUDIO] >= 0) {
        stream_component_open(ffp, st_index[AVMEDIA_TYPE_AUDIO]);
    }

    ret = -1;
    if (st_index[AVMEDIA_TYPE_VIDEO] >= 0) {
        ret = stream_component_open(ffp, st_index[AVMEDIA_TYPE_VIDEO]);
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
        toggle_pause(ffp, 1);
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
                stream_seek(is, ffp->start_time != AV_NOPTS_VALUE ? ffp->start_time : 0, 0, 0);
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
                    toggle_pause(ffp, 1);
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

static VideoState *stream_open(FFPlayer *ffp, const char *filename, AVInputFormat *iformat)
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

    if (ffp->async_init_decoder && !ffp->video_disable && ffp->video_mime_type && strlen(ffp->video_mime_type) > 0
                    && ffp->mediacodec_default_name && strlen(ffp->mediacodec_default_name) > 0) {
        if (ffp->mediacodec_all_videos || ffp->mediacodec_avc || ffp->mediacodec_hevc || ffp->mediacodec_mpeg2) {
            decoder_init(&is->viddec, NULL, &is->videoq, is->continue_read_thread);
            ffp->node_vdec = ffpipeline_init_video_decoder(ffp->pipeline, ffp);
        }
    }
    is->initialized_decoder = 1;

    return is;
fail:
    is->initialized_decoder = 1;
    is->abort_request = true;
    if (is->video_refresh_tid)
        SDL_WaitThread(is->video_refresh_tid, NULL);
    stream_close(ffp);
    return NULL;
}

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
static int inject_callback(void *opaque, int type, void *data, size_t data_size)
{
    if (s_inject_callback)
        return s_inject_callback(opaque, type, data, data_size);
    return 0;
}

void ffp_global_set_inject_callback(ijk_inject_callback cb)
{
    s_inject_callback = cb;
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
        av_log(NULL, AV_LOG_WARNING, "ffp_destroy_ffplayer: force stream_close()");
        stream_close(ffp);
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
    return inject_callback(ffp->inject_opaque, message , data, size);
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
        return inject_callback(ffp->inject_opaque, message , data, size);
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
static void resetVideoFilter(FFPlayer *ffp, const char *filter) {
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
    resetVideoFilter(ffp, ffp->vfilter0);
    if (ffp->deinterlace > 0) {
        ffp->vf_changed = 1;
    }
#endif

    VideoState *is = stream_open(ffp, file_name, NULL);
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

    toggle_pause(ffp, 0);
    return 0;
}

int ffp_pause_l(FFPlayer *ffp)
{
    assert(ffp);
    VideoState *is = ffp->is;
    if (!is)
        return EIJK_NULL_IS_PTR;

    toggle_pause(ffp, 1);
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
        toggle_pause(ffp, 1);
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
        stream_close(ffp);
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
        toggle_pause(ffp, 1);
        ffp_notify_msg1(ffp, FFP_MSG_COMPLETED);
        return 0;
    }

    start_time = is->ic->start_time;
    if (start_time > 0 && start_time != AV_NOPTS_VALUE)
        seek_pos += start_time;

    // FIXME: 9 seek by bytes
    // FIXME: 9 seek out of range
    // FIXME: 9 seekable
    
    if (stream_seek(is, seek_pos, 0, 0) == 0) {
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

static void ffp_check_buffering_l(FFPlayer *ffp)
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
                stream_component_close(ffp, is->video_stream);
                closed = 1;
            }
            if (selected) {
                av_log(ffp, AV_LOG_INFO, "will open video stream : %d\n", stream);
                opened = stream_component_open(ffp, stream) == 0;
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
                stream_component_close(ffp, is->audio_stream);
                closed = 1;
            }
            if (selected) {
                av_log(ffp, AV_LOG_INFO, "will open audio stream : %d\n", stream);
                //keep play rate and volume.
                ffp->pf_playback_rate_changed = 1;
                ffp->pf_playback_volume_changed = 1;
                opened = stream_component_open(ffp, stream) == 0;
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
        _ijkmeta_set_stream(ffp, type, idx);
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
            stream_component_close(ffp, is->video_stream);
        }
        int opened = stream_component_open(ffp, stream) == 0;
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
    resetVideoFilter(ffp, av_strdup(buffer));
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
