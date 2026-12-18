/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app — software drawing (see gfx.h). No allocation, no floating point in the hot paths. */
#include <string.h>
#include "gfx.h"

static inline uint32_t blend(uint32_t dst, uint32_t src, unsigned a)
{
    unsigned ia = 255 - a;
    unsigned r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * ia + 127) / 255;
    unsigned g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * ia + 127) / 255;
    unsigned b = ((src & 255) * a + (dst & 255) * ia + 127) / 255;
    return (r << 16) | (g << 8) | b;
}

static inline void put(canvas_t *c, int x, int y, uint32_t col, unsigned a)
{
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || a == 0)
        return;
    uint32_t *p = c->px + (long)y * c->stride + x;
    *p = a >= 255 ? col : blend(*p, col, a);
}

void gfx_fill(canvas_t *c, int x, int y, int w, int h, uint32_t col)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->h ? c->h : y + h;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *p = c->px + (long)yy * c->stride;
        for (int xx = x0; xx < x1; xx++)
            p[xx] = col;
    }
}

/* Coverage (0..255) of pixel (px,py) by a disc of radius r centred at (cx,cy), 4x4 supersampled.
 * Coordinates are in 1/8 pixel units to stay in integers. */
static unsigned disc_cov(int px, int py, int cx8, int cy8, int r8)
{
    int hit = 0;
    long rr = (long)r8 * r8;
    for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
            long dx = px * 8 + 1 + sx * 2 - cx8, dy = py * 8 + 1 + sy * 2 - cy8;
            if (dx * dx + dy * dy <= rr)
                hit++;
        }
    return (unsigned)(hit * 255 / 16);
}

/* Rounded rectangle: the four corner squares are antialiased, the rest is filled directly */
static void round_fill(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    gfx_fill(c, x + r, y, w - 2 * r, h, col);
    gfx_fill(c, x, y + r, r, h - 2 * r, col);
    gfx_fill(c, x + w - r, y + r, r, h - 2 * r, col);
    for (int corner = 0; corner < 4; corner++) {
        int ox = corner & 1 ? x + w - r : x, oy = corner & 2 ? y + h - r : y;
        int cx8 = (corner & 1 ? x + w - r : x + r) * 8, cy8 = (corner & 2 ? y + h - r : y + r) * 8;
        for (int yy = oy; yy < oy + r; yy++)
            for (int xx = ox; xx < ox + r; xx++)
                put(c, xx, yy, col, disc_cov(xx, yy, cx8, cy8, r * 8));
    }
}

void gfx_round(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col, int line)
{
    if (line <= 0) {
        round_fill(c, x, y, w, h, r, col);
        return;
    }
    /* outline: straight edges plus antialiased ring corners */
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    gfx_fill(c, x + r, y, w - 2 * r, line, col);
    gfx_fill(c, x + r, y + h - line, w - 2 * r, line, col);
    gfx_fill(c, x, y + r, line, h - 2 * r, col);
    gfx_fill(c, x + w - line, y + r, line, h - 2 * r, col);
    for (int corner = 0; corner < 4; corner++) {
        int ox = corner & 1 ? x + w - r : x, oy = corner & 2 ? y + h - r : y;
        int cx8 = (corner & 1 ? x + w - r : x + r) * 8, cy8 = (corner & 2 ? y + h - r : y + r) * 8;
        for (int yy = oy; yy < oy + r; yy++)
            for (int xx = ox; xx < ox + r; xx++) {
                int outer = (int)disc_cov(xx, yy, cx8, cy8, r * 8);
                int inner = r > line ? (int)disc_cov(xx, yy, cx8, cy8, (r - line) * 8) : 0;
                int a = outer - inner;
                if (a > 0)
                    put(c, xx, yy, col, (unsigned)a);
            }
    }
}

void gfx_circle(canvas_t *c, int cx, int cy, int r, uint32_t col)
{
    for (int yy = cy - r; yy <= cy + r; yy++)
        for (int xx = cx - r; xx <= cx + r; xx++)
            put(c, xx, yy, col, disc_cov(xx, yy, cx * 8 + 4, cy * 8 + 4, r * 8));
}

/* UTF-8 decoding of one character; *n gets the byte count (at least 1) */
static int utf8(const char *s, int left, int *n)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80 || left < 2) { *n = 1; return u[0] < 0x80 ? u[0] : '?'; }
    if ((u[0] & 0xe0) == 0xc0) { *n = 2; return ((u[0] & 0x1f) << 6) | (u[1] & 0x3f); }
    if ((u[0] & 0xf0) == 0xe0 && left >= 3) { *n = 3; return ((u[0] & 0x0f) << 12) | ((u[1] & 0x3f) << 6) | (u[2] & 0x3f); }
    *n = 1;
    return '?';
}

static const struct bitmap_glyph *glyph(const struct bitmap_font *f, int cp)
{
    if (cp >= 32 && cp < 127)
        return &f->glyphs[cp - 32];
    for (int i = 95; i < f->count; i++)
        if (f->glyphs[i].cp == cp)
            return &f->glyphs[i];
    return &f->glyphs['?' - 32];
}

int gfx_text_widthn(const struct bitmap_font *f, const char *s, int n)
{
    int w = 0, k;
    for (int i = 0; i < n && s[i]; i += k)
        w += glyph(f, utf8(s + i, n - i, &k))->adv;
    return w;
}

int gfx_text_width(const struct bitmap_font *f, const char *s) { return gfx_text_widthn(f, s, (int)strlen(s)); }

int gfx_textn(canvas_t *c, const struct bitmap_font *f, int x, int y, uint32_t col, const char *s, int n)
{
    int pen = x, k;
    for (int i = 0; i < n && s[i]; i += k) {
        const struct bitmap_glyph *g = glyph(f, utf8(s + i, n - i, &k));
        const unsigned char *b = FONT_BITS + g->off;
        int gx = pen + g->ox, gy = y - f->ascent + g->oy;
        for (int yy = 0; yy < g->h; yy++)
            for (int xx = 0; xx < g->w; xx++)
                put(c, gx + xx, gy + yy, col, b[yy * g->w + xx]);
        pen += g->adv;
    }
    return pen - x;
}

int gfx_text(canvas_t *c, const struct bitmap_font *f, int x, int y, uint32_t col, const char *s)
{
    return gfx_textn(c, f, x, y, col, s, (int)strlen(s));
}

int gfx_text_fit(canvas_t *c, const struct bitmap_font *f, int x, int y, int w, uint32_t col, const char *s)
{
    int n = (int)strlen(s);
    if (gfx_text_widthn(f, s, n) <= w)
        return gfx_textn(c, f, x, y, col, s, n);
    int ell = gfx_text_width(f, "\xe2\x80\xa6");
    while (n > 0 && gfx_text_widthn(f, s, n) + ell > w) {
        n--;
        while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80) n--;   /* stay on a character boundary */
    }
    int adv = gfx_textn(c, f, x, y, col, s, n);
    return adv + gfx_text(c, f, x + adv, y, col, "\xe2\x80\xa6");
}

int gfx_wrap(canvas_t *c, const struct bitmap_font *f, int x, int y, int w, int line_h, uint32_t col, const char *s,
             int max_lines)
{
    int lines = 0;
    while (*s) {
        while (*s == ' ') s++;
        if (!*s) break;
        /* longest prefix that fits, broken at a space; a hard newline ends the line */
        int n = 0, best = 0;
        while (s[n] && s[n] != '\n') {
            int k = n;
            while (s[k] && s[k] != ' ' && s[k] != '\n') k++;
            if (gfx_text_widthn(f, s, k) > w) break;
            best = k;
            n = k;
            if (s[n] == ' ') n++;
        }
        if (best == 0) {   /* a single word wider than the line: cut it */
            best = 1;
            while (s[best] && s[best] != '\n' && gfx_text_widthn(f, s, best + 1) <= w) best++;
        }
        lines++;
        if (max_lines > 0 && lines == max_lines && s[best] && s[best] != '\n') {
            /* last allowed line and text remains: cut so that an ellipsis fits */
            if (c) {
                int ell = gfx_text_width(f, "\xe2\x80\xa6"), m = best;
                while (m > 0 && gfx_text_widthn(f, s, m) + ell > w) m--;
                int adv = gfx_textn(c, f, x, y, col, s, m);
                gfx_text(c, f, x + adv, y, col, "\xe2\x80\xa6");
            }
            return lines;
        }
        if (c)
            gfx_textn(c, f, x, y, col, s, best);
        y += line_h;
        s += best;
        if (*s == '\n') s++;
        if (max_lines > 0 && lines >= max_lines) break;
    }
    return lines;
}
