/*
 * ff_ffplay_decoder.c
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
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "libavutil/mem.h"
#include "libavutil/time.h"
#include "ijksdl/ijksdl_log.h"
#include "ff_ffplay_debug.h"
#include "ff_frame_queue.h"
#include "ff_packet_list.h"
#include "ff_muxer.h"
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

