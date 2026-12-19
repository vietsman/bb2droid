// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// A part of ims-call.c (included once, after ims-media.h): the microphone and the earpiece of -a
// (imsd.c, built around ims-call.c: of every call, with the loudspeaker as a second output).
//
// The program talks to the sound card itself, with the ioctls of the Linux 3.4 ALSA interface
// (the same ones tools/audio-tone uses): mixer controls by name on /dev/snd/controlC<card>, one
// playback and one capture stream on /dev/snd/pcmC<card>D<device>p and ...c, S16_LE, read and
// written without blocking from the program's one loop. Nothing here knows a phone: the card,
// the devices, the rates and the controls with their values are settings (au_defaults has the
// ones of the BlackBerry Classic's device tree; -f FILE changes them; README.md has the list).
//
// Android's audio service uses the same card. What this file does about that:
//   - a stream that is busy (EBUSY) is reported and the call goes on without it;
//   - every control is read before it is written, and written back when the call ends, the last
//     one first, after the streams are closed;
//   - once a second the controls are read again and one that no longer has the value set here
//     is written again (counted as rewritten).
//
// Host build (IMS_REG_HOST): the three devices are simulated in this file (fake_*), with the
// streams' samples read from and written to files named in the settings.

#ifndef IMS_AUDIO_H
#define IMS_AUDIO_H

#include <sys/ioctl.h>
#undef ECHO // a terminal flag of that header on Linux; ims-call.c has a table of this name

// ---------------------------------------------------------------------------------------------
// The kernel's structures and requests (include/sound/asound.h of Linux 3.4), written out

#define K_IOC(dir, type, nr, size) (((u32)(dir) << 30) | ((u32)(size) << 16) | ((u32)(type) << 8) | (u32)(nr))

struct k_timespec {
    long tv_sec;
    long tv_nsec;
};

struct k_interval {
    u32 min, max;
    u32 flags; // openmin:1, openmax:1, integer:1, empty:1
};
#define IV_INTEGER 4u

struct k_mask {
    u32 bits[8];
};

struct k_hw_params {
    u32 flags;
    struct k_mask masks[3]; // ACCESS, FORMAT, SUBFORMAT
    struct k_mask mres[5];
    struct k_interval intervals[12]; // SAMPLE_BITS .. TICK_TIME
    struct k_interval ires[9];
    u32 rmask, cmask, info, msbits, rate_num, rate_den;
    unsigned long fifo_size;
    u8 reserved[64];
};

struct k_sw_params {
    int tstamp_mode;
    u32 period_step;
    u32 sleep_min;
    unsigned long avail_min;
    unsigned long xfer_align;
    unsigned long start_threshold;
    unsigned long stop_threshold;
    unsigned long silence_threshold;
    unsigned long silence_size;
    unsigned long boundary;
    u8 reserved[64];
};

struct k_xferi {
    long result;
    void *buf;
    unsigned long frames;
};

struct k_elem_id {
    u32 numid;
    int iface;
    u32 device;
    u32 subdevice;
    u8 name[44];
    u32 index;
};

struct k_elem_info {
    struct k_elem_id id;
    int type;
    u32 access;
    u32 count;
    int owner;
    union {
        struct {
            long min, max, step;
        } integer;
        struct {
            long long min, max, step;
        } integer64;
        struct {
            u32 items;
            u32 item;
            char name[64];
            u64 names_ptr;
            u32 names_length;
        } enumerated;
        u8 reserved[128];
    } value;
    union {
        u16 d[4];
        u16 *d_ptr;
    } dimen;
    u8 reserved[64 - 4 * sizeof(u16)];
};

struct k_elem_value {
    struct k_elem_id id;
    u32 indirect;
    union {
        long integer[128];
        long long integer64[64];
        u32 enumerated[128];
        u8 bytes[512];
    } value;
    struct k_timespec tstamp;
    u8 reserved[128 - sizeof(struct k_timespec)];
};

#define PCM_HW_REFINE K_IOC(3u, 'A', 0x10, sizeof(struct k_hw_params))
#define PCM_HW_PARAMS K_IOC(3u, 'A', 0x11, sizeof(struct k_hw_params))
#define PCM_SW_PARAMS K_IOC(3u, 'A', 0x13, sizeof(struct k_sw_params))
#define PCM_PREPARE K_IOC(0u, 'A', 0x40, 0)
#define PCM_START K_IOC(0u, 'A', 0x42, 0)
#define PCM_DROP K_IOC(0u, 'A', 0x43, 0)
#define PCM_WRITEI K_IOC(1u, 'A', 0x50, sizeof(struct k_xferi))
#define PCM_READI K_IOC(2u, 'A', 0x51, sizeof(struct k_xferi))
#define CTL_ELEM_INFO K_IOC(3u, 'U', 0x11, sizeof(struct k_elem_info))
#define CTL_ELEM_READ K_IOC(3u, 'U', 0x12, sizeof(struct k_elem_value))
#define CTL_ELEM_WRITE K_IOC(3u, 'U', 0x13, sizeof(struct k_elem_value))

#if defined(__arm__) && !defined(IMS_REG_HOST)
_Static_assert(sizeof(struct k_hw_params) == 604, "snd_pcm_hw_params");
_Static_assert(sizeof(struct k_sw_params) == 104, "snd_pcm_sw_params");
_Static_assert(sizeof(struct k_xferi) == 12, "snd_xferi");
_Static_assert(sizeof(struct k_elem_id) == 64, "snd_ctl_elem_id");
_Static_assert(sizeof(struct k_elem_info) == 272, "snd_ctl_elem_info");
_Static_assert(__builtin_offsetof(struct k_elem_info, value) == 80, "snd_ctl_elem_info.value");
_Static_assert(sizeof(struct k_elem_value) == 712, "snd_ctl_elem_value");
_Static_assert(__builtin_offsetof(struct k_elem_value, value) == 72, "snd_ctl_elem_value.value");
_Static_assert(PCM_HW_REFINE == 0xc25c4110u, "SNDRV_PCM_IOCTL_HW_REFINE");
_Static_assert(PCM_HW_PARAMS == 0xc25c4111u, "SNDRV_PCM_IOCTL_HW_PARAMS");
_Static_assert(PCM_SW_PARAMS == 0xc0684113u, "SNDRV_PCM_IOCTL_SW_PARAMS");
_Static_assert(PCM_PREPARE == 0x4140u, "SNDRV_PCM_IOCTL_PREPARE");
_Static_assert(PCM_START == 0x4142u, "SNDRV_PCM_IOCTL_START");
_Static_assert(PCM_DROP == 0x4143u, "SNDRV_PCM_IOCTL_DROP");
_Static_assert(PCM_WRITEI == 0x400c4150u, "SNDRV_PCM_IOCTL_WRITEI_FRAMES");
_Static_assert(PCM_READI == 0x800c4151u, "SNDRV_PCM_IOCTL_READI_FRAMES");
_Static_assert(CTL_ELEM_INFO == 0xc1105511u, "SNDRV_CTL_IOCTL_ELEM_INFO");
_Static_assert(CTL_ELEM_READ == 0xc2c85512u, "SNDRV_CTL_IOCTL_ELEM_READ");
_Static_assert(CTL_ELEM_WRITE == 0xc2c85513u, "SNDRV_CTL_IOCTL_ELEM_WRITE");
#endif

#define PCM_ACCESS_RW_INTERLEAVED 3u
#define PCM_FORMAT_S16_LE 2u
#define HW_ACCESS 0
#define HW_FORMAT 1
#define HW_SUBFORMAT 2
#define HW_SAMPLE_BITS 8
#define HW_FRAME_BITS 9
#define HW_CHANNELS 10
#define HW_RATE 11
#define HW_PERIOD_SIZE 13
#define HW_PERIODS 15
#define HW_BUFFER_SIZE 17
#define CTL_IFACE_MIXER 2
#define CTL_TYPE_BOOLEAN 1
#define CTL_TYPE_INTEGER 2
#define CTL_TYPE_ENUMERATED 3

// ---------------------------------------------------------------------------------------------
// Settings

#define AU_SETS 32
#define AU_PATH 1024

struct au_set {
    char name[44], value[32];
    int capture; // a control of the microphone's side (set only when the microphone is used)
    int output;  // 0: set whatever the output; 1: only for the earpiece; 2: only for the loudspeaker
};

static struct {
    u32 card, play_device, capture_device, play_rate, capture_rate, play_channels, capture_channels;
    u32 period_ms, periods;
    int play, capture, restore, guard, own_sets;
    int output; // 1 earpiece, 2 loudspeaker (imsd's "audio output="; ims-call stays on 1)
    struct au_set set[AU_SETS];
    u32 nset;
    char host_play[AU_PATH], host_capture[AU_PATH], host_log[AU_PATH], host_busy[16];
    char pcm_socket[AU_PATH]; // the Android side's PCM socket; empty: the sound card
    u32 host_underrun_at, host_reset_at;
} AC;

static int au_add(const char *text, size_t n, int capture)
{
    const char *eq = 0;
    for (size_t i = 0; i < n; i++)
        if (text[i] == '=')
            eq = text + i;
    struct au_set *s = &AC.set[AC.nset];
    size_t nl = eq ? (size_t)(eq - text) : 0, vl = eq ? n - nl - 1u : 0;
    if (!eq || !nl || !vl || nl >= sizeof(s->name) || vl >= sizeof(s->value) || AC.nset >= AU_SETS)
        return -1;
    memset(s, 0, sizeof(*s));
    memcpy(s->name, text, nl);
    memcpy(s->value, eq + 1, vl);
    s->capture = capture;
    AC.nset++;
    return 0;
}

// The BlackBerry Classic (devices/classic/android/device/audio/mixer_paths.xml: the paths
// deep-buffer-playback and handset, audio-record and handset-mic; card 0, device 0 is the one
// front end, MultiMedia1, both ways).
static void au_defaults(void)
{
    static const char *const PLAY[] = { "SLIMBUS_0_RX Audio Mixer MultiMedia1=1", "RX1 MIX1 INP1=RX1", "DAC1 Switch=1",
                                        "EAR PA Gain=POS_2_DB", "RX1 Digital Volume=64" };
    static const char *const CAPTURE[] = { "SLIM_0_TX Channels=One", "DEC3 MUX=ADC4", "SLIM TX7 MUX=DEC3", "ADC4 Volume=2",
                                           "DEC3 Volume=94", "MultiMedia1 Mixer SLIM_0_TX=1" };
    memset(&AC, 0, sizeof(AC));
    AC.play_rate = AC.capture_rate = 16000;
    AC.play_channels = AC.capture_channels = 1;
    AC.period_ms = 20;
    AC.periods = 4;
    AC.play = AC.capture = AC.restore = AC.output = 1;
    for (u32 i = 0; i < COUNT(PLAY); i++)
        au_add(PLAY[i], strlen(PLAY[i]), 0);
    for (u32 i = 0; i < COUNT(CAPTURE); i++)
        au_add(CAPTURE[i], strlen(CAPTURE[i]), 1);
}

static int au_key(const char *l, size_t n, const char *key, const char **v, size_t *vl)
{
    size_t kl = strlen(key);
    if (n <= kl || memcmp(l, key, kl) || l[kl] != '=')
        return 0;
    *v = l + kl + 1u;
    *vl = n - kl - 1u;
    return 1;
}

// One line of the settings file. 0, or -1.
static int au_line(const char *l, size_t n)
{
    static const struct {
        const char *key;
        u32 *to;
        u32 lo, hi;
    } NUM[] = { { "card", &AC.card, 0, 31 }, { "playback_device", &AC.play_device, 0, 31 },
                { "capture_device", &AC.capture_device, 0, 31 }, { "playback_rate", &AC.play_rate, 8000, 48000 },
                { "capture_rate", &AC.capture_rate, 8000, 48000 }, { "playback_channels", &AC.play_channels, 1, 2 },
                { "capture_channels", &AC.capture_channels, 1, 2 }, { "period_ms", &AC.period_ms, 10, 40 },
                { "periods", &AC.periods, 2, 16 }, { "host_underrun_at", &AC.host_underrun_at, 1, 100000 },
                { "host_reset_at", &AC.host_reset_at, 1, 100000 } };
    static const struct {
        const char *key;
        int *to;
    } FLAG[] = { { "playback", &AC.play }, { "capture", &AC.capture }, { "restore", &AC.restore },
                 { "echo_guard", &AC.guard } };
    static const struct {
        const char *key;
        char *to;
        size_t cap;
    } TEXT[] = { { "host_playback_file", AC.host_play, AU_PATH }, { "host_capture_file", AC.host_capture, AU_PATH },
                 { "host_control_log", AC.host_log, AU_PATH }, { "host_busy", AC.host_busy, 16 },
                 { "pcm_socket", AC.pcm_socket, AU_PATH } };
    const char *v;
    size_t vl;
    u32 x;
    for (u32 i = 0; i < COUNT(NUM); i++)
        if (au_key(l, n, NUM[i].key, &v, &vl)) {
            if (!parse_u32(v, vl, &x) || x < NUM[i].lo || x > NUM[i].hi)
                return -1;
            *NUM[i].to = x;
            return 0;
        }
    for (u32 i = 0; i < COUNT(FLAG); i++)
        if (au_key(l, n, FLAG[i].key, &v, &vl)) {
            int yes = vl == 3u && !memcmp(v, "yes", 3), no = vl == 2u && !memcmp(v, "no", 2);
            *FLAG[i].to = yes;
            return yes || no ? 0 : -1;
        }
    for (u32 i = 0; i < COUNT(TEXT); i++)
        if (au_key(l, n, TEXT[i].key, &v, &vl)) {
            if (vl >= TEXT[i].cap)
                return -1;
            memcpy(TEXT[i].to, v, vl);
            TEXT[i].to[vl] = 0;
            return 0;
        }
    int capture = au_key(l, n, "capture_control", &v, &vl);
    int output = capture ? 0 : au_key(l, n, "earpiece_control", &v, &vl) ? 1 : au_key(l, n, "speaker_control", &v, &vl) ? 2 : 0;
    if (capture || output || au_key(l, n, "playback_control", &v, &vl)) {
        if (!AC.own_sets) { // the first control of the file: the built-in list is not used
            AC.own_sets = 1;
            AC.nset = 0;
        }
        if (vl == 4u && !memcmp(v, "none", 4))
            return 0;
        if (au_add(v, vl, capture))
            return -1;
        AC.set[AC.nset - 1u].output = output;
        return 0;
    }
    return -1;
}

// -f FILE: lines "key=value"; empty lines and lines that start with '#' are passed over. 0, or
// the number of the line that cannot be used (-1: the file cannot be read).
static int au_load(const char *path)
{
    static char text[8192];
    int fd = open(path, O_RDONLY | O_CLOEXEC), line = 0;
    ssize_t r = fd >= 0 ? read(fd, text, sizeof(text) - 1u) : -1;
    if (fd >= 0)
        close(fd);
    if (r < 0 || (size_t)r >= sizeof(text) - 1u)
        return -1;
    for (size_t i = 0, n = (size_t)r; i < n;) {
        const char *l = text + i, *e = memchr(l, '\n', n - i);
        size_t ll = e ? (size_t)(e - l) : n - i;
        i += ll + 1u;
        line++;
        while (ll && (l[ll - 1] == '\r' || l[ll - 1] == ' '))
            ll--;
        if (ll && l[0] != '#' && au_line(l, ll))
            return line;
    }
    if (AC.period_ms * AC.play_rate % 1000u || AC.period_ms * AC.capture_rate % 1000u)
        return line + 1;
    return 0;
}

// ---------------------------------------------------------------------------------------------
// The devices: open, close, ioctl. Results are 0 or more, or minus an errno value.

#ifdef IMS_REG_HOST
static long fake_open(const char *path);
static void fake_close(long fd);
static long fake_ioctl(long fd, u32 request, void *arg);
static long au_open(const char *path) { return fake_open(path); }
static void au_close(long fd) { fake_close(fd); }
static long au_ioctl(long fd, u32 request, void *arg) { return fake_ioctl(fd, request, arg); }
#else
static long au_open(const char *path)
{
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}
static void au_close(long fd) { close((int)fd); }
static long au_ioctl(long fd, u32 request, void *arg) { return ioctl((int)fd, request, arg) < 0 ? -errno : 0; }
#endif

#define AU_FIFO 4096u
#define AU_CHUNK 1024u

static struct {
    int on, pcm;
    long ctl, pfd, cfd;
    u32 codec_rate, play_period, play_buffer, capture_period, capture_buffer, got;
    struct rs rs_play, rs_capture;
    s16 fifo[AU_FIFO], part[4096];
    u32 fifo_n, duck;
    int primed;
    struct timer check;
    struct {
        int done, type;
        u32 count;
        struct k_elem_value old, want;
    } ctl_state[AU_SETS];
    const char *play_word, *capture_word;
    u32 controls_set, controls_failed, rewritten, restored, restore_failed;
    u32 played, play_dropped, underruns, play_errors, play_peak;
    u32 captured, capture_dropped, overruns, capture_errors, capture_peak, starved, ducked;
} A = { .pcm = -1, .ctl = -1, .pfd = -1, .cfd = -1, .play_word = "off", .capture_word = "off" };

static const char *au_errno(long e)
{
    return e == -EBUSY ? "busy" : e == -ENOENT ? "absent" : e == -EACCES || e == -EPERM ? "refused" : "failed";
}

// --- controls ----------------------------------------------------------------------------------

static void au_ctl_line(u32 i, const char *result)
{
    o_begin("audio_control");
    o_kv_u("n", i + 1u);
    o_kv_s("side", AC.set[i].capture ? "capture" : "playback");
    o_kv_s("result", result);
    o_end();
}

static long au_value(const struct k_elem_value *v, int type, u32 k)
{
    return type == CTL_TYPE_ENUMERATED ? (long)v->value.enumerated[k] : v->value.integer[k];
}

// Control i of the settings: found by name, read, and written with the wanted value in all its
// channels. An enumerated control takes the name of an item, the others a number.
static void au_ctl_set(u32 i)
{
    static struct k_elem_info in;
    const struct au_set *s = &AC.set[i];
    struct k_elem_value *want = &A.ctl_state[i].want, *old = &A.ctl_state[i].old;
    u32 x = 0;
    long value = -1;
    memset(&in, 0, sizeof(in));
    in.id.iface = CTL_IFACE_MIXER;
    memcpy(in.id.name, s->name, strlen(s->name));
    A.controls_failed++;
    if (au_ioctl(A.ctl, CTL_ELEM_INFO, &in)) {
        au_ctl_line(i, "not_found");
        return;
    }
    u32 count = in.count > 128u ? 128u : in.count;
    int number = parse_u32(s->value, strlen(s->value), &x);
    if (in.type == CTL_TYPE_ENUMERATED) {
        struct k_elem_info item = in;
        for (u32 k = 0; k < in.value.enumerated.items && value < 0; k++) {
            item.value.enumerated.item = k;
            if (!au_ioctl(A.ctl, CTL_ELEM_INFO, &item) && str_eq(item.value.enumerated.name, s->value))
                value = (long)k;
        }
    } else if ((in.type == CTL_TYPE_BOOLEAN || in.type == CTL_TYPE_INTEGER) && number
               && (long)x >= in.value.integer.min && (long)x <= in.value.integer.max) {
        value = (long)x;
    }
    if (value < 0 || !count) {
        au_ctl_line(i, in.type == CTL_TYPE_ENUMERATED ? "no_such_item" : "value_not_allowed");
        return;
    }
    memset(old, 0, sizeof(*old));
    old->id = in.id;
    if (au_ioctl(A.ctl, CTL_ELEM_READ, old)) {
        au_ctl_line(i, "read_failed");
        return;
    }
    *want = *old;
    for (u32 k = 0; k < count; k++) {
        if (in.type == CTL_TYPE_ENUMERATED)
            want->value.enumerated[k] = (u32)value;
        else
            want->value.integer[k] = value;
    }
    static struct k_elem_value w;
    w = *want;
    if (au_ioctl(A.ctl, CTL_ELEM_WRITE, &w)) {
        au_ctl_line(i, "write_failed");
        return;
    }
    A.ctl_state[i].done = 1;
    A.ctl_state[i].type = in.type;
    A.ctl_state[i].count = count;
    A.controls_failed--;
    A.controls_set++;
    o_begin("audio_control");
    o_kv_u("n", i + 1u);
    o_kv_s("side", s->capture ? "capture" : "playback");
    o_kv_s("result", "ok");
    o_kv_u("was", (u32)au_value(old, in.type, 0));
    o_kv_u("now", (u32)value);
    o_end();
}

// A control gets another number (imsd's volume). During a call it is written at once; the value
// the control had before the call stays the one it gets back at the end.
static void au_ctl_number(u32 i, u32 x)
{
    static struct k_elem_value w;
    struct tb b;
    tb_init(&b, AC.set[i].value, sizeof(AC.set[i].value));
    tb_u(&b, x);
    if (!A.on || A.ctl < 0 || !A.ctl_state[i].done || A.ctl_state[i].type == CTL_TYPE_ENUMERATED)
        return;
    for (u32 k = 0; k < A.ctl_state[i].count; k++)
        A.ctl_state[i].want.value.integer[k] = (long)x;
    w = A.ctl_state[i].want;
    if (au_ioctl(A.ctl, CTL_ELEM_WRITE, &w))
        A.controls_failed++;
}

// Once a second: a control that something else changed is written again.
static void au_ctl_check(void)
{
    static struct k_elem_value v;
    for (u32 i = 0; i < AC.nset; i++) {
        if (!A.ctl_state[i].done)
            continue;
        memset(&v, 0, sizeof(v));
        v.id = A.ctl_state[i].want.id;
        if (au_ioctl(A.ctl, CTL_ELEM_READ, &v))
            continue;
        int same = 1;
        for (u32 k = 0; k < A.ctl_state[i].count; k++)
            same &= au_value(&v, A.ctl_state[i].type, k) == au_value(&A.ctl_state[i].want, A.ctl_state[i].type, k);
        if (!same) {
            v = A.ctl_state[i].want;
            au_ioctl(A.ctl, CTL_ELEM_WRITE, &v);
            A.rewritten++;
        }
    }
}

static void au_ctl_restore(void)
{
    static struct k_elem_value v;
    for (u32 i = AC.nset; i-- > 0;) {
        if (!A.ctl_state[i].done)
            continue;
        A.ctl_state[i].done = 0;
        if (!AC.restore)
            continue;
        v = A.ctl_state[i].old;
        if (au_ioctl(A.ctl, CTL_ELEM_WRITE, &v))
            A.restore_failed++;
        else
            A.restored++;
    }
}

// --- streams -----------------------------------------------------------------------------------

static struct k_interval *hw_iv(struct k_hw_params *p, int param) { return &p->intervals[param - HW_SAMPLE_BITS]; }

static void hw_set_mask(struct k_hw_params *p, int param, u32 value)
{
    memset(&p->masks[param], 0, sizeof(p->masks[param]));
    p->masks[param].bits[value >> 5] = 1u << (value & 31u);
}

static void hw_set_int(struct k_hw_params *p, int param, u32 value)
{
    struct k_interval *iv = hw_iv(p, param);
    iv->min = iv->max = value;
    iv->flags = IV_INTEGER;
}

static void hw_base(struct k_hw_params *p, u32 rate, u32 channels)
{
    memset(p, 0, sizeof(*p));
    for (u32 m = 0; m < 3u; m++)
        for (u32 w = 0; w < 8u; w++)
            p->masks[m].bits[w] = ~0u;
    for (u32 n = 0; n < COUNT(p->intervals); n++)
        p->intervals[n].max = ~0u;
    p->rmask = ~0u;
    hw_set_mask(p, HW_ACCESS, PCM_ACCESS_RW_INTERLEAVED);
    hw_set_mask(p, HW_FORMAT, PCM_FORMAT_S16_LE);
    hw_set_mask(p, HW_SUBFORMAT, 0);
    hw_set_int(p, HW_SAMPLE_BITS, 16);
    hw_set_int(p, HW_FRAME_BITS, 16u * channels);
    hw_set_int(p, HW_CHANNELS, channels);
    hw_set_int(p, HW_RATE, rate);
}

// One stream: the period of the settings and their number of periods, checked with HW_REFINE and
// then set with HW_PARAMS, which is called once (the capture driver of this kernel must not see
// a second one on the same open device: tools/audio-tone, capture_setup). Playback starts by
// itself when two periods are written; capture is started. A full (capture) or empty (playback)
// buffer stops the stream, and the read or write that follows says so (EPIPE).
static long au_stream(long fd, int capture, u32 rate, u32 channels, u32 *period, u32 *buffer)
{
    static struct k_hw_params p;
    static struct k_sw_params sw;
    u32 want = rate * AC.period_ms / 1000u;
    long r;
    hw_base(&p, rate, channels);
    hw_set_int(&p, HW_PERIOD_SIZE, want);
    hw_set_int(&p, HW_PERIODS, AC.periods);
    if ((r = au_ioctl(fd, PCM_HW_REFINE, &p)) != 0)
        return r;
    hw_base(&p, rate, channels);
    hw_set_int(&p, HW_PERIOD_SIZE, want);
    hw_set_int(&p, HW_PERIODS, AC.periods);
    if ((r = au_ioctl(fd, PCM_HW_PARAMS, &p)) != 0)
        return r;
    *period = hw_iv(&p, HW_PERIOD_SIZE)->min;
    *buffer = hw_iv(&p, HW_BUFFER_SIZE)->min;
    if (*period != want || *buffer < 2u * want || hw_iv(&p, HW_RATE)->min != rate || hw_iv(&p, HW_CHANNELS)->min != channels)
        return -EINVAL;
    memset(&sw, 0, sizeof(sw));
    sw.period_step = 1;
    sw.avail_min = *period;
    sw.xfer_align = 1;
    sw.start_threshold = capture ? *buffer : 2u * *period;
    sw.stop_threshold = *buffer;
    if ((r = au_ioctl(fd, PCM_SW_PARAMS, &sw)) != 0 || (r = au_ioctl(fd, PCM_PREPARE, 0)) != 0)
        return r;
    return capture ? au_ioctl(fd, PCM_START, 0) : 0;
}

static void au_path(char *out, const char *kind, u32 card, int with_device, u32 device, char end)
{
    struct tb b;
    tb_init(&b, out, 64);
    tb_s(&b, "/dev/snd/");
    tb_s(&b, kind);
    tb_u(&b, card);
    if (with_device) {
        char tail[2] = { end, 0 };
        tb_s(&b, "D");
        tb_u(&b, device);
        tb_s(&b, tail);
    }
    out[b.n < 63u ? b.n : 63u] = 0;
}

// mono: frames of one channel, written as the stream's channels. 0, or what the write said.
static long au_write(const s16 *mono, u32 frames)
{
    static s16 out[2u * AU_CHUNK];
    const s16 *src = mono;
    u32 off = 0;
    if (AC.play_channels == 2u) {
        for (u32 i = 0; i < frames; i++)
            out[2u * i] = out[2u * i + 1u] = mono[i];
        src = out;
    }
    if (A.pcm >= 0) {
        ssize_t n = write(A.pcm, src, (size_t)frames * AC.play_channels * 2u);
        if (n < 0)
            return errno == EAGAIN || errno == EWOULDBLOCK ? -EAGAIN : -errno;
        return (u32)n == frames * AC.play_channels * 2u ? 0 : -EAGAIN;
    }
    while (off < frames) {
        struct k_xferi x = { 0, (void *)(uintptr_t)(src + off * AC.play_channels), frames - off };
        long r = au_ioctl(A.pfd, PCM_WRITEI, &x);
        if (r)
            return r;
        if (x.result <= 0)
            return -EAGAIN;
        off += (u32)x.result;
    }
    return 0;
}

static void au_prefill(void)
{
    static const s16 zero[AU_CHUNK];
    u32 left = 2u * A.play_period;
    while (left) {
        u32 n = left < AU_CHUNK ? left : AU_CHUNK;
        if (au_write(zero, n))
            break;
        left -= n;
    }
}

// 20 ms of the other side's sound (n samples at the codec's rate) to the earpiece. A full buffer
// (this clock runs ahead of the card's): the rest is dropped. An empty one (EPIPE): the stream
// is prepared again and gets two periods of silence first.
static void au_play(const s16 *pcm, u32 n)
{
    s16 hw[AU_CHUNK];
    u32 m, sum = 0;
    for (u32 i = 0; i < n; i++)
        sum += (u32)(pcm[i] < 0 ? -pcm[i] : pcm[i]);
    if (sum / (n ? n : 1u) > 1000u)
        A.duck = 10; // the other side speaks: echo_guard holds the microphone down for 200 ms
    if (A.pfd < 0 && A.pcm < 0)
        return;
    rs_push(&A.rs_play, pcm, n);
    while ((m = rs_pull(&A.rs_play, hw, AU_CHUNK)) != 0) {
        for (u32 i = 0; i < m; i++)
            if ((u32)(hw[i] < 0 ? -hw[i] : hw[i]) > A.play_peak)
                A.play_peak = (u32)(hw[i] < 0 ? -hw[i] : hw[i]);
        long r = au_write(hw, m);
        if (r == -EPIPE) {
            A.underruns++;
            if (au_ioctl(A.pfd, PCM_PREPARE, 0)) {
                A.play_errors++;
                continue;
            }
            au_prefill();
            r = au_write(hw, m);
        }
        if (!r)
            A.played += m;
        else if (r == -EAGAIN)
            A.play_dropped += m;
        else
            A.play_errors++;
    }
}

// What the microphone has: whole periods, each read by itself, into the FIFO at the codec's rate.
static void au_read(void)
{
    u32 ch = AC.capture_channels;
    for (int turn = 0; turn < 12 && (A.cfd >= 0 || A.pcm >= 0); turn++) {
        if (A.pcm >= 0) {
            ssize_t got = read(A.pcm, A.part + A.got * ch, (A.capture_period - A.got) * ch * 2u);
            if (got <= 0)
                break;
            A.got += (u32)got / (ch * 2u);
        } else {
            struct k_xferi x = { 0, A.part + A.got * ch, A.capture_period - A.got };
            long r = au_ioctl(A.cfd, PCM_READI, &x);
            if (r == -EPIPE) { // the buffer ran full: start again
                A.overruns++;
                A.got = 0;
                if (au_ioctl(A.cfd, PCM_PREPARE, 0) || au_ioctl(A.cfd, PCM_START, 0)) {
                    A.capture_errors++;
                    break;
                }
                continue;
            }
            if (r == -EAGAIN || r == -EINTR || (!r && x.result <= 0))
                break;
            if (r) {
                A.capture_errors++;
                break;
            }
            A.got += (u32)x.result < A.capture_period - A.got ? (u32)x.result : A.capture_period - A.got;
        }
        if (A.got < A.capture_period)
            continue;
        A.got = 0;
        A.captured += A.capture_period;
        for (u32 off = 0; off < A.capture_period;) {
            s16 one[AU_CHUNK / 2u], made[AU_CHUNK];
            u32 n = A.capture_period - off < COUNT(one) ? A.capture_period - off : (u32)COUNT(one), m;
            for (u32 i = 0; i < n; i++) {
                one[i] = A.part[(off + i) * ch];
                u32 mag = (u32)(one[i] < 0 ? -one[i] : one[i]);
                if (mag > A.capture_peak)
                    A.capture_peak = mag;
            }
            off += n;
            rs_push(&A.rs_capture, one, n);
            while ((m = rs_pull(&A.rs_capture, made, AU_CHUNK)) != 0) {
                if (A.fifo_n + m > AU_FIFO) { // not taken for a quarter of a second: the oldest go
                    u32 drop = A.fifo_n + m - AU_FIFO;
                    memmove(A.fifo, A.fifo + drop, sizeof(s16) * (A.fifo_n - drop));
                    A.fifo_n -= drop;
                    A.capture_dropped += drop;
                }
                memcpy(A.fifo + A.fifo_n, made, sizeof(s16) * m);
                A.fifo_n += m;
            }
        }
    }
}

// 20 ms of the microphone (n samples at the codec's rate) for the encoder; silence when there is
// none. Sending starts when two frames wait, so that the two clocks can drift a frame apart
// before one is missing; more than six waiting are cut down to two.
static void au_capture(s16 *out, u32 n)
{
    au_read();
    if (A.fifo_n > 6u * n) {
        u32 drop = A.fifo_n - 2u * n;
        memmove(A.fifo, A.fifo + drop, sizeof(s16) * (A.fifo_n - drop));
        A.fifo_n -= drop;
        A.capture_dropped += drop;
    }
    if (!A.primed && A.fifo_n >= 2u * n)
        A.primed = 1;
    if (A.primed && A.fifo_n >= n) {
        memcpy(out, A.fifo, sizeof(s16) * n);
        memmove(A.fifo, A.fifo + n, sizeof(s16) * (A.fifo_n - n));
        A.fifo_n -= n;
    } else {
        memset(out, 0, sizeof(s16) * n);
        if (A.primed)
            A.starved++;
        A.primed = 0;
    }
    if (A.duck) {
        A.duck--;
        if (AC.guard) {
            for (u32 i = 0; i < n; i++)
                out[i] = (s16)(out[i] / 4);
            A.ducked++;
        }
    }
}

static void au_tick(u32 now)
{
    if (A.on && A.pcm < 0 && due(&A.check, now)) {
        au_ctl_check();
        arm(&A.check, now + 1000u);
    }
}

static void au_error(const char *stream, long r)
{
    if (!r)
        return;
    o_begin("audio_error");
    o_kv_s("stream", stream);
    o_kv_u("errno", (u32)-r);
    o_end();
}

// The Android side's PCM socket (there the audio service owns the card): S16_LE mono, 20 ms
// frames at the codec's rate, both ways, one line of header first. Non-blocking: the call's loop
// never waits on it.
static long pcm_open(u32 rate)
{
    struct sockaddr_un a;
    const char *name = AC.pcm_socket;
    int abstract = name[0] == '@'; // the Android side's LocalServerSocket: a name, not a file
    if (abstract)
        name++;
    if (strlen(name) + (size_t)abstract >= sizeof(a.sun_path))
        return -ENAMETOOLONG;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -errno;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path + abstract, name, strlen(name) + 1u);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
        long r = -errno;
        close(fd);
        return r;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    char head[80];
    struct tb b;
    tb_init(&b, head, sizeof(head));
    tb_s(&b, "pcm rate=");
    tb_u(&b, rate);
    tb_s(&b, " channels=1 frame_ms=20 format=s16le\n");
    if (b.over || write(fd, head, b.n) != (ssize_t)b.n) {
        close(fd);
        return -EIO;
    }
    return fd;
}

// The controls, then the streams. The call goes on with what could be opened.
static void au_start(u32 codec_rate)
{
    char path[64];
    long r;
    if (A.on)
        return;
    A.on = 1;
    A.codec_rate = codec_rate;
    if (AC.pcm_socket[0]) { // the sound goes to the Android side, not to the card
        AC.play_rate = AC.capture_rate = codec_rate;
        AC.play_channels = AC.capture_channels = 1;
        A.pcm = (int)pcm_open(codec_rate);
        if (A.pcm >= 0) {
            A.play_period = A.capture_period = codec_rate / 50u; // 20 ms
            rs_init(&A.rs_play, codec_rate, codec_rate);
            rs_init(&A.rs_capture, codec_rate, codec_rate);
            A.play_word = A.capture_word = "pcm";
        }
        au_error("pcm", A.pcm < 0 ? A.pcm : 0);
        o_begin("audio");
        o_kv_s("pcm", A.pcm >= 0 ? "connected" : au_errno(A.pcm));
        o_kv_u("rate", codec_rate);
        o_end();
        return;
    }
    au_path(path, "controlC", AC.card, 0, 0, 0);
    A.ctl = au_open(path);
    if (A.ctl < 0) {
        o_begin("audio");
        o_kv_s("controls", au_errno(A.ctl));
        o_end();
    }
    for (u32 i = 0; i < AC.nset && A.ctl >= 0; i++)
        if ((AC.set[i].capture ? AC.capture : AC.play) && (!AC.set[i].output || AC.set[i].output == AC.output))
            au_ctl_set(i);
    if (AC.play) {
        au_path(path, "pcmC", AC.card, 1, AC.play_device, 'p');
        A.pfd = au_open(path);
        r = A.pfd < 0 ? A.pfd : rs_init(&A.rs_play, codec_rate, AC.play_rate) ? -EINVAL
            : au_stream(A.pfd, 0, AC.play_rate, AC.play_channels, &A.play_period, &A.play_buffer);
        A.play_word = r ? au_errno(r) : "ok";
        au_error("playback", r);
        if (r && A.pfd >= 0) {
            au_close(A.pfd);
            A.pfd = -1;
        }
        if (!r)
            au_prefill();
    }
    if (AC.capture) {
        au_path(path, "pcmC", AC.card, 1, AC.capture_device, 'c');
        A.cfd = au_open(path);
        r = A.cfd < 0 ? A.cfd : rs_init(&A.rs_capture, AC.capture_rate, codec_rate) ? -EINVAL
            : AC.capture_rate * AC.period_ms / 1000u * AC.capture_channels > COUNT(A.part) ? -EINVAL
            : au_stream(A.cfd, 1, AC.capture_rate, AC.capture_channels, &A.capture_period, &A.capture_buffer);
        A.capture_word = r ? au_errno(r) : "ok";
        au_error("capture", r);
        if (r && A.cfd >= 0) {
            au_close(A.cfd);
            A.cfd = -1;
        }
    }
    o_begin("audio");
    o_kv_s("playback", A.play_word);
    o_kv_s("capture", A.capture_word);
    o_kv_u("controls_set", A.controls_set);
    o_kv_u("controls_failed", A.controls_failed);
    o_kv_u("playback_rate", AC.play_rate);
    o_kv_u("capture_rate", AC.capture_rate);
    o_kv_u("period_ms", AC.period_ms);
    o_kv_u("periods", AC.periods);
    o_end();
    arm(&A.check, now_ms() + 1000u);
}

// The streams are closed first, then the controls get the values they had.
static void au_stop(void)
{
    if (!A.on)
        return;
    A.on = 0;
    if (A.pcm >= 0) {
        close(A.pcm);
        A.pcm = -1;
    }
    if (A.pfd >= 0) {
        au_ioctl(A.pfd, PCM_DROP, 0);
        au_close(A.pfd);
    }
    if (A.cfd >= 0) {
        au_ioctl(A.cfd, PCM_DROP, 0);
        au_close(A.cfd);
    }
    A.pfd = A.cfd = -1;
    if (A.ctl >= 0) {
        au_ctl_restore();
        au_close(A.ctl);
    }
    A.ctl = -1;
    rs_free(&A.rs_play);
    rs_free(&A.rs_capture);
    o_begin("audio");
    o_kv_s("stopped", "yes");
    o_kv_u("controls_restored", A.restored);
    o_kv_u("controls_not_restored", A.restore_failed + (AC.restore ? 0u : A.controls_set));
    o_kv_u("controls_rewritten", A.rewritten);
    o_end();
    o_begin("audio");
    o_kv_s("playback", A.play_word);
    o_kv_u("frames", A.played);
    o_kv_u("dropped", A.play_dropped);
    o_kv_u("underruns", A.underruns);
    o_kv_u("errors", A.play_errors);
    o_kv_u("peak", A.play_peak);
    o_end();
    o_begin("audio");
    o_kv_s("capture", A.capture_word);
    o_kv_u("frames", A.captured);
    o_kv_u("dropped", A.capture_dropped);
    o_kv_u("overruns", A.overruns);
    o_kv_u("errors", A.capture_errors);
    o_kv_u("starved", A.starved);
    o_kv_u("peak", A.capture_peak);
    o_kv_u("held_down", A.ducked);
    o_end();
}

// The other output (imsd). During a call: the controls of the output that is left get the values
// they had, the last one first, then the controls of the new one are set; the streams stay open.
static void au_output(int output)
{
    static struct k_elem_value v;
    int live = A.on && A.ctl >= 0;
    if (output == AC.output)
        return;
    for (u32 i = AC.nset; live && i-- > 0;) {
        if (AC.set[i].output != AC.output || !A.ctl_state[i].done)
            continue;
        A.ctl_state[i].done = 0;
        v = A.ctl_state[i].old;
        if (au_ioctl(A.ctl, CTL_ELEM_WRITE, &v))
            A.restore_failed++;
        else
            A.restored++;
    }
    AC.output = output;
    for (u32 i = 0; live && i < AC.nset; i++)
        if (AC.set[i].output == output && (AC.set[i].capture ? AC.capture : AC.play))
            au_ctl_set(i);
}

// After au_stop: the counts start again (imsd: the next call).
static void au_reset(void)
{
    if (A.on)
        return;
    memset(&A, 0, sizeof(A));
    A.pcm = -1;
    A.ctl = A.pfd = A.cfd = -1;
    A.play_word = A.capture_word = "off";
}

// ---------------------------------------------------------------------------------------------
// Host build: a card with the controls of the built-in list and two streams that keep time.
// Playback: what is written goes to host_playback_file; the buffer empties at the stream's rate
// and an empty one stops the stream. Capture: host_capture_file (silence after its end) becomes
// readable at the stream's rate. host_busy=playback|capture: that stream cannot be opened.
// host_underrun_at=N: write number N finds the stream stopped. host_reset_at=N: at write number
// N the first control goes back to 0, as if another program had changed it.

#ifdef IMS_REG_HOST
static struct {
    const char *name;
    int type;
    long max;
    const char *items[4];
    long value;
} FC[] = {
    { "SLIMBUS_0_RX Audio Mixer MultiMedia1", CTL_TYPE_BOOLEAN, 1, { 0 }, 0 },
    { "RX1 MIX1 INP1", CTL_TYPE_ENUMERATED, 3, { "ZERO", "SRC1", "RX1", "RX2" }, 0 },
    { "DAC1 Switch", CTL_TYPE_BOOLEAN, 1, { 0 }, 0 },
    { "EAR PA Gain", CTL_TYPE_ENUMERATED, 2, { "POS_6_DB", "POS_2_DB" }, 0 },
    { "RX1 Digital Volume", CTL_TYPE_INTEGER, 124, { 0 }, 3 },
    { "SLIM_0_TX Channels", CTL_TYPE_ENUMERATED, 3, { "One", "Two", "Three" }, 1 },
    { "DEC3 MUX", CTL_TYPE_ENUMERATED, 3, { "ZERO", "DMIC3", "ADC4" }, 0 },
    { "SLIM TX7 MUX", CTL_TYPE_ENUMERATED, 4, { "ZERO", "DEC1", "DEC2", "DEC3" }, 0 },
    { "ADC4 Volume", CTL_TYPE_INTEGER, 3, { 0 }, 0 },
    { "DEC3 Volume", CTL_TYPE_INTEGER, 124, { 0 }, 0 },
    { "MultiMedia1 Mixer SLIM_0_TX", CTL_TYPE_BOOLEAN, 1, { 0 }, 0 },
    { "RX5 MIX1 INP1", CTL_TYPE_ENUMERATED, 4, { "ZERO", "SRC1", "RX1", "RX2" }, 0 }, // the loudspeaker (imsd)
    { "RX6 DSM MUX", CTL_TYPE_ENUMERATED, 2, { "DSM_OFF", "DSM_INV" }, 0 },
    { "RX5 Digital Volume", CTL_TYPE_INTEGER, 124, { 0 }, 0 },
    { "LINEOUT2 Volume", CTL_TYPE_INTEGER, 12, { 0 }, 0 },
    { "LINEOUT4 Volume", CTL_TYPE_INTEGER, 12, { 0 }, 0 },
};

static struct fake_stream {
    int open, file, state, hw_params; // state 0 set up, 1 prepared, 2 running, 3 stopped (xrun)
    u32 rate, channels, buffer, start_at, started_ms;
    u64 moved; // frames written or read since the stream started
} FS[2];
static int fake_log = -1;
static u32 fake_writes;

static void fake_note(const char *what, const char *name, long value)
{
    char line[120];
    struct tb b;
    tb_init(&b, line, sizeof(line));
    tb_s(&b, what);
    tb_s(&b, " ");
    tb_s(&b, name);
    tb_s(&b, "=");
    tb_u(&b, (u32)value);
    tb_s(&b, "\n");
    if (fake_log >= 0 && !b.over && write(fake_log, line, b.n) < 0)
        fake_log = -1;
}

static long fake_open(const char *path)
{
    size_t n = strlen(path);
    if (strstr(path, "controlC")) {
        if (AC.host_log[0])
            fake_log = open(AC.host_log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        return 1000;
    }
    int capture = path[n - 1u] == 'c';
    struct fake_stream *s = &FS[capture];
    if (str_eq(AC.host_busy, capture ? "capture" : "playback") || s->open)
        return -EBUSY;
    memset(s, 0, sizeof(*s));
    s->open = 1;
    s->file = -1;
    if (capture && AC.host_capture[0])
        s->file = open(AC.host_capture, O_RDONLY | O_CLOEXEC);
    if (!capture && AC.host_play[0])
        s->file = open(AC.host_play, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    return 1001 + capture;
}

static void fake_close(long fd)
{
    if (fd == 1000) {
        if (fake_log >= 0)
            close(fake_log);
        fake_log = -1;
        return;
    }
    struct fake_stream *s = &FS[fd - 1001];
    if (s->file >= 0)
        close(s->file);
    s->open = 0;
}

static long fake_control(u32 request, void *arg)
{
    struct k_elem_id *id = arg;
    u32 i;
    for (i = 0; i < COUNT(FC) && strncmp((const char *)id->name, FC[i].name, sizeof(id->name)); i++)
        ;
    if (i == COUNT(FC) || id->iface != CTL_IFACE_MIXER)
        return -ENOENT;
    if (request == CTL_ELEM_INFO) {
        struct k_elem_info *in = arg;
        u32 item = in->value.enumerated.item;
        in->type = FC[i].type;
        in->count = 1;
        in->id.numid = i + 1u;
        if (FC[i].type == CTL_TYPE_ENUMERATED) {
            if (item >= (u32)FC[i].max)
                return -EINVAL;
            in->value.enumerated.items = (u32)FC[i].max;
            memset(in->value.enumerated.name, 0, sizeof(in->value.enumerated.name));
            memcpy(in->value.enumerated.name, FC[i].items[item], strlen(FC[i].items[item]));
        } else {
            in->value.integer.min = 0;
            in->value.integer.max = FC[i].max;
        }
        return 0;
    }
    struct k_elem_value *v = arg;
    if (request == CTL_ELEM_READ) {
        if (FC[i].type == CTL_TYPE_ENUMERATED)
            v->value.enumerated[0] = (u32)FC[i].value;
        else
            v->value.integer[0] = FC[i].value;
        return 0;
    }
    FC[i].value = FC[i].type == CTL_TYPE_ENUMERATED ? (long)v->value.enumerated[0] : v->value.integer[0];
    fake_note("set", FC[i].name, FC[i].value);
    return 0;
}

static long fake_ioctl(long fd, u32 request, void *arg)
{
    if (fd == 1000)
        return request == CTL_ELEM_INFO || request == CTL_ELEM_READ || request == CTL_ELEM_WRITE ? fake_control(request, arg)
               : -ENOTTY;
    int capture = fd == 1002;
    struct fake_stream *s = &FS[capture];
    u32 now = now_ms();
    if (request == PCM_HW_REFINE || request == PCM_HW_PARAMS) {
        struct k_hw_params *p = arg;
        u32 period = hw_iv(p, HW_PERIOD_SIZE)->min, periods = hw_iv(p, HW_PERIODS)->min;
        u32 octets = period * hw_iv(p, HW_CHANNELS)->min * 2u;
        if (period != hw_iv(p, HW_PERIOD_SIZE)->max || periods != hw_iv(p, HW_PERIODS)->max || (periods & (periods - 1u))
            || octets < (capture ? 320u : 128u) || octets > (capture ? 4096u : 12288u) || (capture && octets % 32u))
            return -EINVAL;
        if (request == PCM_HW_PARAMS) {
            if (s->hw_params++)
                abort(); // the capture driver of the phone does not survive a second one
            s->rate = hw_iv(p, HW_RATE)->min;
            s->channels = hw_iv(p, HW_CHANNELS)->min;
            s->buffer = period * periods;
            hw_set_int(p, HW_BUFFER_SIZE, s->buffer);
        }
        return 0;
    }
    if (request == PCM_SW_PARAMS) {
        s->start_at = (u32)((struct k_sw_params *)arg)->start_threshold;
        return 0;
    }
    if (request == PCM_PREPARE || request == PCM_DROP) {
        s->state = request == PCM_PREPARE;
        s->moved = 0;
        return 0;
    }
    if (request == PCM_START) {
        if (s->state != 1)
            return -EBADF;
        s->state = 2;
        s->started_ms = now;
        return 0;
    }
    if (request != PCM_WRITEI && request != PCM_READI)
        return -ENOTTY;
    struct k_xferi *x = arg;
    u64 clock = s->state == 2 ? (u64)(now - s->started_ms) * s->rate / 1000u : 0;
    if (capture) {
        u64 ready = clock > s->moved ? clock - s->moved : 0;
        if (s->state == 2 && ready > s->buffer)
            s->state = 3;
        if (s->state != 2)
            return s->state == 3 ? -EPIPE : -EBADF;
        u32 n = ready < x->frames ? (u32)ready : (u32)x->frames;
        if (!n)
            return -EAGAIN;
        size_t octets = (size_t)n * s->channels * 2u;
        ssize_t got = s->file >= 0 ? read(s->file, x->buf, octets) : 0;
        got = got < 0 ? 0 : got;
        memset((u8 *)x->buf + got, 0, octets - (size_t)got);
        s->moved += n;
        x->result = (long)n;
        return 0;
    }
    fake_writes++;
    if (fake_writes == AC.host_reset_at) {
        FC[0].value = 0;
        fake_note("reset", FC[0].name, 0);
    }
    if (s->state == 2 && (clock >= s->moved || fake_writes == AC.host_underrun_at))
        s->state = 3;
    if (s->state != 1 && s->state != 2)
        return s->state == 3 ? -EPIPE : -EBADF;
    u64 queued = s->moved - clock;
    u32 room = queued < s->buffer ? (u32)(s->buffer - queued) : 0, n = room < x->frames ? room : (u32)x->frames;
    if (!n)
        return -EAGAIN;
    if (s->file >= 0 && write(s->file, x->buf, (size_t)n * s->channels * 2u) < 0)
        return -EIO;
    s->moved += n;
    if (s->state == 1 && s->moved >= s->start_at) {
        s->state = 2;
        s->started_ms = now;
    }
    x->result = (long)n;
    return 0;
}
#endif

#endif
