// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * Stand-in for ../jpeg.c in the capture test (test_capture.c) on machines without libjpeg: it pulls every line of
 * the picture from the row source, as the real encoder does, and writes a marker-only "JPEG" (SOI, the line
 * count, EOI). test_jpeg.c tests the real encoder.
 */
#include <errno.h>
#include <string.h>

#include "jpeg.h"

int q20_jpeg_encode(struct q20_rowsrc *src, int out_w, int out_h, int quality, const uint8_t *app1,
                    size_t app1_len, uint8_t *dst, size_t cap)
{
    int lines = 0;

    (void)quality;
    (void)app1;
    (void)app1_len;
    if (src == NULL || dst == NULL || out_w <= 0 || out_h <= 0 || cap < 16)
        return -EINVAL;
    while (q20_rowsrc_next(src) != NULL)
        lines++;
    if (lines != out_h)
        return -EIO;
    dst[0] = 0xFF;
    dst[1] = 0xD8;
    memcpy(dst + 2, &lines, sizeof(lines));
    dst[6] = 0xFF;
    dst[7] = 0xD9;
    return 8;
}

int q20_exif_build(const struct q20_exif *exif, const uint8_t *thumb, size_t thumb_len, uint8_t *dst, size_t cap)
{
    (void)exif;
    (void)thumb;
    (void)thumb_len;
    if (cap < 6)
        return -ENOSPC;
    memcpy(dst, "Exif\0\0", 6);
    return 6;
}
