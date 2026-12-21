/*
 *  ff_packet_list.h
 *
 * Copyright (c) 2022 debugly <qianlongxu@gmail.com>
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

#ifndef ff_packet_list_h
#define ff_packet_list_h

#include "ff_ffplay_def.h"

int packet_queue_put_private(PacketQueue *q, AVPacket *pkt);
int packet_queue_put(PacketQueue *q, AVPacket *pkt);
int packet_queue_put_nullpacket(PacketQueue *q, AVPacket *pkt, int stream_index);
/* packet queue handling */
int packet_queue_init(PacketQueue *q);
void packet_queue_flush(PacketQueue *q);
void packet_queue_destroy(PacketQueue *q);
void packet_queue_abort(PacketQueue *q);
void packet_queue_start(PacketQueue *q);
int packet_queue_get(PacketQueue *q, AVPacket *pkt, int block, int *serial);

/*
 seek 复用缓冲（调用方须已持有 q->mutex）：
 packet_queue_find_seek_point_l: 在当前 serial 的 packet 中查找最后一个 ts <= target 的关键帧，
   且要求缓冲区覆盖 target（存在 ts >= target 的 packet，或队尾已有 EOF 空包）。
   target 为该流 time_base 下的时间戳；找到返回其在队列中的下标并通过 found_ts 输出其 ts，否则返回 -1。
 packet_queue_drop_head_l: 丢弃队首 count 个 packet，serial 自增，并把剩余 packet 归入新 serial，
   使解码器像普通 seek 一样 flush 后从保留的 packet 继续解码。
 */
int packet_queue_find_seek_point_l(PacketQueue *q, int64_t target, int64_t *found_ts);
void packet_queue_drop_head_l(PacketQueue *q, int count);

#endif /* ff_packet_list_h */
