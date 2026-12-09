// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * BlackBerry Classic (Q20): the output sizes, frame durations and JPEG buffer size camera.q20 offers for one
 * camera, derived from the sensor modes the kernel lists (engine.h picks the preview and still modes).
 *
 *   Processed outputs (preview, YUV): common sizes up to 1280x960 that the preview mode can fill (it is
 *   binned and scaled on the CPU), at most 30 frames per second.
 *   JPEG: the whole active array, the largest 4:3 and 16:9 pictures inside it, and common smaller sizes.
 *   They come from the still mode (a mode switch: about 0.2 s plus the frame and the encoding).
 *
 * No Android header (the host test checks the lists); metadata.c turns them into the stream map.
 */
#pragma once

#include <stdint.h>

#include "v4l2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define Q20_MAX_SIZES 16

struct q20_size {
    int w, h;
};

struct q20_stream_cfg {
    int active_w, active_h;
    int n_proc;
    struct q20_size proc[Q20_MAX_SIZES];
    int n_jpeg;
    struct q20_size jpeg[Q20_MAX_SIZES];
    int64_t proc_min_ns;               /* min frame duration of every processed size */
    int64_t jpeg_min_ns[Q20_MAX_SIZES];
    int64_t jpeg_stall_ns[Q20_MAX_SIZES];
    int32_t jpeg_max_bytes;            /* android.jpeg.maxSize: JPEG + EXIF + the blob trailer */
    int n_fps;
    int32_t fps[4][2];                 /* android.control.aeAvailableTargetFpsRanges */
    int64_t max_frame_ns;              /* android.sensor.info.maxFrameDuration */
};

/* 0, or -EINVAL when the modes are unusable. */
int q20_streams_build(const struct q20_node_info *node, int preview_mode, int still_mode, struct q20_stream_cfg *cfg);
int q20_streams_has_proc(const struct q20_stream_cfg *cfg, int w, int h);
int q20_streams_has_jpeg(const struct q20_stream_cfg *cfg, int w, int h);

#ifdef __cplusplus
}
#endif
