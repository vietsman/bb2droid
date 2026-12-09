// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/* BlackBerry Classic (Q20): output sizes of camera.q20. What and why: streams.h. */
#include <errno.h>
#include <string.h>

#include "streams.h"

/* Processed sizes on offer (when the preview mode can fill them). */
static const struct q20_size k_proc[] = {
    {1280, 960}, {1280, 720}, {1024, 768}, {960, 720}, {960, 540}, {800, 600}, {800, 480}, {720, 480},
    {640, 480}, {640, 360}, {352, 288}, {320, 240}, {176, 144},
};
/* Smaller JPEG sizes on offer (the large ones are computed from the active array). */
static const struct q20_size k_jpeg[] = {
    {2048, 1536}, {1920, 1080}, {1600, 1200}, {1280, 960}, {1280, 720}, {640, 480}, {320, 240},
};

static int add_size(struct q20_size *list, int *n, int w, int h)
{
    int i;

    if (w < 2 || h < 2 || *n >= Q20_MAX_SIZES)
        return 0;
    for (i = 0; i < *n; i++)
        if (list[i].w == w && list[i].h == h)
            return 0;
    list[*n].w = w;
    list[*n].h = h;
    (*n)++;
    return 1;
}

static void sort_by_area(struct q20_size *list, int n)
{
    int i, j;

    for (i = 1; i < n; i++) {
        struct q20_size s = list[i];
        for (j = i; j > 0 && (long)list[j - 1].w * list[j - 1].h < (long)s.w * s.h; j--)
            list[j] = list[j - 1];
        list[j] = s;
    }
}

int q20_streams_build(const struct q20_node_info *node, int preview_mode, int still_mode, struct q20_stream_cfg *c)
{
    const struct q20_mode *pm, *sm;
    unsigned i;
    int w, h, k;

    memset(c, 0, sizeof(*c));
    if (preview_mode < 0 || preview_mode >= node->n_modes || still_mode < 0 || still_mode >= node->n_modes)
        return -EINVAL;
    pm = &node->modes[preview_mode];
    sm = &node->modes[still_mode];
    c->active_w = sm->width;
    c->active_h = sm->height;

    /* Processed: no more than the preview mode's pixels in either direction (a little upscaling of a crop is
     * accepted: 1280x960 from the rear's 1234x926 4:3 part). */
    for (i = 0; i < sizeof(k_proc) / sizeof(k_proc[0]); i++)
        if (k_proc[i].w <= pm->width && k_proc[i].h <= pm->height + pm->height / 20)
            add_size(c->proc, &c->n_proc, k_proc[i].w, k_proc[i].h);
    sort_by_area(c->proc, c->n_proc);
    c->proc_min_ns = pm->frame_ns > 33333333 ? pm->frame_ns : 33333333;

    /* JPEG: the active array, the largest 4:3 and 16:9 parts of it (multiples of 16 wide), the common ones. */
    add_size(c->jpeg, &c->n_jpeg, c->active_w, c->active_h);
    h = c->active_h & ~7;
    w = (h * 4 / 3) & ~15;
    if (w > c->active_w) {
        w = c->active_w & ~15;
        h = w * 3 / 4;
    } else {
        h = w * 3 / 4;
    }
    add_size(c->jpeg, &c->n_jpeg, w, h);
    w = c->active_w & ~15;
    h = w * 9 / 16;
    if (h > c->active_h) {
        h = c->active_h & ~7;
        w = (h * 16 / 9) & ~15;
        h = w * 9 / 16;
    }
    /* Only when it differs clearly from the whole array (the rear's array is 16:9 already). */
    {
        double a = (double)w / h, b = (double)c->active_w / c->active_h;
        if (a / b < 0.99 || a / b > 1.01)
            add_size(c->jpeg, &c->n_jpeg, w, h);
    }
    for (i = 0; i < sizeof(k_jpeg) / sizeof(k_jpeg[0]); i++)
        if (k_jpeg[i].w <= c->active_w && k_jpeg[i].h <= c->active_h)
            add_size(c->jpeg, &c->n_jpeg, k_jpeg[i].w, k_jpeg[i].h);
    sort_by_area(c->jpeg, c->n_jpeg);
    for (k = 0; k < c->n_jpeg; k++) {
        long px = (long)c->jpeg[k].w * c->jpeg[k].h;
        /* Mode switch, frame, demosaic and encoding on one core: about 1 s for 6 MP, less below 2 MP. */
        c->jpeg_min_ns[k] = px > 2100000 ? 1000000000LL : 500000000LL;
        c->jpeg_stall_ns[k] = c->jpeg_min_ns[k];
    }
    /* JPEG of the largest size at 0.75 byte per pixel (quality 90 of a noisy 6 MP picture stays well below;
     * the encoder lowers the quality when it does not fit), EXIF with thumbnail, the trailer. */
    c->jpeg_max_bytes = (int32_t)((long)c->active_w * c->active_h * 3 / 4 + 65536 + 256);

    c->n_fps = 2;
    c->fps[0][0] = 15;
    c->fps[0][1] = 30;
    c->fps[1][0] = 30;
    c->fps[1][1] = 30;
    c->max_frame_ns = sm->frame_ns > pm->frame_ns ? sm->frame_ns : pm->frame_ns;
    if (c->max_frame_ns < 1000000000LL / 15)
        c->max_frame_ns = 1000000000LL / 15;
    return c->n_proc > 0 && c->n_jpeg > 0 ? 0 : -EINVAL;
}

int q20_streams_has_proc(const struct q20_stream_cfg *c, int w, int h)
{
    int i;

    for (i = 0; i < c->n_proc; i++)
        if (c->proc[i].w == w && c->proc[i].h == h)
            return 1;
    return 0;
}

int q20_streams_has_jpeg(const struct q20_stream_cfg *c, int w, int h)
{
    int i;

    for (i = 0; i < c->n_jpeg; i++)
        if (c->jpeg[i].w == w && c->jpeg[i].h == h)
            return 1;
    return 0;
}
