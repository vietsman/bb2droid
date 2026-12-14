// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// Host test of ims-media.h, built around ims-call.c itself (its main under another name) so that
// the functions tested are the ones of the program. Never copied to a phone.
//
//   media_test selftest                 WAV parsing, the sample rate converter, the codecs
//                                       (every mode, DTX, a frame that did not arrive), the
//                                       buffer of received frames. Lines "ok <name>" or
//                                       "FAIL <name> ..."; exit status 1 when one failed.
//   media_test compare REF.wav GOT.wav  Both files one channel at the same rate. REF is cut into
//                                       blocks of a quarter of a second; for each block that is not
//                                       silent, the place in GOT where it fits best is searched
//                                       and the correlation there computed. One line:
//                                       "blocks=<n> good=<n with 0.8 or more> worst=<x> median=<x>
//                                       got_ms=<length of GOT>".

#define main ims_call_main
#include "../ims-call.c"
#undef main

#include <stdio.h>

static int failures;

static void check(int ok, const char *name, const char *detail, double value)
{
    if (ok) {
        printf("ok   %s (%s %.2f)\n", name, detail, value);
    } else {
        printf("FAIL %s (%s %.2f)\n", name, detail, value);
        failures++;
    }
}

// ---------------------------------------------------------------------------------------------
// Signals

static const double PI = 3.14159265358979323846;

static double tone(double t) { return 9000.0 * sin(2.0 * PI * 440.0 * t) + 5000.0 * sin(2.0 * PI * 1000.0 * t); }

// Voiced sound: harmonics of a pitch that moves, two formants, syllables at 4 Hz, and after every
// 1.2 s of it 0.8 s of silence.
static double speech(double t)
{
    double in = fmod(t, 2.0), v = 0;
    if (in >= 1.2)
        return 0;
    double f0 = 120.0 + 15.0 * sin(2.0 * PI * 0.7 * t), phase = 2.0 * PI * (120.0 * t - 15.0 / (2.0 * PI * 0.7) * cos(2.0 * PI * 0.7 * t));
    for (int h = 1; h * f0 < 3400.0; h++) {
        double f = h * f0, a = 1.0 / (1.0 + pow((f - 600.0) / 250.0, 2)) + 0.6 / (1.0 + pow((f - 1700.0) / 350.0, 2));
        v += a * sin(h * phase);
    }
    return 1800.0 * v * (0.55 + 0.45 * sin(2.0 * PI * 4.0 * t));
}

static void make(double (*f)(double), u32 rate, s16 *out, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        double v = f((double)i / rate);
        out[i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

// The correlation of ref[0..n) with got at the lag where it is highest (lags lo..hi).
static double best_fit(const s16 *ref, u32 n, const s16 *got, u32 got_n, int lo, int hi, int *lag)
{
    double best = -2, rr = 0;
    for (u32 i = 0; i < n; i++)
        rr += (double)ref[i] * ref[i];
    for (int l = lo; l <= hi; l++) {
        double rg = 0, gg = 0;
        if (l < 0 || (u32)l + n > got_n)
            continue;
        for (u32 i = 0; i < n; i++) {
            rg += (double)ref[i] * got[(u32)l + i];
            gg += (double)got[(u32)l + i] * got[(u32)l + i];
        }
        double c = rr > 0 && gg > 0 ? rg / sqrt(rr * gg) : 0;
        if (c > best) {
            best = c;
            if (lag)
                *lag = l;
        }
    }
    return best;
}

static double level(const s16 *x, u32 n)
{
    double s = 0;
    for (u32 i = 0; i < n; i++)
        s += (double)x[i] * x[i];
    return sqrt(s / (n ? n : 1));
}

// ---------------------------------------------------------------------------------------------
// WAV

static size_t chunk(u8 *p, const char *id, const void *data, u32 len, u32 said)
{
    memcpy(p, id, 4);
    for (u32 j = 0; j < 4u; j++)
        p[4u + j] = (u8)(said >> (8u * j));
    memcpy(p + 8, data, len);
    if (len & 1u)
        p[8u + len] = 0;
    return 8u + len + (len & 1u);
}

static void fmt_of(u8 *f, u32 tag, u32 ch, u32 rate, u32 bits)
{
    const u32 v[6] = { tag, ch, rate, rate * ch * bits / 8u, ch * bits / 8u, bits };
    const u32 w[6] = { 2, 2, 4, 4, 2, 2 };
    for (u32 k = 0, o = 0; k < 6u; o += w[k++])
        for (u32 j = 0; j < w[k]; j++)
            f[o + j] = (u8)(v[k] >> (8u * j));
}

static void wav_case(const char *name, const u8 *p, size_t n, const char *want, u32 frames)
{
    struct wav w;
    const char *got = wav_parse(p, n, &w);
    int ok = want ? got && !strcmp(got, want) : !got && w.frames == frames;
    if (!ok)
        printf("     got %s frames %u\n", got ? got : "accepted", (unsigned)w.frames);
    check(ok, name, "frames", (double)w.frames);
}

static void test_wav(void)
{
    static u8 b[4096];
    u8 f[40], pcm[400];
    size_t n;
    for (u32 i = 0; i < sizeof(pcm); i++)
        pcm[i] = (u8)(i * 7u);
#define HEAD() (memcpy(b, "RIFF\0\0\0\0WAVE", 12), n = 12)
    HEAD();
    fmt_of(f, 1, 1, 16000, 16);
    n += chunk(b + n, "fmt ", f, 16, 16);
    n += chunk(b + n, "data", pcm, 400, 400);
    wav_case("wav: 16 kHz, one channel", b, n, 0, 200);
    wav_case("wav: cut inside the samples", b, n - 100u, 0, 150);
    wav_case("wav: cut inside the header", b, 30, "wav_fmt_short", 0);
    wav_case("wav: no data chunk", b, 12u + 24u, "wav_no_data", 0);
    wav_case("wav: not RIFF", (const u8 *)"RIFX\0\0\0\0WAVEfmt ", 16, "not_wav", 0);
    HEAD();
    n += chunk(b + n, "LIST", "abcde", 5, 5); // odd length: one octet of padding follows
    n += chunk(b + n, "fmt ", f, 16, 18);     // a fmt chunk of 18 octets
    n += 2u;
    n += chunk(b + n, "fact", pcm, 4, 4);
    n += chunk(b + n, "data", pcm, 400, 0xFFFFFFFFu); // a size that was never filled in
    wav_case("wav: other chunks, padding, data size not filled in", b, n, 0, 200);
    HEAD();
    n += chunk(b + n, "fmt ", f, 16, 16);
    n += chunk(b + n, "data", pcm, 400, 0);
    wav_case("wav: data size 0", b, n, 0, 200);
    HEAD();
    n += chunk(b + n, "fmt ", f, 16, 16);
    n += chunk(b + n, "data", pcm, 0, 0);
    wav_case("wav: no samples", b, n, "wav_empty", 0);
    HEAD();
    n += chunk(b + n, "data", pcm, 400, 400);
    n += chunk(b + n, "fmt ", f, 16, 16);
    wav_case("wav: data before fmt", b, n, "wav_no_fmt", 0);
    static const struct {
        const char *name, *want;
        u32 tag, ch, rate, bits, frames;
    } T[] = { { "wav: two channels", 0, 1, 2, 48000, 16, 100 }, { "wav: 8 bit", "wav_not_16_bit", 1, 1, 8000, 8, 0 },
              { "wav: 24 bit", "wav_not_16_bit", 1, 1, 48000, 24, 0 }, { "wav: float", "wav_not_pcm", 3, 1, 48000, 32, 0 },
              { "wav: A-law", "wav_not_pcm", 6, 1, 8000, 8, 0 }, { "wav: three channels", "wav_channels", 1, 3, 48000, 16, 0 },
              { "wav: 7 kHz", "wav_rate", 1, 1, 7000, 16, 0 }, { "wav: 96 kHz", "wav_rate", 1, 1, 96000, 16, 0 },
              { "wav: 44.1 kHz", 0, 1, 1, 44100, 16, 200 }, { "wav: 8 kHz", 0, 1, 1, 8000, 16, 200 } };
    for (u32 i = 0; i < COUNT(T); i++) {
        HEAD();
        fmt_of(f, T[i].tag, T[i].ch, T[i].rate, T[i].bits);
        n += chunk(b + n, "fmt ", f, 16, 16);
        n += chunk(b + n, "data", pcm, 400, 400);
        wav_case(T[i].name, b, n, T[i].want, T[i].frames);
    }
    HEAD();
    memset(f, 0, sizeof(f));
    fmt_of(f, 0xFFFE, 1, 16000, 16);
    f[16] = 22;
    f[24] = 1;
    memcpy(f + 26, "\0\0\0\0\x10\0\x80\0\0\xAA\0\x38\x9B\x71", 14);
    n += chunk(b + n, "fmt ", f, 40, 40);
    n += chunk(b + n, "data", pcm, 400, 400);
    wav_case("wav: extensible, PCM", b, n, 0, 200);
    b[12 + 8 + 24] = 3;
    wav_case("wav: extensible, float", b, n, "wav_not_pcm", 0);
    b[12 + 8 + 24] = 1;
    b[12 + 8 + 30] = 0x11;
    wav_case("wav: extensible, another GUID", b, n, "wav_not_pcm", 0);
#undef HEAD
    // Two channels become their mean; what wav_header writes is read back.
    struct wav w;
    u8 st[8] = { 0x10, 0x00, 0x30, 0x00, 0xFE, 0xFF, 0xFC, 0xFF }; // 16, 48; -2, -4
    w.pcm = st;
    w.frames = 2;
    w.channels = 2;
    w.rate = 8000;
    check(wav_sample(&w, 0) == 32 && wav_sample(&w, 1) == -3, "wav: two channels are averaged", "first", wav_sample(&w, 0));
    wav_header(b, 16000, 400);
    memcpy(b + 44, pcm, 400);
    check(!wav_parse(b, 444, &w) && w.frames == 200 && w.rate == 16000 && w.channels == 1 && w.pcm == b + 44
              && wle32(b + 4) == 436 && wle32(b + 28) == 32000,
          "wav: the header written is read back", "frames", (double)w.frames);
}

// ---------------------------------------------------------------------------------------------
// Sample rate converter

#define RS_N 48000u
static s16 rs_in[RS_N], rs_out[RS_N * 6u + 64u];

static u32 convert(u32 in, u32 out, u32 n, u32 piece)
{
    struct rs r;
    u32 made = 0;
    if (rs_init(&r, in, out))
        return 0;
    for (u32 off = 0; off < n;) {
        u32 k = n - off < piece ? n - off : piece;
        k = k < rs_room(&r) ? k : rs_room(&r);
        rs_push(&r, rs_in + off, k);
        off += k;
        made += rs_pull(&r, rs_out + made, (u32)COUNT(rs_out) - made);
    }
    rs_free(&r);
    return made;
}

// A sine of hz through the converter: the level of the output relative to the input in dB, and
// in *snr how far the output is from the same sine at the output rate (no delay, no gain).
static double sine_through(u32 in, u32 out, double hz, double *snr)
{
    u32 n = in / 2u, made, edge = out / 50u;
    double err = 0, sig = 0;
    for (u32 i = 0; i < n; i++)
        rs_in[i] = (s16)(10000.0 * sin(2.0 * PI * hz * i / in));
    made = convert(in, out, n, 333);
    for (u32 i = edge; i + edge < made; i++) {
        double want = 10000.0 * sin(2.0 * PI * hz * i / out);
        err += (rs_out[i] - want) * (rs_out[i] - want);
        sig += want * want;
    }
    if (snr)
        *snr = 10.0 * log10(sig / (err > 0 ? err : 1e-9));
    return 20.0 * log10(level(rs_out + edge, made - 2u * edge) / (10000.0 / sqrt(2.0)) + 1e-9);
}

static void test_resampler(void)
{
    static const u32 RATES[] = { 8000, 16000, 44100, 48000 };
    char name[80];
    double snr, worst = 1e9;
    for (u32 a = 0; a < COUNT(RATES); a++)
        for (u32 b = 0; b < COUNT(RATES); b++) {
            u32 in = RATES[a], out = RATES[b], made;
            sine_through(in, out, 1000.0, &snr);
            snprintf(name, sizeof(name), "converter: 1 kHz, %u to %u Hz", (unsigned)in, (unsigned)out);
            check(snr > 50.0, name, "snr_db", snr);
            worst = snr < worst ? snr : worst;
            // The number of output samples follows the two rates; pieces of any size give the same samples.
            for (u32 i = 0; i < in / 2u; i++)
                rs_in[i] = (s16)speech((double)i / in);
            made = convert(in, out, in / 2u, 4096);
            static s16 first[RS_N * 3u + 64u];
            memcpy(first, rs_out, sizeof(s16) * made);
            u32 again = convert(in, out, in / 2u, 7);
            int same = again == made && !memcmp(first, rs_out, sizeof(s16) * made);
            long diff = (long)made - (long)(out / 2u);
            snprintf(name, sizeof(name), "converter: length and pieces, %u to %u Hz", (unsigned)in, (unsigned)out);
            check(same && diff <= 0 && diff > -(long)(out / 100u), name, "samples", (double)made);
        }
    // Going down: what lies above half the new rate must not come back as another sound.
    double g = sine_through(48000, 16000, 10000.0, 0);
    check(g < -50.0, "converter: 10 kHz does not pass 48 to 16 kHz", "db", g);
    g = sine_through(48000, 16000, 6000.0, &snr);
    check(g > -1.0 && g < 1.0 && snr > 30.0, "converter: 6 kHz passes 48 to 16 kHz", "db", g);
    g = sine_through(44100, 16000, 9500.0, 0);
    check(g < -50.0, "converter: 9.5 kHz does not pass 44.1 to 16 kHz", "db", g);
    g = sine_through(16000, 8000, 5000.0, 0);
    check(g < -50.0, "converter: 5 kHz does not pass 16 to 8 kHz", "db", g);
    g = sine_through(48000, 8000, 3000.0, &snr);
    check(g > -1.0 && g < 1.0 && snr > 30.0, "converter: 3 kHz passes 48 to 8 kHz", "db", g);
    // In two statements: the order in which the arguments of one call are evaluated is the
    // compiler's choice, and r is filled by rs_init.
    struct rs r;
    int refused = rs_init(&r, 0, 16000) == -1 && rs_init(&r, 16000, 16000) == 0;
    check(refused && r.n == 0, "converter: rates refused and equal", "taps", (double)r.n);
}

// ---------------------------------------------------------------------------------------------
// Codecs

#define SECONDS 4u
static s16 sig[16000u * SECONDS], dec[16000u * SECONDS + 320u];
static u8 enc[50u * SECONDS][FRAME_OCTETS_MAX];

// sig through the encoder (mode, dtx) and the decoder; frame k is not given to the decoder when
// lose(k). The correlation of the speech between 0.3 s and 1.1 s with what came out.
static double through(int wb, u32 mode, int dtx, int (*lose)(u32), u32 *types, double *gap_level)
{
    u32 samples = wb ? 320u : 160u, frames = 50u * SECONDS, rate = wb ? 16000u : 8000u;
    int bad = 0, lag = 0;
    *types = 0;
    if (codec_open(wb, dtx))
        return -1;
    int in_dtx = 0;
    for (u32 k = 0; k < frames; k++) {
        u32 len = codec_encode(mode, sig + k * samples, enc[k]), ft = (enc[k][0] >> 3) & 15u;
        *types |= 1u << ft;
        bad |= len != 1u + ft_bytes(wb, ft) || !(enc[k][0] & 4u) || (ft_speech(wb, ft) && ft != mode);
        if (ft == FT_NO_DATA)
            codec_decode(0, !in_dtx, dec + k * samples);
        else if (lose && lose(k))
            codec_decode(0, 1, dec + k * samples);
        else {
            codec_decode(enc[k], 0, dec + k * samples);
            in_dtx = !ft_speech(wb, ft);
        }
    }
    codec_close();
    if (gap_level)
        *gap_level = level(dec + rate * 3u / 2u, rate * 2u / 5u); // 1.5 s to 1.9 s: the speaker is silent
    double c = best_fit(sig + rate * 3u / 10u, rate * 4u / 5u, dec, rate * SECONDS, (int)(rate * 3u / 10u),
                        (int)(rate * 3u / 10u + rate / 20u), &lag);
    return bad ? -1 : c;
}

static int lose_some(u32 k) { return k % 20u == 7u; }
static int lose_run(u32 k) { return k >= 30u && k < 36u; }

static void test_codecs(void)
{
    char name[80];
    u32 types;
    double gap;
    for (int wb = 1; wb >= 0; wb--) {
        u32 rate = wb ? 16000u : 8000u, sid = wb ? 9u : 8u;
        const char *codec = wb ? "amr-wb" : "amr";
        for (int kind = 0; kind < 2; kind++) {
            make(kind ? speech : tone, rate, sig, rate * SECONDS);
            for (u32 mode = 0; mode < (wb ? 9u : 8u); mode++) {
                double c = through(wb, mode, 0, 0, &types, 0);
                double least = kind ? (mode == 0 ? 0.80 : 0.88) : 0.90;
                snprintf(name, sizeof(name), "%s mode %u, %s", codec, (unsigned)mode, kind ? "speech" : "two tones");
                check(c >= least && types == 1u << mode, name, "correlation", c);
            }
        }
        // DTX: speech, then SID and NO_DATA frames while the speaker is silent, and comfort noise there.
        double c = through(wb, wb ? 2u : 7u, 1, 0, &types, &gap);
        snprintf(name, sizeof(name), "%s with DTX: SID and NO_DATA frames, comfort noise", codec);
        check(c >= 0.85 && types == ((1u << (wb ? 2u : 7u)) | 1u << sid | 1u << FT_NO_DATA) && gap < 200.0, name, "correlation", c);
        double all = through(wb, wb ? 2u : 7u, 0, 0, &types, &gap);
        snprintf(name, sizeof(name), "%s without DTX: speech frames only", codec);
        check(types == 1u << (wb ? 2u : 7u), name, "silence_level", gap);
        // One frame in twenty missing: concealed, the rest still follows the speech.
        c = through(wb, wb ? 2u : 7u, 0, lose_some, &types, 0);
        snprintf(name, sizeof(name), "%s, one frame in twenty missing", codec);
        check(c >= 0.60 && c < all, name, "correlation", c);
        // Six in a row: the decoder fades instead of repeating at full level or stopping at once.
        through(wb, wb ? 2u : 7u, 0, lose_run, &types, 0);
        u32 fs = wb ? 320u : 160u;
        double first = level(dec + 30u * fs, fs), last = level(dec + 35u * fs, fs), before = level(dec + 28u * fs, 2u * fs);
        snprintf(name, sizeof(name), "%s, six frames in a row missing: fades", codec);
        check(first > 0.1 * before && last < first && last < 0.6 * before, name, "last_to_before", last / before);
    }
    make(speech, 16000, sig, 16000u * SECONDS);
    // The mode: the set, the wish, the request of the other side.
    check(codec_mode(0x1FF, 2, 15) == 2 && codec_mode(0x1FF, 8, 15) == 8 && codec_mode(0x1FF, 8, 1) == 1
              && codec_mode(0x005, 8, 15) == 2 && codec_mode(0x005, 1, 15) == 0 && codec_mode(0x104, 1, 15) == 2
              && codec_mode(0x095, 7, 3) == 2 && codec_mode(0x080, 7, 0) == 7,
          "mode: set, wish and codec mode request", "mode", (double)codec_mode(0x095, 7, 3));
}

// ---------------------------------------------------------------------------------------------
// The buffer of received frames

static s16 plain[50u * SECONDS * 320u], viaj[50u * SECONDS * 320u + 6400u];

static void test_buffer(void)
{
    u32 frames = 50u * SECONDS, types, out = 0;
    make(speech, 16000, sig, 16000u * SECONDS);
    through(1, 2, 1, 0, &types, 0);
    memcpy(plain, dec, sizeof(plain));
    // Packets of one frame, each pair in the wrong order, some twice, one a second too late, NO_DATA
    // frames not sent at all; the buffer hands out one frame for each 20 ms.
    codec_open(1, 1);
    jb_init(1, 3);
    s16 pcm[320];
    check(jb_get(1, pcm) == 0 && level(pcm, 320) == 0, "buffer: silence before the first frame", "played", (double)J.played);
    for (u32 k = 0; k < frames + 3u; k++) {
        u32 a = k ^ 1u; // 1, 0, 3, 2, ...
        if (a < frames && ((enc[a][0] >> 3) & 15u) != FT_NO_DATA && a != 40u) {
            jb_put(1, 5000u + a * 320u, enc[a], 1);
            if (a % 10u == 4u)
                jb_put(1, 5000u + a * 320u, enc[a], 1);
        }
        if (k == 90u)
            jb_put(1, 5000u + 40u * 320u, enc[40], 1);
        if (k >= 1u) { // the first tick is one packet after the first arrival
            jb_get(1, viaj + out);
            out += 320u;
        }
    }
    codec_close();
    // Frame 1 arrived first and was given 3 frames: frame 0, one before it, plays after 2 ticks.
    int same = !memcmp(viaj + 2u * 320u, plain, sizeof(s16) * 39u * 320u);
    check(same, "buffer: frames in the wrong order play in the right one", "late", (double)J.late);
    check(J.late == 1 && J.repeated > 10u, "buffer: late and repeated frames are counted", "repeated", (double)J.repeated);
    check(J.concealed >= 1u && J.noise > 20u && J.sid >= 4u && J.passed_over == 0 && J.restarted == 0,
          "buffer: a missing frame is concealed, silence is comfort noise", "comfort_noise", (double)J.noise);
    double c = best_fit(plain + 16000u * 2u + 4800u, 12800, viaj, out, 16000 * 2 + 4800 + 640 - 2000, 16000 * 2 + 4800 + 640 + 2000, 0);
    check(c > 0.9, "buffer: speech after a pause is where it belongs", "correlation", c);

    // The timestamps jump: a new start. Frames arrive much faster than they are played: the oldest are passed over.
    codec_open(1, 1);
    jb_init(1, 3);
    jb_put(1, 1000, enc[0], 1);
    jb_get(1, pcm);
    jb_put(1, 1000u + 320u * 5000u, enc[1], 1);
    check(J.restarted == 1 && J.top - J.next == 4, "buffer: a jump of the timestamps", "restarted", (double)J.restarted);
    for (u32 k = 2; k < 40u; k++)
        jb_put(1, 1000u + 320u * (4999u + k), enc[k], 1);
    for (u32 k = 0; k < 30u; k++)
        jb_get(1, pcm);
    check(J.passed_over > 5u && J.top - J.next <= 16, "buffer: too many waiting", "passed_over", (double)J.passed_over);
    // A speech frame with the quality bit clear is not decoded.
    u8 damaged[FRAME_OCTETS_MAX];
    memcpy(damaged, enc[3], sizeof(damaged));
    damaged[0] &= (u8)~4u;
    jb_put(1, 1000u + 320u * 5200u, damaged, 1);
    check(J.bad_quality == 1, "buffer: a damaged frame", "bad_quality", (double)J.bad_quality);
    // Two frames a packet, the second packet first.
    jb_init(1, 3);
    u8 two[2u * FRAME_OCTETS_MAX];
    u32 l0 = 1u + ft_bytes(1, (enc[4][0] >> 3) & 15u), l1 = 1u + ft_bytes(1, (enc[5][0] >> 3) & 15u);
    memcpy(two, enc[6], l0);
    memcpy(two + l0, enc[7], l1);
    jb_put(1, 640u, two, 2);
    memcpy(two, enc[4], l0);
    memcpy(two + l0, enc[5], l1);
    jb_put(1, 0u, two, 2);
    check(J.top - J.next == 5 && J.late == 0, "buffer: two frames a packet", "waiting", (double)(J.top - J.next));
    codec_close();
}

// ---------------------------------------------------------------------------------------------
// compare

static s16 *load(const char *path, u32 *n, u32 *rate)
{
    static u8 raw[2][32u * 1024u * 1024u];
    static int which;
    struct wav w;
    FILE *f = fopen(path, "rb");
    size_t got = f ? fread(raw[which], 1, sizeof(raw[0]), f) : 0;
    if (f)
        fclose(f);
    const char *why = wav_parse(raw[which], got, &w);
    if (why || w.channels != 1u) {
        printf("cannot use %s: %s\n", path, why ? why : "channels");
        exit(2);
    }
    s16 *out = malloc(sizeof(s16) * w.frames);
    for (u32 i = 0; i < w.frames; i++)
        out[i] = wav_sample(&w, i);
    *n = w.frames;
    *rate = w.rate;
    which ^= 1;
    return out;
}

static int by_value(const void *a, const void *b) { return (*(const double *)a > *(const double *)b) - (*(const double *)a < *(const double *)b); }

static int compare(const char *ref_path, const char *got_path)
{
    u32 rn, gn, rr, gr, blocks = 0, good = 0;
    s16 *ref = load(ref_path, &rn, &rr), *got = load(got_path, &gn, &gr);
    double c[4096];
    if (rr != gr) {
        printf("rates differ\n");
        return 2;
    }
    u32 block = rr / 4u;
    // The reference repeats (the file sent is played again from its start): each block of the first
    // pass is searched in all of GOT.
    for (u32 off = rr * 3u / 10u; off + block <= rn && blocks < COUNT(c); off += block) {
        if (level(ref + off, block) < 300.0)
            continue;
        c[blocks] = best_fit(ref + off, block, got, gn, 0, (int)gn, 0);
        good += c[blocks] >= 0.8;
        blocks++;
    }
    qsort(c, blocks, sizeof(c[0]), by_value);
    printf("blocks=%u good=%u worst=%.3f median=%.3f got_ms=%u\n", (unsigned)blocks, (unsigned)good, blocks ? c[0] : 0.0,
           blocks ? c[blocks / 2u] : 0.0, (unsigned)((u64)gn * 1000u / gr));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "compare"))
        return compare(argv[2], argv[3]);
    if (argc != 2 || strcmp(argv[1], "selftest")) {
        printf("usage: media_test selftest | compare REF.wav GOT.wav\n");
        return 2;
    }
    test_wav();
    test_resampler();
    test_codecs();
    test_buffer();
    printf("MEDIA pass_or_fail failures=%d\n", failures);
    return failures ? 1 : 0;
}
