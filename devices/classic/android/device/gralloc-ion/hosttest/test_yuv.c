// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * Host test of the YUV buffer layouts of gralloc.q20ion (../q20_yuv.h): sizes, strides and plane offsets of
 * YCbCr_420_888, NV21 and YV12, that every plane lies inside the buffer, that NV21 is exactly w * h * 3 / 2 for
 * even sizes (the old camera API copies that much), and that other formats and bad sizes are refused.
 * Run by devices/classic/android/device/camera/hosttest/run.sh (the camera's YUV outputs are these buffers).
 */
#include <stdio.h>
#include <string.h>

#include "q20_yuv.h"

static int g_failed;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            fprintf(stderr, "FAIL line %d: ", __LINE__);  \
            fprintf(stderr, __VA_ARGS__);                 \
            fputc('\n', stderr);                          \
            g_failed = 1;                                 \
        }                                                 \
    } while (0)

/* Every byte any plane uses lies inside size. */
static void inside(int format, int w, int h)
{
    int stride = 0;
    size_t size = q20_yuv_size(w, h, format, &stride), cw = ((size_t)w + 1) / 2, ch = ((size_t)h + 1) / 2;
    struct q20_yuv_planes p;

    CHECK(size > 0 && q20_yuv_layout(format, stride, h, &p) == 0, "0x%x %dx%d", format, w, h);
    CHECK(p.y + p.ystride * (h - 1) + w <= size, "0x%x %dx%d: Y outside", format, w, h);
    CHECK(p.cb + p.cstride * (ch - 1) + (cw - 1) * p.step < size, "0x%x %dx%d: Cb outside", format, w, h);
    CHECK(p.cr + p.cstride * (ch - 1) + (cw - 1) * p.step < size, "0x%x %dx%d: Cr outside", format, w, h);
    CHECK(p.ystride >= (size_t)w && p.cstride >= cw * p.step, "0x%x %dx%d: strides", format, w, h);
}

int main(void)
{
    struct q20_yuv_planes p;
    int stride = 0, w, h;
    static const int formats[] = {Q20_FMT_YCBCR_420_888, Q20_FMT_NV21, Q20_FMT_YV12};
    unsigned f;

    /* NV21 and YCbCr_420_888: Y w x h, then V U interleaved. */
    CHECK(q20_yuv_size(640, 480, Q20_FMT_NV21, &stride) == 640 * 480 * 3 / 2 && stride == 640, "NV21 640x480");
    CHECK(q20_yuv_layout(Q20_FMT_NV21, 640, 480, &p) == 0 && p.cr == 640 * 480 && p.cb == p.cr + 1 &&
              p.cstride == 640 && p.step == 2, "NV21 planes");
    CHECK(q20_yuv_size(320, 240, Q20_FMT_YCBCR_420_888, &stride) == 320 * 240 * 3 / 2, "420_888 320x240");
    CHECK(q20_yuv_size(641, 481, Q20_FMT_NV21, &stride) == (size_t)642 * 481 + 642 * 241 && stride == 642, "odd");
    /* YV12, Android's definition. */
    CHECK(q20_yuv_size(640, 480, Q20_FMT_YV12, &stride) == 640 * 480 + 2 * 320 * 240 && stride == 640, "YV12");
    CHECK(q20_yuv_layout(Q20_FMT_YV12, 640, 480, &p) == 0 && p.cr == 640 * 480 && p.cb == p.cr + 320 * 240 &&
              p.cstride == 320 && p.step == 1, "YV12 planes: V then U");
    CHECK(q20_yuv_size(100, 50, Q20_FMT_YV12, &stride) == (size_t)112 * 50 + 2 * 64 * 25 && stride == 112, "YV12 100");
    /* Refused. */
    CHECK(q20_yuv_size(640, 480, 1 /* RGBA_8888 */, &stride) == 0, "RGBA is not a YUV format");
    CHECK(q20_yuv_size(0, 480, Q20_FMT_NV21, &stride) == 0 && q20_yuv_size(640, -1, Q20_FMT_NV21, &stride) == 0,
          "bad sizes");
    CHECK(q20_yuv_layout(0x22, 640, 480, &p) < 0, "IMPLEMENTATION_DEFINED has no YUV layout here");
    for (f = 0; f < 3; f++)
        for (w = 1; w <= 66; w += 13)
            for (h = 1; h <= 40; h += 7)
                inside(formats[f], w, h);
    inside(Q20_FMT_NV21, 1280, 960);
    inside(Q20_FMT_YV12, 1280, 960);
    printf("%s yuv_layouts\nCAMERA-HOSTTEST pass=%d fail=%d\n", g_failed ? "FAIL" : "ok  ", !g_failed, g_failed);
    return g_failed;
}
