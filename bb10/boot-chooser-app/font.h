/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app — bitmap font tables. This header only declares the table layout and is project code.
 * The glyph data it declares (font_data.c, generated at build time by make-font.py and not kept in the repository)
 * is derived from the DejaVu Sans and DejaVu Sans Bold fonts of the DejaVu Fonts project
 * (https://dejavu-fonts.github.io/). That data is not under the Apache licence above: it is covered by the
 * Bitstream Vera / DejaVu notice in FONT-LICENSE.txt, which ships inside the BAR next to the app. */
#ifndef FONT_H
#define FONT_H

struct bitmap_glyph {
    int cp;          /* Unicode code point */
    short w, h;      /* coverage bitmap size */
    short ox, oy;    /* bitmap offset from the pen position; oy is measured down from the ascender line */
    short adv;       /* advance in pixels */
    int off;         /* offset into FONT_BITS (w*h bytes, 0..255 coverage) */
};

struct bitmap_font {
    int size, ascent, descent, count;
    const struct bitmap_glyph *glyphs;
};

extern const unsigned char FONT_BITS[];
extern const struct bitmap_font F_SMALL, F_BODY, F_BODYB, F_TITLE, F_HEAD;

#endif
