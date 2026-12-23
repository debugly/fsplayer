#!/usr/bin/env python3
"""Exercise Android's software-frame overlay selection and conversion with host FFmpeg.

Run with pkg-config for libavutil and libswscale on the search path.
"""
from pathlib import Path
import shlex
import subprocess
import tempfile

MEDIA = Path(__file__).resolve().parents[3]


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


# The Android player has no host build. Compile its two production functions
# with the actual FFmpeg types and only the SDL_Vout fields they use.
def conversion_source():
    vout = (MEDIA / "ijksdl/ijksdl_vout.c").read_text()
    player = (MEDIA / "ijkplayer/ff_ffplay_video.c").read_text()
    converter_type = vout[vout.index("typedef struct _SDL_Image_Converter"):
                          vout.index("}_SDL_Image_Converter;") + len("}_SDL_Image_Converter;")]
    return """
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include "ijksdl/ijksdl_fourcc.h"
#define ALOGE(...) fprintf(stderr, __VA_ARGS__)
#define ALOGI(...) ((void)0)
#undef __APPLE__
#define __ANDROID__ 1
""" + converter_type + """
typedef struct {
    Uint32 overlay_format;
    _SDL_Image_Converter *image_converter;
} SDL_Vout;
/* libyuv has no planar YUV -> planar YUV conversion in ijk_image_convert. */
#define ijk_image_convert(...) (-1)
""" + function(vout, "int SDL_VoutConvertFrame(") + "\n" + function(player, "static int convert_frame_format(")


TEST = r"""
static void check(SDL_Vout *vout, enum AVPixelFormat format, enum AVColorRange range) {
    AVFrame *src = av_frame_alloc();
    assert(src);
    src->format = format;
    src->color_range = range;
    src->colorspace = AVCOL_SPC_BT709;
    src->width = 64;
    src->height = 32;
    assert(av_frame_get_buffer(src, 32) == 0);
    int black = range == AVCOL_RANGE_MPEG ? 16 : 0;
    int white = range == AVCOL_RANGE_MPEG ? 235 : 255;
    for (int row = 0; row < src->height; row++)
        memset(src->data[0] + row * src->linesize[0], row ? white : black, src->width);
    for (int p = 1; p <= 2; p++)
        memset(src->data[p], 128, src->linesize[p] * (src->height / 2));

    const AVFrame *out = NULL;
    assert(convert_frame_format(vout, src, &out) == 0);
    assert(out->data[0][0] == black);
    assert(out->data[0][out->linesize[0]] == white);
    assert(out == src && vout->image_converter == NULL);
    av_frame_free(&src);
}

int main(void) {
    const Uint32 options[] = {SDL_FCC__GLES2, SDL_FCC_RV32, SDL_FCC_YV12};
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        SDL_Vout vout = {.overlay_format = options[i]};
        check(&vout, AV_PIX_FMT_YUVJ420P, AVCOL_RANGE_JPEG);
        check(&vout, AV_PIX_FMT_YUV420P, AVCOL_RANGE_MPEG);
        check(&vout, AV_PIX_FMT_YUVJ420P, AVCOL_RANGE_UNSPECIFIED);
        check(&vout, AV_PIX_FMT_YUV420P, AVCOL_RANGE_JPEG);
    }
    puts("PASS Android overlay: full/limited samples and metadata survive format changes");
}
"""


if __name__ == "__main__":
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "libswscale", "libavutil"], text=True)
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp, "overlay.c")
        source.write_text(conversion_source() + TEST)
        exe = Path(tmp, "overlay")
        subprocess.run(["cc", "-I", str(MEDIA), str(source), *shlex.split(flags), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
