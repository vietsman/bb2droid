// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/* BlackBerry Classic (Q20): JPEG stills and EXIF of camera.q20. What it does and why: jpeg.h. */
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include <jpeglib.h>

#include "jpeg.h"

/* ------------------------------------------------------------------ encoder */

struct q20_dest {
    struct jpeg_destination_mgr pub;
    uint8_t *dst;
    size_t cap;
    int overflow;
    JOCTET spill[4096];  /* where the output goes once dst is full (discarded) */
};

struct q20_err {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
};

static void dest_init(j_compress_ptr cinfo)
{
    struct q20_dest *d = (struct q20_dest *)cinfo->dest;

    d->pub.next_output_byte = d->dst;
    d->pub.free_in_buffer = d->cap;
}

static boolean dest_empty(j_compress_ptr cinfo)
{
    struct q20_dest *d = (struct q20_dest *)cinfo->dest;

    /* dst is full: keep the encoder running into the spill buffer and report -ENOSPC at the end. */
    d->overflow = 1;
    d->pub.next_output_byte = d->spill;
    d->pub.free_in_buffer = sizeof(d->spill);
    return TRUE;
}

static void dest_term(j_compress_ptr cinfo)
{
    (void)cinfo;
}

static void err_exit(j_common_ptr cinfo)
{
    struct q20_err *e = (struct q20_err *)cinfo->err;

    longjmp(e->jump, 1);
}

static void err_output(j_common_ptr cinfo)
{
    (void)cinfo; /* no stderr in the camera provider */
}

int q20_jpeg_encode(struct q20_rowsrc *src, int out_w, int out_h, int quality, const uint8_t *app1,
                    size_t app1_len, uint8_t *dst, size_t cap)
{
    struct jpeg_compress_struct cinfo;
    struct q20_err jerr;
    struct q20_dest dest;
    int rc;

    if (src == NULL || dst == NULL || out_w <= 0 || out_h <= 0 || cap < 1024 || app1_len > Q20_EXIF_MAX)
        return -EINVAL;
    memset(&cinfo, 0, sizeof(cinfo));
    memset(&dest, 0, sizeof(dest));
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = err_exit;
    jerr.pub.output_message = err_output;
    if (setjmp(jerr.jump)) {
        jpeg_destroy_compress(&cinfo);
        return -EIO;
    }
    jpeg_create_compress(&cinfo);
    dest.pub.init_destination = dest_init;
    dest.pub.empty_output_buffer = dest_empty;
    dest.pub.term_destination = dest_term;
    dest.dst = dst;
    dest.cap = cap;
    cinfo.dest = &dest.pub;
    cinfo.image_width = (JDIMENSION)out_w;
    cinfo.image_height = (JDIMENSION)out_h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality < 1 ? 1 : quality > 100 ? 100 : quality, TRUE);
    cinfo.dct_method = JDCT_ISLOW;
    /* EXIF files carry APP1 right after SOI, without the JFIF APP0. */
    cinfo.write_JFIF_header = app1 == NULL;
    jpeg_start_compress(&cinfo, TRUE);
    if (app1 != NULL && app1_len > 0)
        jpeg_write_marker(&cinfo, JPEG_APP0 + 1, app1, (unsigned int)app1_len);
    while (cinfo.next_scanline < cinfo.image_height) {
        const uint8_t *line = q20_rowsrc_next(src);
        JSAMPROW row;
        if (line == NULL)
            break;
        row = (JSAMPROW)line;
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    if (cinfo.next_scanline < cinfo.image_height) {
        /* The source ran out early (cannot happen with matching sizes): abandon. */
        jpeg_destroy_compress(&cinfo);
        return -EIO;
    }
    jpeg_finish_compress(&cinfo);
    rc = dest.overflow ? -ENOSPC : (int)(cap - dest.pub.free_in_buffer);
    jpeg_destroy_compress(&cinfo);
    return rc;
}

/* ------------------------------------------------------------------ EXIF */

enum { T_BYTE = 1, T_ASCII = 2, T_SHORT = 3, T_LONG = 4, T_RATIONAL = 5, T_UNDEFINED = 7 };

struct entry {
    uint16_t tag, type;
    uint32_t count;
    uint8_t data[24]; /* little-endian value bytes */
    size_t size;
};

struct ifd {
    struct entry e[24];
    int n;
};

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static struct entry *add(struct ifd *ifd, uint16_t tag, uint16_t type, uint32_t count, size_t size)
{
    struct entry *e = &ifd->e[ifd->n++];

    memset(e, 0, sizeof(*e));
    e->tag = tag;
    e->type = type;
    e->count = count;
    e->size = size;
    return e;
}

static void add_ascii(struct ifd *ifd, uint16_t tag, const char *s)
{
    size_t n = strlen(s) + 1;
    struct entry *e;

    if (n > sizeof(e->data))
        n = sizeof(e->data);
    e = add(ifd, tag, T_ASCII, (uint32_t)n, n);
    memcpy(e->data, s, n - 1);
}

static void add_short(struct ifd *ifd, uint16_t tag, uint32_t v)
{
    put16(add(ifd, tag, T_SHORT, 1, 2)->data, v);
}

static void add_long(struct ifd *ifd, uint16_t tag, uint32_t v)
{
    put32(add(ifd, tag, T_LONG, 1, 4)->data, v);
}

static void add_rational(struct ifd *ifd, uint16_t tag, uint32_t num, uint32_t den)
{
    struct entry *e = add(ifd, tag, T_RATIONAL, 1, 8);

    put32(e->data, num);
    put32(e->data + 4, den ? den : 1);
}

static void add_undefined(struct ifd *ifd, uint16_t tag, const void *v, size_t n)
{
    memcpy(add(ifd, tag, T_UNDEFINED, (uint32_t)n, n)->data, v, n);
}

static size_t ifd_size(const struct ifd *ifd)
{
    size_t size = 2 + 12 * (size_t)ifd->n + 4;
    int i;

    for (i = 0; i < ifd->n; i++)
        if (ifd->e[i].size > 4)
            size += (ifd->e[i].size + 1) & ~(size_t)1;
    return size;
}

/* Writes ifd at tiff + off; next: offset of the following IFD or 0. Entries must be in tag order. */
static void ifd_write(const struct ifd *ifd, uint8_t *tiff, uint32_t off, uint32_t next)
{
    uint8_t *p = tiff + off;
    uint32_t data = off + 2 + 12 * (uint32_t)ifd->n + 4;
    int i;

    put16(p, (uint32_t)ifd->n);
    p += 2;
    for (i = 0; i < ifd->n; i++, p += 12) {
        const struct entry *e = &ifd->e[i];
        put16(p, e->tag);
        put16(p + 2, e->type);
        put32(p + 4, e->count);
        memset(p + 8, 0, 4);
        if (e->size <= 4) {
            memcpy(p + 8, e->data, e->size);
        } else {
            put32(p + 8, data);
            memcpy(tiff + data, e->data, e->size);
            if (e->size & 1)
                tiff[data + e->size] = 0;
            data += (uint32_t)((e->size + 1) & ~(size_t)1);
        }
    }
    put32(p, next);
}

static uint16_t exif_orientation(int deg)
{
    switch (((deg % 360) + 360) % 360) {
    case 90: return 6;
    case 180: return 3;
    case 270: return 8;
    default: return 1;
    }
}

int q20_exif_build(const struct q20_exif *x, const uint8_t *thumb, size_t thumb_len, uint8_t *dst, size_t cap)
{
    static const char header[6] = {'E', 'x', 'i', 'f', 0, 0};
    struct ifd ifd0, exif, ifd1;
    struct entry *exif_ptr, *thumb_ptr = NULL;
    char when[20];
    struct tm tm;
    uint32_t off0 = 8, off_exif, off1 = 0, off_thumb = 0;
    size_t total;
    uint8_t *tiff;
    uint32_t exp_num, exp_den;

    memset(&ifd0, 0, sizeof(ifd0));
    memset(&exif, 0, sizeof(exif));
    memset(&ifd1, 0, sizeof(ifd1));
    if (localtime_r(&x->when, &tm) == NULL)
        memset(&tm, 0, sizeof(tm));
    snprintf(when, sizeof(when), "%04d:%02d:%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec);

    add_ascii(&ifd0, 0x010F, x->make ? x->make : "");
    add_ascii(&ifd0, 0x0110, x->model ? x->model : "");
    add_short(&ifd0, 0x0112, exif_orientation(x->orientation_deg));
    add_rational(&ifd0, 0x011A, 72, 1);
    add_rational(&ifd0, 0x011B, 72, 1);
    add_short(&ifd0, 0x0128, 2);
    add_ascii(&ifd0, 0x0132, when);
    add_short(&ifd0, 0x0213, 1);
    exif_ptr = add(&ifd0, 0x8769, T_LONG, 1, 4);

    /* Exposure as 1/n s when shorter than a second. */
    if (x->exposure_ns > 0 && x->exposure_ns < 1000000000LL) {
        exp_num = 1;
        exp_den = (uint32_t)((1000000000LL + x->exposure_ns / 2) / x->exposure_ns);
    } else {
        exp_num = (uint32_t)(x->exposure_ns / 1000000LL);
        exp_den = 1000;
    }
    add_rational(&exif, 0x829A, exp_num, exp_den);
    add_rational(&exif, 0x829D, (uint32_t)(x->fnumber * 100.0f + 0.5f), 100);
    add_short(&exif, 0x8827, (uint32_t)(x->iso > 0 ? x->iso : 100));
    add_undefined(&exif, 0x9000, "0220", 4);
    add_ascii(&exif, 0x9003, when);
    add_ascii(&exif, 0x9004, when);
    add_undefined(&exif, 0x9101, "\1\2\3\0", 4);
    add_short(&exif, 0x9209, x->flash_fired ? 1 : 0);
    add_rational(&exif, 0x920A, (uint32_t)(x->focal_mm * 100.0f + 0.5f), 100);
    add_undefined(&exif, 0xA000, "0100", 4);
    add_short(&exif, 0xA001, 1);
    add_long(&exif, 0xA002, (uint32_t)x->width);
    add_long(&exif, 0xA003, (uint32_t)x->height);
    add_short(&exif, 0xA403, x->wb_manual ? 1 : 0);

    off_exif = off0 + (uint32_t)ifd_size(&ifd0);
    total = off_exif + ifd_size(&exif);
    if (thumb != NULL && thumb_len > 0) {
        add_short(&ifd1, 0x0103, 6);
        thumb_ptr = add(&ifd1, 0x0201, T_LONG, 1, 4);
        add_long(&ifd1, 0x0202, (uint32_t)thumb_len);
        off1 = (uint32_t)total;
        total += ifd_size(&ifd1);
        off_thumb = (uint32_t)total;
        total += thumb_len;
    }
    if (sizeof(header) + total > cap || sizeof(header) + total > Q20_EXIF_MAX)
        return -ENOSPC;
    put32(exif_ptr->data, off_exif);
    if (thumb_ptr != NULL)
        put32(thumb_ptr->data, off_thumb);

    memcpy(dst, header, sizeof(header));
    tiff = dst + sizeof(header);
    memset(tiff, 0, total);
    tiff[0] = 'I';
    tiff[1] = 'I';
    put16(tiff + 2, 42);
    put32(tiff + 4, off0);
    ifd_write(&ifd0, tiff, off0, off1);
    ifd_write(&exif, tiff, off_exif, 0);
    if (thumb_ptr != NULL) {
        ifd_write(&ifd1, tiff, off1, 0);
        memcpy(tiff + off_thumb, thumb, thumb_len);
    }
    return (int)(sizeof(header) + total);
}
