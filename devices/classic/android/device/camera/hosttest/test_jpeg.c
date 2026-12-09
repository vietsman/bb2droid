// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * Host test of the JPEG stills of camera.q20 (../jpeg.c with ../isp.c): a synthetic raw frame is encoded through
 * the row source, decoded again with libjpeg and checked (size, colours, EXIF orientation and fields, thumbnail,
 * a buffer too small). Needs libjpeg (libjpeg-turbo) headers and library; run.sh builds it where pkg-config finds
 * one and says so when it does not. Also prints the time of the pipeline and the encoder on this computer.
 *
 *   test_jpeg [case ...]
 */
#define _GNU_SOURCE 1
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <jpeglib.h>

#include "isp.h"
#include "jpeg.h"

FILE *q20_test_log;
static int g_failed;
static const char *g_case;

#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (!(cond)) {                                                \
            fprintf(stderr, "FAIL %s line %d: ", g_case, __LINE__);   \
            fprintf(stderr, __VA_ARGS__);                             \
            fputc('\n', stderr);                                      \
            g_failed = 1;                                             \
        }                                                             \
    } while (0)

static double now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void pack(uint8_t *line, int x, int v)
{
    uint8_t *g = line + (x >> 2) * 5;
    int k = x & 3;

    g[k] = (uint8_t)(v >> 2);
    g[4] = (uint8_t)((g[4] & ~(3 << (2 * k))) | ((v & 3) << (2 * k)));
}

/* Left half red, right half blue, a grey band at the bottom; GBRG, MIPI RAW10, black 64. */
static struct q20_raw make_raw(int w, int h)
{
    int stride = (((w * 10 + 7) / 8) + 7) & ~7, x, y;
    uint8_t *d = calloc((size_t)stride, (size_t)h);
    struct q20_raw r;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int c = (y & 1) ? ((x & 1) ? 1 : 0) : ((x & 1) ? 2 : 1);
            float rad;
            if (y > h * 3 / 4)
                rad = 0.3f;
            else if (x < w / 2)
                rad = c == 0 ? 0.7f : 0.08f;
            else
                rad = c == 2 ? 0.7f : 0.08f;
            pack(d + (size_t)y * stride, x, 64 + (int)(rad * 900));
        }
    r.data = d;
    r.width = w;
    r.height = h;
    r.stride = stride;
    r.order = Q20_BAYER_GBRG;
    r.packing = Q20_RAW10_MIPI;
    return r;
}

static void tone(struct q20_tone *t)
{
    memset(t, 0, sizeof(*t));
    t->black = 64;
    t->white = 1023;
    t->gain[0] = t->gain[1] = t->gain[2] = 1.0f;
    t->saturation = 1.25f;
    q20_tone_build(t);
}

struct err {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
};

static void err_exit(j_common_ptr c)
{
    longjmp(((struct err *)c->err)->jump, 1);
}

/* Decodes; returns RGB pixels (malloc) or NULL. */
static uint8_t *decode(const uint8_t *data, size_t len, int *w, int *h)
{
    struct jpeg_decompress_struct d;
    struct err e;
    uint8_t *volatile out = NULL;

    d.err = jpeg_std_error(&e.pub);
    e.pub.error_exit = err_exit;
    if (setjmp(e.jump)) {
        jpeg_destroy_decompress(&d);
        free(out);
        return NULL;
    }
    jpeg_create_decompress(&d);
    jpeg_mem_src(&d, (unsigned char *)data, (unsigned long)len);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    jpeg_start_decompress(&d);
    *w = (int)d.output_width;
    *h = (int)d.output_height;
    out = malloc((size_t)*w * *h * 3);
    while (d.output_scanline < d.output_height) {
        JSAMPROW row = out + (size_t)d.output_scanline * *w * 3;
        jpeg_read_scanlines(&d, &row, 1);
    }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    return out;
}

/* The EXIF payload in the JPEG (after "Exif\0\0"), or NULL. */
static const uint8_t *find_exif(const uint8_t *j, size_t len, size_t *tiff_len)
{
    size_t i = 2;

    while (i + 4 < len && j[i] == 0xFF) {
        int marker = j[i + 1];
        size_t seg = ((size_t)j[i + 2] << 8) | j[i + 3];
        if (marker == 0xE1 && seg > 8 && !memcmp(j + i + 4, "Exif\0\0", 6)) {
            *tiff_len = seg - 8;
            return j + i + 10;
        }
        if (marker == 0xDA)
            break;
        i += 2 + seg;
    }
    return NULL;
}

static unsigned rd16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

static unsigned rd32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
}

/* Value (or offset) of a tag in the IFD at off; returns 0 when absent. */
static int ifd_tag(const uint8_t *t, size_t len, unsigned off, unsigned tag, unsigned *value, unsigned *next)
{
    unsigned n, i;

    if (off + 2 > len)
        return 0;
    n = rd16(t + off);
    if (next && off + 2 + 12 * n + 4 <= len)
        *next = rd32(t + off + 2 + 12 * n);
    for (i = 0; i < n && off + 2 + 12 * (i + 1) <= len; i++) {
        const uint8_t *e = t + off + 2 + 12 * i;
        if (rd16(e) == tag) {
            *value = rd16(e + 2) == 3 ? rd16(e + 8) : rd32(e + 8);
            return 1;
        }
    }
    return 0;
}

static void case_still_round_trip(void)
{
    struct q20_raw raw = make_raw(1640, 926);
    struct q20_rect crop = {0, 0, 1640, 926};
    struct q20_tone t;
    struct q20_rowsrc *src;
    struct q20_exif ex;
    static uint8_t app1[Q20_EXIF_MAX], thumb[65536];
    size_t cap = 4 << 20, tl = 0;
    uint8_t *out = malloc(cap), *rgb;
    int n, w, h, thumb_len, app1_len;
    unsigned v, next = 0, exif_off = 0;
    const uint8_t *tiff;

    tone(&t);
    CHECK(q20_rowsrc_new(&src, &raw, &crop, &t, 160, 90, 0) == 0, "thumbnail source");
    thumb_len = q20_jpeg_encode(src, 160, 90, 85, NULL, 0, thumb, sizeof(thumb));
    q20_rowsrc_free(src);
    CHECK(thumb_len > 100 && thumb_len < 60000, "thumbnail %d bytes", thumb_len);
    memset(&ex, 0, sizeof(ex));
    ex.make = "BlackBerry";
    ex.model = "BlackBerry Classic";
    ex.orientation_deg = 90;
    ex.exposure_ns = 16000000;
    ex.iso = 200;
    ex.fnumber = 2.2f;
    ex.focal_mm = 3.5f;
    ex.width = 1280;
    ex.height = 720;
    ex.when = time(NULL);
    app1_len = q20_exif_build(&ex, thumb, (size_t)thumb_len, app1, sizeof(app1));
    CHECK(app1_len > thumb_len && app1_len <= Q20_EXIF_MAX, "EXIF %d bytes", app1_len);
    CHECK(q20_rowsrc_new(&src, &raw, &crop, &t, 1280, 720, 1) == 0, "source");
    n = q20_jpeg_encode(src, 1280, 720, 90, app1, (size_t)app1_len, out, cap);
    q20_rowsrc_free(src);
    CHECK(n > 10000, "JPEG %d bytes", n);
    if (n <= 0)
        goto out;
    CHECK(out[0] == 0xFF && out[1] == 0xD8 && out[n - 2] == 0xFF && out[n - 1] == 0xD9, "SOI/EOI");
    rgb = decode(out, (size_t)n, &w, &h);
    CHECK(rgb != NULL && w == 1280 && h == 720, "decoded %dx%d", w, h);
    if (rgb != NULL) {
        const uint8_t *l = rgb + ((size_t)200 * w + 200) * 3, *r = rgb + ((size_t)200 * w + 1000) * 3;
        const uint8_t *g = rgb + ((size_t)680 * w + 640) * 3;
        CHECK(l[0] > l[2] + 80 && r[2] > r[0] + 80, "left red %d,%d,%d right blue %d,%d,%d", l[0], l[1], l[2], r[0],
              r[1], r[2]);
        CHECK(abs(g[0] - g[2]) < 12 && abs(g[0] - g[1]) < 12, "grey band %d %d %d", g[0], g[1], g[2]);
        free(rgb);
    }
    tiff = find_exif(out, (size_t)n, &tl);
    CHECK(tiff != NULL && tiff[0] == 'I' && rd16(tiff + 2) == 42, "EXIF APP1 right after SOI");
    if (tiff != NULL) {
        unsigned ifd0 = rd32(tiff + 4);
        CHECK(ifd_tag(tiff, tl, ifd0, 0x0112, &v, &next) && v == 6, "orientation 90 -> EXIF 6: %u", v);
        CHECK(ifd_tag(tiff, tl, ifd0, 0x8769, &exif_off, NULL), "EXIF IFD pointer");
        CHECK(ifd_tag(tiff, tl, exif_off, 0x8827, &v, NULL) && v == 200, "ISO %u", v);
        CHECK(ifd_tag(tiff, tl, exif_off, 0xA002, &v, NULL) && v == 1280, "width %u", v);
        CHECK(next != 0, "IFD1 for the thumbnail");
        if (next) {
            unsigned toff = 0, tlen = 0;
            CHECK(ifd_tag(tiff, tl, next, 0x0201, &toff, NULL) && ifd_tag(tiff, tl, next, 0x0202, &tlen, NULL) &&
                      tlen == (unsigned)thumb_len && toff + tlen <= tl,
                  "thumbnail offset %u length %u", toff, tlen);
            if (toff + tlen <= tl) {
                int tw, th;
                uint8_t *tp = decode(tiff + toff, tlen, &tw, &th);
                CHECK(tp != NULL && tw == 160 && th == 90, "thumbnail decodes %dx%d", tw, th);
                free(tp);
            }
        }
    }
    /* Too small a buffer: -ENOSPC, not a crash or a truncated file. */
    CHECK(q20_rowsrc_new(&src, &raw, &crop, &t, 1280, 720, 1) == 0, "source");
    CHECK(q20_jpeg_encode(src, 1280, 720, 90, NULL, 0, out, 1500) == -ENOSPC, "-ENOSPC");
    q20_rowsrc_free(src);
out:
    free(out);
    free((void *)raw.data);
}

static void case_exif_limits(void)
{
    struct q20_exif ex;
    static uint8_t big[70000], dst[Q20_EXIF_MAX];
    unsigned v;
    int n;
    static const int deg[] = {0, 90, 180, 270, -90};
    static const unsigned want[] = {1, 6, 3, 8, 8};
    unsigned i;

    memset(&ex, 0, sizeof(ex));
    ex.when = 0;
    CHECK(q20_exif_build(&ex, big, 65500, dst, sizeof(dst)) == -ENOSPC, "a thumbnail over 64 KiB is refused");
    for (i = 0; i < 5; i++) {
        ex.orientation_deg = deg[i];
        n = q20_exif_build(&ex, NULL, 0, dst, sizeof(dst));
        CHECK(n > 0 && ifd_tag(dst + 6, (size_t)n - 6, rd32(dst + 10), 0x0112, &v, NULL) && v == want[i],
              "orientation %d -> %u", deg[i], v);
    }
}

/* Timing on this computer (informative): preview 960x720 RGBA from the binned mode, the 6 MP still. */
static void case_timing(void)
{
    struct q20_raw p = make_raw(1640, 926), s = make_raw(3280, 1852);
    struct q20_rect pc = {205, 0, 1234, 926}, sc = {0, 0, 3280, 1852};
    struct q20_tone t;
    struct q20_rowsrc *src;
    uint8_t *rgba = malloc(960 * 720 * 4), *out = malloc(8 << 20);
    struct q20_image img = {Q20_IMG_RGBA, 960, 720, rgba, 960 * 4, NULL, NULL, NULL, 0, 0, 0};
    double t0, t1, t2;
    int i, n = 0;

    tone(&t);
    t0 = now_ms();
    for (i = 0; i < 10; i++)
        q20_isp_render(&p, &pc, &t, &img, 0);
    t1 = now_ms();
    if (q20_rowsrc_new(&src, &s, &sc, &t, 3280, 1852, 1) == 0) {
        n = q20_jpeg_encode(src, 3280, 1852, 90, NULL, 0, out, 8 << 20);
        q20_rowsrc_free(src);
    }
    t2 = now_ms();
    printf("timing: preview 960x720 RGBA from 1640x926: %.1f ms per frame; still 3280x1852 demosaic+JPEG q90: %.0f ms, "
           "%d bytes\n", (t1 - t0) / 10, t2 - t1, n);
    CHECK(n > 0, "still encoded");
    free(rgba);
    free(out);
    free((void *)p.data);
    free((void *)s.data);
}

static const struct {
    const char *name;
    void (*run)(void);
} k_cases[] = {
    {"still_round_trip", case_still_round_trip},
    {"exif_limits", case_exif_limits},
    {"timing", case_timing},
};

int main(int argc, char **argv)
{
    int failed = 0, ran = 0;
    size_t i;

    for (i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        int wanted = argc < 2, a;
        for (a = 1; a < argc; a++)
            wanted |= !strcmp(argv[a], k_cases[i].name);
        if (!wanted)
            continue;
        ran++;
        g_case = k_cases[i].name;
        g_failed = 0;
        k_cases[i].run();
        if (g_failed) {
            failed++;
            printf("FAIL %s\n", k_cases[i].name);
        } else {
            printf("ok   %s\n", k_cases[i].name);
        }
    }
    printf("CAMERA-HOSTTEST pass=%d fail=%d\n", ran - failed, failed);
    return failed || !ran;
}
