// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// A part of ims-call.c (included once, after its AMR frame tables): what turns sound into AMR
// and AMR-WB frames and back.
//   - WAV files: reading (PCM, 16 bit, one or two channels) and writing (16 bit, one channel).
//   - A sample rate converter (windowed sinc, a table of coefficients for each phase).
//   - The codecs of third_party/ behind two calls: one frame of 20 ms in, one storage-format
//     frame out, and back. Discontinuous transmission both ways: the encoders' own voice
//     activity detection makes SID and NO_DATA frames; the decoders make comfort noise from SID
//     frames and conceal a frame that did not arrive.
//   - A buffer that puts received frames in the order of their RTP timestamps and hands out one
//     every 20 ms.

#ifndef IMS_MEDIA_H
#define IMS_MEDIA_H

#include <math.h>
#include <stdlib.h>

#include "third_party/opencore-amr/amrnb/interf_dec.h"
#include "third_party/opencore-amr/amrnb/interf_enc.h"
#include "third_party/opencore-amr/amrwb/dec_if.h"
#include "third_party/vo-amrwbenc/enc_if.h"

typedef int16_t s16;

#define FRAME_OCTETS_MAX 62u // a storage frame: the header octet and at most 61 octets (AMR-WB 23.85)
#define PCM_FRAME_MAX 320u   // samples in 20 ms at 16 kHz

static u32 wle16(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8; }
static u32 wle32(const u8 *p) { return wle16(p) | wle16(p + 2) << 16; }

// ---------------------------------------------------------------------------------------------
// WAV

struct wav {
    const u8 *pcm; // the samples, little-endian, channels interleaved
    u32 frames, rate, channels;
};

static int rate_ok(u32 r)
{
    return r == 8000u || r == 11025u || r == 12000u || r == 16000u || r == 22050u || r == 24000u || r == 32000u
           || r == 44100u || r == 48000u;
}

// The fmt and data chunks of a RIFF/WAVE file. 0, or a word that says why it cannot be used. A
// data chunk whose size is 0 or passes the end of the file (a file that was not closed) is taken
// to reach the end of the file.
static const char *wav_parse(const u8 *p, size_t n, struct wav *w)
{
    static const u8 PCM_GUID_TAIL[14] = { 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 };
    int fmt = 0;
    memset(w, 0, sizeof(*w));
    if (n < 12u || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4))
        return "not_wav";
    for (size_t i = 12; i + 8u <= n;) {
        const u8 *d = p + i + 8u;
        size_t left = n - i - 8u, len = wle32(p + i + 4u);
        if (!memcmp(p + i, "fmt ", 4)) {
            if (len < 16u || left < 16u)
                return "wav_fmt_short";
            u32 tag = wle16(d), bits = wle16(d + 14);
            w->channels = wle16(d + 2);
            w->rate = wle32(d + 4);
            if (tag == 0xFFFEu) { // WAVE_FORMAT_EXTENSIBLE: the format is the start of a GUID
                if (len < 40u || left < 40u)
                    return "wav_fmt_short";
                if (memcmp(d + 26, PCM_GUID_TAIL, sizeof(PCM_GUID_TAIL)))
                    return "wav_not_pcm";
                tag = wle16(d + 24);
            }
            if (tag != 1u)
                return "wav_not_pcm";
            if (bits != 16u)
                return "wav_not_16_bit";
            if (w->channels < 1u || w->channels > 2u || wle16(d + 12) != 2u * w->channels)
                return "wav_channels";
            if (!rate_ok(w->rate))
                return "wav_rate";
            fmt = 1;
        } else if (!memcmp(p + i, "data", 4)) {
            if (!fmt)
                return "wav_no_fmt";
            if (!len || len > left)
                len = left;
            w->pcm = d;
            w->frames = (u32)(len / (2u * w->channels));
            return w->frames ? 0 : "wav_empty";
        }
        if (len > left)
            break;
        i += 8u + len + (len & 1u);
    }
    return fmt ? "wav_no_data" : "wav_no_fmt";
}

// Sample i as one channel (two channels: their mean).
static s16 wav_sample(const struct wav *w, u32 i)
{
    const u8 *q = w->pcm + (size_t)i * 2u * w->channels;
    int a = (s16)wle16(q);
    return (s16)(w->channels == 2u ? (a + (s16)wle16(q + 2)) / 2 : a);
}

// The 44 octets in front of the samples of a file with one channel of 16 bit.
static void wav_header(u8 *h, u32 rate, u32 data_octets)
{
    static const u8 T[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
                              1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0 };
    const u32 v[3] = { 36u + data_octets, rate, rate * 2u };
    const u32 at[3] = { 4, 24, 28 };
    memcpy(h, T, 44);
    for (u32 k = 0; k < 3u; k++)
        for (u32 j = 0; j < 4u; j++)
            h[at[k] + j] = (u8)(v[k] >> (8u * j));
    for (u32 j = 0; j < 4u; j++)
        h[40u + j] = (u8)(data_octets >> (8u * j));
}

// ---------------------------------------------------------------------------------------------
// Sample rate conversion by a rational factor L/M. Output sample k lies at input position
// k * M / L; it is the sum of the N input samples around that position, each multiplied by a
// sinc that is cut off below half the lower of the two rates and shaped by a Kaiser window. The
// coefficients for each of the L fractional positions are computed once.

#define RS_ZEROS 16.0   // zero crossings of the sinc on each side
#define RS_BETA 7.0     // Kaiser window: about 70 dB
#define RS_CUTOFF 0.45  // of the lower rate
#define RS_TAPS_MAX 256u
#define RS_BUF 2048u

struct rs {
    u32 l, m, n;      // n 0: both rates are the same
    float *h;         // l * n coefficients
    s16 buf[RS_BUF];  // input not used up yet; the next output needs buf[base .. base + n - 1]
    u32 fill, base, phase;
};

static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 60; k++) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-13 * sum)
            break;
    }
    return sum;
}

static void rs_free(struct rs *r)
{
    free(r->h);
    memset(r, 0, sizeof(*r));
}

static int rs_init(struct rs *r, u32 in, u32 out)
{
    const double pi = 3.14159265358979323846;
    u32 a = in, b = out;
    memset(r, 0, sizeof(*r));
    if (!in || !out)
        return -1;
    while (b) {
        u32 t = a % b;
        a = b;
        b = t;
    }
    r->l = out / a;
    r->m = in / a;
    if (in == out)
        return 0;
    double fn = RS_CUTOFF * (out < in ? (double)out / (double)in : 1.0); // the cut-off, in cycles for each input sample
    u32 half = (u32)ceil(RS_ZEROS / (2.0 * fn));
    if (2u * half > RS_TAPS_MAX || r->l > 640u)
        return -1;
    r->n = 2u * half;
    r->h = malloc(sizeof(float) * r->l * r->n);
    if (!r->h)
        return -1;
    for (u32 ph = 0; ph < r->l; ph++) {
        double sum = 0, v[RS_TAPS_MAX];
        for (u32 i = 0; i < r->n; i++) {
            double d = (double)i - (double)(half - 1u) - (double)ph / (double)r->l, x = d / (double)half;
            double win = x * x < 1.0 ? bessel_i0(RS_BETA * sqrt(1.0 - x * x)) / bessel_i0(RS_BETA) : 0.0;
            double arg = 2.0 * pi * fn * d;
            v[i] = (arg > -1e-9 && arg < 1e-9 ? 1.0 : sin(arg) / arg) * win;
            sum += v[i];
        }
        for (u32 i = 0; i < r->n; i++)
            r->h[ph * r->n + i] = (float)(v[i] / sum);
    }
    r->fill = half - 1u; // silence in front: output 0 lies at input 0
    return 0;
}

static u32 rs_room(const struct rs *r) { return RS_BUF - (r->fill - r->base); }

static void rs_push(struct rs *r, const s16 *x, u32 count)
{
    if (r->base) {
        memmove(r->buf, r->buf + r->base, sizeof(s16) * (r->fill - r->base));
        r->fill -= r->base;
        r->base = 0;
    }
    if (count > RS_BUF - r->fill)
        count = RS_BUF - r->fill;
    memcpy(r->buf + r->fill, x, sizeof(s16) * count);
    r->fill += count;
}

// Up to cap output samples from what was pushed; their number.
static u32 rs_pull(struct rs *r, s16 *y, u32 cap)
{
    u32 made = 0;
    if (!r->n) {
        made = r->fill - r->base < cap ? r->fill - r->base : cap;
        memcpy(y, r->buf + r->base, sizeof(s16) * made);
        r->base += made;
        return made;
    }
    while (made < cap && r->base + r->n <= r->fill) {
        const float *h = r->h + r->phase * r->n;
        const s16 *x = r->buf + r->base;
        float acc = 0;
        for (u32 i = 0; i < r->n; i++)
            acc += (float)x[i] * h[i];
        int v = (int)(acc < 0 ? acc - 0.5f : acc + 0.5f);
        y[made++] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        r->phase += r->m;
        r->base += r->phase / r->l;
        r->phase %= r->l;
    }
    return made;
}

// ---------------------------------------------------------------------------------------------
// The codecs. A frame is in storage format: the header octet (type and quality bit) and the data.

static struct {
    int open, wb, dtx;
    void *enc, *dec;
} K;

static void codec_close(void)
{
    if (K.open && K.wb) {
        E_IF_exit(K.enc);
        D_IF_exit(K.dec);
    } else if (K.open) {
        Encoder_Interface_exit(K.enc);
        Decoder_Interface_exit(K.dec);
    }
    memset(&K, 0, sizeof(K));
}

static int codec_open(int wb, int dtx)
{
    if (K.open && K.wb == wb && K.dtx == dtx)
        return 0;
    codec_close();
    K.enc = wb ? E_IF_init() : Encoder_Interface_init(dtx);
    K.dec = wb ? D_IF_init() : Decoder_Interface_init();
    K.wb = wb;
    K.dtx = dtx;
    K.open = K.enc && K.dec;
    return K.open ? 0 : -1;
}

// 20 ms of sound (320 samples for AMR-WB, 160 for AMR) into out (FRAME_OCTETS_MAX); the length.
// What is not a frame of the codec becomes NO_DATA.
static u32 codec_encode(u32 mode, const s16 *pcm, u8 *out)
{
    u8 tmp[128];
    s16 in[PCM_FRAME_MAX]; // a copy: the AMR encoder changes the samples it is given
    memcpy(in, pcm, sizeof(s16) * (K.wb ? 320u : 160u));
    int len = K.wb ? E_IF_encode(K.enc, (int)mode, in, tmp, K.dtx)
                   : Encoder_Interface_Encode(K.enc, (enum Mode)mode, in, tmp, 0);
    u32 ft = (tmp[0] >> 3) & 15u;
    if (len < 1 || !ft_ok(K.wb, ft) || (ft == 14u) || (u32)len != 1u + ft_bytes(K.wb, ft)) {
        out[0] = 0x7C;
        return 1;
    }
    memcpy(out, tmp, (size_t)len);
    out[0] = (u8)(ft << 3 | 4u);
    return (u32)len;
}

// One frame into 20 ms of sound. fr 0: nothing arrived; lost says whether speech is missing (the
// decoder conceals it) or the other side is silent between two SID frames (comfort noise goes on).
static void codec_decode(const u8 *fr, int lost, s16 *pcm)
{
    u8 in[64];
    memset(in, 0, sizeof(in));
    if (fr)
        memcpy(in, fr, 1u + ft_bytes(K.wb, (fr[0] >> 3) & 15u));
    else
        in[0] = (u8)((K.wb && lost ? 14u : 15u) << 3 | 4u);
    if (K.wb)
        D_IF_decode(K.dec, in, pcm, 0);
    else
        Decoder_Interface_Decode(K.dec, in, pcm, 0);
}

// The mode to encode with: the highest one of the answer's mode set that is not above want and
// not above the other side's codec mode request; the lowest of the set when there is none.
static u32 codec_mode(u32 set, u32 want, u32 cmr)
{
    u32 top = cmr < want ? cmr : want, lowest = 0;
    for (u32 m = 9; m-- > 0;)
        if (set & (1u << m)) {
            if (m <= top)
                return m;
            lowest = m;
        }
    return lowest;
}

// ---------------------------------------------------------------------------------------------
// Received frames, in the order of their timestamps. Frame number f is the one whose timestamp
// is ts0 + f * samples. The first frame that arrives is played depth frames later; a frame that
// arrives after its turn is dropped. After three turns with nothing to play and nothing waiting
// (a pause of the speaker, or a longer loss), the next frame that arrives is again given depth
// frames: the delay follows the network at the start of each stretch of speech.

#define JB_SLOTS 64
#define JB_SPARE 12  // frames waiting beyond depth before the oldest are passed over

static struct {
    u8 fr[JB_SLOTS][FRAME_OCTETS_MAX];
    u8 have[JB_SLOTS];
    int started, decoded, in_dtx;
    u32 ts0, samples, depth;
    int next, top; // the frame to play next; one more than the highest frame held
    u32 idle;
    u32 played, speech, sid, concealed, noise, silent, late, repeated, passed_over, moved, restarted, bad_quality;
} J;

static void jb_init(int wb, u32 depth_frames)
{
    memset(&J, 0, sizeof(J));
    J.samples = wb ? 320u : 160u;
    J.depth = depth_frames;
}

static void jb_anchor(u32 ts)
{
    memset(J.have, 0, sizeof(J.have));
    J.ts0 = ts - (u32)(J.next + (int)J.depth) * J.samples;
    J.top = J.next;
}

// The nf storage frames of one RTP packet (its timestamp ts).
static void jb_put(int wb, u32 ts, const u8 *f, int nf)
{
    if (!J.started) {
        jb_anchor(ts);
        J.started = 1;
    } else if (J.idle >= 3u && J.top <= J.next) {
        u32 before = J.ts0;
        jb_anchor(ts);
        J.moved += before != J.ts0;
    }
    for (int k = 0; k < nf; k++) {
        u32 ft = (f[0] >> 3) & 15u, len = 1u + ft_bytes(wb, ft);
        int off = (int)(ts + (u32)k * J.samples - J.ts0);
        int fn = off >= 0 ? off / (int)J.samples : -((-off + (int)J.samples - 1) / (int)J.samples);
        if (fn - J.next >= JB_SLOTS || fn - J.next < -250) { // the timestamps jumped
            jb_anchor(ts + (u32)k * J.samples);
            J.restarted++;
            fn = J.next + (int)J.depth;
        }
        if (fn < J.next) {
            J.late++;
        } else if (ft_speech(wb, ft) && !(f[0] & 4u)) {
            J.bad_quality++; // damaged on the way: concealed like one that did not arrive
        } else if (J.have[fn % JB_SLOTS]) {
            J.repeated++;
        } else {
            memcpy(J.fr[fn % JB_SLOTS], f, len);
            J.have[fn % JB_SLOTS] = 1;
            if (fn + 1 > J.top)
                J.top = fn + 1;
        }
        f += len;
    }
}

// The next 20 ms. 0: nothing has arrived yet (pcm is silence).
static int jb_get(int wb, s16 *pcm)
{
    if (!J.started) {
        memset(pcm, 0, sizeof(s16) * J.samples);
        return 0;
    }
    if (J.top - J.next > (int)J.depth + JB_SPARE) {
        J.have[J.next % JB_SLOTS] = 0;
        J.next++;
        J.passed_over++;
    }
    u8 *slot = &J.have[J.next % JB_SLOTS];
    const u8 *f = J.fr[J.next % JB_SLOTS];
    u32 ft = (f[0] >> 3) & 15u;
    if (*slot && ft < 14u) {
        codec_decode(f, 0, pcm);
        J.decoded = 1;
        J.idle = 0;
        J.in_dtx = !ft_speech(wb, ft);
        if (J.in_dtx)
            J.sid++;
        else
            J.speech++;
    } else {
        J.idle++;
        if (!J.decoded) {
            memset(pcm, 0, sizeof(s16) * J.samples);
            J.silent++;
        } else if (J.in_dtx) {
            codec_decode(0, 0, pcm);
            J.noise++;
        } else {
            codec_decode(0, 1, pcm);
            J.concealed++;
        }
    }
    *slot = 0;
    J.next++;
    J.played++;
    return 1;
}

#endif
