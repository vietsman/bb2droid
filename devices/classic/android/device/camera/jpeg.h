// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * BlackBerry Classic (Q20): JPEG stills of camera.q20. libjpeg-turbo (external/libjpeg-turbo, NEON on ARM) pulls
 * the picture line by line from the image pipeline (isp.h), so no full-size RGB or YUV copy of an 8 MP still is
 * ever held. A minimal EXIF block goes in front: make, model, orientation, times, exposure, ISO, aperture, focal
 * length, flash, white balance, size, and a small thumbnail when the request asks for one. The pixels are not
 * rotated; android.jpeg.orientation becomes the EXIF orientation, as the camera HAL contract allows.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "isp.h"

#ifdef __cplusplus
extern "C" {
#endif

struct q20_exif {
    const char *make;
    const char *model;
    int orientation_deg;   /* 0, 90, 180, 270: clockwise rotation that shows the picture upright */
    int64_t exposure_ns;
    int iso;
    float fnumber;
    float focal_mm;
    int flash_fired;
    int wb_manual;         /* 0: auto white balance */
    int width, height;
    time_t when;           /* local time of the capture */
};

/*
 * Encodes the out_w x out_h picture of src (all its lines; src is consumed) at quality 1..100 into dst.
 * app1: a complete EXIF payload (from q20_exif_build) or NULL. Returns the JPEG length, -ENOSPC when it does
 * not fit in cap bytes, or another negative errno (-EIO for an encoder error).
 */
int q20_jpeg_encode(struct q20_rowsrc *src, int out_w, int out_h, int quality, const uint8_t *app1,
                    size_t app1_len, uint8_t *dst, size_t cap);

/* Builds the EXIF APP1 payload ("Exif\0\0" + TIFF) with an optional JPEG thumbnail. Returns its length or
 * -ENOSPC (cap too small; the APP1 marker holds at most 65533 bytes). */
int q20_exif_build(const struct q20_exif *exif, const uint8_t *thumb, size_t thumb_len, uint8_t *dst, size_t cap);

/* Largest APP1 payload a JPEG marker can carry. */
#define Q20_EXIF_MAX 65533

#ifdef __cplusplus
}
#endif
