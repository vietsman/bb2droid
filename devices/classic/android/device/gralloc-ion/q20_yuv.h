// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * BlackBerry Classic (Q20): the YUV buffer layouts of gralloc.q20ion (gralloc.cpp, "YUV buffers"). Plain C, no
 * Android header, so that the host test (hosttest/test_yuv.c) checks the same code the module runs.
 *
 *   YCbCr_420_888 (0x23), YCrCb_420_SP = NV21 (0x11): Y plane w x h with stride w (w rounded up to even), then
 *       V and U interleaved, (h + 1) / 2 lines of the same stride. NV21 must be exactly this: the old camera
 *       API copies w * h * 3 / 2 bytes of a preview callback.
 *   YV12 (0x32315659): Android's definition: Y stride ALIGN(w, 16), chroma stride ALIGN(Y stride / 2, 16),
 *       Y plane, then the V plane, then the U plane, (h + 1) / 2 lines each.
 */
#ifndef Q20_YUV_H_
#define Q20_YUV_H_

#include <stddef.h>

#define Q20_FMT_YCBCR_420_888 0x23
#define Q20_FMT_NV21 0x11
#define Q20_FMT_YV12 0x32315659

struct q20_yuv_planes {
    size_t y, cb, cr;       /* byte offsets from the start of the buffer */
    size_t ystride, cstride;
    size_t step;            /* 2: Cb and Cr interleaved, 1: planar */
};

static inline int q20_yuv_format(int format)
{
    return format == Q20_FMT_YCBCR_420_888 || format == Q20_FMT_NV21 || format == Q20_FMT_YV12;
}

static inline size_t q20_yuv_align(size_t v, size_t a)
{
    return (v + a - 1) / a * a;
}

/* Bytes of a w x h buffer and its Y stride (the handle's width); 0 for a bad size or format. */
static inline size_t q20_yuv_size(int w, int h, int format, int *stride)
{
    size_t ys, chroma_lines;

    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || !q20_yuv_format(format))
        return 0;
    chroma_lines = ((size_t)h + 1) / 2;
    if (format == Q20_FMT_YV12) {
        ys = q20_yuv_align((size_t)w, 16);
        *stride = (int)ys;
        return ys * (size_t)h + 2 * q20_yuv_align(ys / 2, 16) * chroma_lines;
    }
    ys = q20_yuv_align((size_t)w, 2);
    *stride = (int)ys;
    return ys * (size_t)h + ys * chroma_lines;
}

/* Plane offsets of a buffer of this format, Y stride and height (the handle's width and height). */
static inline int q20_yuv_layout(int format, int stride, int h, struct q20_yuv_planes *p)
{
    size_t ys = (size_t)stride, lines = (size_t)h, chroma_lines = (lines + 1) / 2;

    if (!q20_yuv_format(format) || stride <= 0 || h <= 0)
        return -1;
    p->y = 0;
    p->ystride = ys;
    if (format == Q20_FMT_YV12) {
        p->cstride = q20_yuv_align(ys / 2, 16);
        p->cr = ys * lines;
        p->cb = p->cr + p->cstride * chroma_lines;
        p->step = 1;
    } else {
        p->cstride = ys;
        p->cr = ys * lines;
        p->cb = p->cr + 1;
        p->step = 2;
    }
    return 0;
}

#endif /* Q20_YUV_H_ */
