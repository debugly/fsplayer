/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef FS_ANDROID_YUV_H
#define FS_ANDROID_YUV_H

#include "libavutil/frame.h"

static inline int fs_android_yuv_full_range(const AVFrame *frame)
{
    return frame->color_range == AVCOL_RANGE_JPEG ||
           (frame->color_range == AVCOL_RANGE_UNSPECIFIED && frame->format == AV_PIX_FMT_YUVJ420P);
}

/* Chroma contributions to R, G and B, in the order R*Cr, G*Cb, G*Cr, B*Cb. */
static inline void fs_android_yuv_chroma(enum AVColorSpace space, float chroma[4])
{
    float kr = 0.299f, kb = 0.114f;
    if (space == AVCOL_SPC_BT709) {
        kr = 0.2126f;
        kb = 0.0722f;
    } else if (space == AVCOL_SPC_BT2020_NCL || space == AVCOL_SPC_BT2020_CL) {
        kr = 0.2627f;
        kb = 0.0593f;
    }
    float kg = 1.0f - kr - kb;
    chroma[0] = 2.0f * (1.0f - kr);
    chroma[1] = -2.0f * kb * (1.0f - kb) / kg;
    chroma[2] = -2.0f * kr * (1.0f - kr) / kg;
    chroma[3] = 2.0f * (1.0f - kb);
}

#endif
