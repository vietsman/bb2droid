/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app — software drawing on a 32-bit framebuffer. Pixels are 0xXXRRGGBB in a uint32_t, which
 * is SCREEN_FORMAT_RGBX8888 in memory on the (little-endian) device and what the host test writes to PPM. */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>
#include "font.h"

typedef struct {
    uint32_t *px;
    int w, h, stride;   /* stride in pixels */
} canvas_t;

#define RGB(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))

void gfx_fill(canvas_t *c, int x, int y, int w, int h, uint32_t col);
/* Rounded rectangle with antialiased corners; if line > 0 only an outline of that width */
void gfx_round(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col, int line);
void gfx_circle(canvas_t *c, int cx, int cy, int r, uint32_t col);
/* UTF-8 text with its baseline at y; returns the advance. Unknown characters draw as '?'. */
int gfx_text(canvas_t *c, const struct bitmap_font *f, int x, int y, uint32_t col, const char *s);
int gfx_text_width(const struct bitmap_font *f, const char *s);
/* Same, at most n bytes of s */
int gfx_textn(canvas_t *c, const struct bitmap_font *f, int x, int y, uint32_t col, const char *s, int n);
int gfx_text_widthn(const struct bitmap_font *f, const char *s, int n);
/* Draws s word-wrapped into width w starting with the first baseline at y; returns the number of lines.
 * line_h = distance between baselines. max_lines 0 = no limit (the last allowed line ends with an ellipsis). */
int gfx_wrap(canvas_t *c, const struct bitmap_font *f, int x, int y, int w, int line_h, uint32_t col, const char *s,
             int max_lines);
/* Text that does not fit in w is cut with an ellipsis */
int gfx_text_fit(canvas_t *c, const struct bitmap_font *f, int x, int y, int w, uint32_t col, const char *s);

#endif
