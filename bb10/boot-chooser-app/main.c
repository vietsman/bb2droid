/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/*
 * boot-chooser-app: the boot chooser app, a full-screen BB10 app for the boot chooser.
 *
 * Runs as an unsigned development-mode BAR (uid 100 like every dev-mode BAR, plus its own gid from 900..999).
 * Draws its own full-screen window (libscreen, software rendering: gfx.c + DejaVu bitmaps in font_data.c) and shows
 * what the boot chooser (boot-chooser.sh serve) is doing: home, progress with steps, settings, details,
 * how it works, and the boot choice when the boot chooser launches the app at boot.
 *
 * Channel (chan.c): reads /pps/services/bb2droid/status (root:<gid> 0640), writes requests to .../request
 * (root:<gid> 0620): hello, refresh, go, cancel, set <key=value>, reset, choose <android|bbos>. The boot chooser checks
 * every request (allow-lists, lock state, sha256 of tools and bundle, card, battery) before it acts; this app has
 * no other authority. Confirming a switch happens on this app's screen, which another app
 * could imitate; go_confirm=system on the boot chooser side adds a system dialog that apps cannot fake.
 *
 * Platform glue only here: libscreen.so.1 and libbps.so.3 are loaded with dlopen, so the
 * executable links only libc. Without libbps it falls back to the screen event loop (no navigator back/exit events).
 * Log: logs/boot-chooser-app.log in the app sandbox (start, window, the first unknown input events, request failures).
 */
#include <dlfcn.h>
#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/keycodes.h>
#include <time.h>
#include <unistd.h>
#include <screen/screen.h>
#include <bps/bps.h>
#include <bps/event.h>
#include <bps/navigator.h>
#include <bps/screen.h>
#include "chan.h"
#include "ui.h"

#define CH_DIR "/pps/services/bb2droid"
#define ACK_WAIT_MS 4000

static FILE *logf;
static void note(const char *fmt, ...)
{
    if (!logf) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(logf, "%ld ", (long)time(NULL));
    vfprintf(logf, fmt, ap);
    fputc('\n', logf);
    fflush(logf);
    va_end(ap);
}

static long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* ---------------------------------------------------------------- libscreen / libbps through dlopen */
static struct {
    __typeof__(&screen_create_context) create_context;
    __typeof__(&screen_create_window) create_window;
    __typeof__(&screen_set_window_property_iv) set_window_property_iv;
    __typeof__(&screen_get_window_property_iv) get_window_property_iv;
    __typeof__(&screen_get_window_property_pv) get_window_property_pv;
    __typeof__(&screen_create_window_buffers) create_window_buffers;
    __typeof__(&screen_destroy_window_buffers) destroy_window_buffers;
    __typeof__(&screen_get_buffer_property_pv) get_buffer_property_pv;
    __typeof__(&screen_get_buffer_property_iv) get_buffer_property_iv;
    __typeof__(&screen_post_window) post_window;
    __typeof__(&screen_create_event) create_event;
    __typeof__(&screen_get_event) get_event;
    __typeof__(&screen_get_event_property_iv) get_event_property_iv;
} s;
static struct {
    __typeof__(&bps_initialize) initialize;
    __typeof__(&bps_get_event) get_event;
    __typeof__(&bps_event_get_domain) event_get_domain;
    __typeof__(&bps_event_get_code) event_get_code;
    __typeof__(&navigator_request_events) nav_request_events;
    __typeof__(&navigator_get_domain) nav_get_domain;
    __typeof__(&navigator_event_get_window_state) nav_window_state;
    __typeof__(&screen_request_events) scr_request_events;
    __typeof__(&screen_get_domain) scr_get_domain;
    __typeof__(&screen_event_get_event) scr_event_get_event;
} b;
static int have_bps;

static int load_libs(void)
{
    void *lib = dlopen("libscreen.so.1", RTLD_NOW);
    if (!lib) { note("dlopen libscreen.so.1: %s", dlerror()); return -1; }
#define LOAD(f) if (!(s.f = (__typeof__(s.f))dlsym(lib, "screen_" #f))) { note("missing screen_" #f); return -1; }
    LOAD(create_context) LOAD(create_window) LOAD(set_window_property_iv) LOAD(get_window_property_iv)
    LOAD(get_window_property_pv) LOAD(create_window_buffers) LOAD(destroy_window_buffers)
    LOAD(get_buffer_property_pv) LOAD(get_buffer_property_iv) LOAD(post_window) LOAD(create_event)
    LOAD(get_event) LOAD(get_event_property_iv)
#undef LOAD
    void *bl = dlopen("libbps.so.3", RTLD_NOW);
    if (!bl) { note("dlopen libbps.so.3: %s (screen events only)", dlerror()); return 0; }
#define BLOAD(f, n) if (!(b.f = (__typeof__(b.f))dlsym(bl, n))) { note("missing %s (screen events only)", n); return 0; }
    BLOAD(initialize, "bps_initialize") BLOAD(get_event, "bps_get_event") BLOAD(event_get_domain, "bps_event_get_domain")
    BLOAD(event_get_code, "bps_event_get_code") BLOAD(nav_request_events, "navigator_request_events")
    BLOAD(nav_get_domain, "navigator_get_domain") BLOAD(nav_window_state, "navigator_event_get_window_state")
    BLOAD(scr_request_events, "screen_request_events") BLOAD(scr_get_domain, "screen_get_domain")
    BLOAD(scr_event_get_event, "screen_event_get_event")
#undef BLOAD
    have_bps = 1;
    return 0;
}

/* ---------------------------------------------------------------- window */
static screen_context_t ctx;
static screen_window_t win;
static screen_event_t sev;
static int W = 720, H = 720, visible = 1, posts, post_fail;
static long touch_at;     /* when the last touch-down came in (for the latency lines in the log) */
static int lat_logged;

static int make_window(void)
{
    int value, size[2] = {0, 0};
    if (s.create_context(&ctx, SCREEN_APPLICATION_CONTEXT) != 0) { note("create_context errno=%d", errno); return -1; }
    if (s.create_window(&win, ctx) != 0) { note("create_window errno=%d", errno); return -1; }
    value = SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE;
    s.set_window_property_iv(win, SCREEN_PROPERTY_USAGE, &value);
    value = SCREEN_FORMAT_RGBX8888;
    s.set_window_property_iv(win, SCREEN_PROPERTY_FORMAT, &value);
    /* Keep the display awake while the chooser is open: BB10 counts the visible windows whose idle mode is
     * KEEP_AWAKE and holds off the display timeout (Screen idle mode types, screen.h). */
    value = SCREEN_IDLE_MODE_KEEP_AWAKE;
    s.set_window_property_iv(win, SCREEN_PROPERTY_IDLE_MODE, &value);
    if (s.get_window_property_iv(win, SCREEN_PROPERTY_SIZE, size) == 0 && size[0] >= 320 && size[1] >= 320) {
        W = size[0];
        H = size[1];
    }
    size[0] = W; size[1] = H;
    s.set_window_property_iv(win, SCREEN_PROPERTY_BUFFER_SIZE, size);
    if (s.create_window_buffers(win, 2) != 0) { note("create_window_buffers errno=%d", errno); return -1; }
    s.create_event(&sev);
    note("window %dx%d", W, H);
    return 0;
}

/* Draws the UI into the next render buffer and posts it. Posting frames less than a refresh apart can lose the
 * window buffers on this phone, so posts wait for idle and lost buffers are rebuilt. */
static void present(void)
{
    screen_buffer_t buf[2] = {NULL, NULL};
    void *ptr = NULL;
    int stride = 0, rect[4] = {0, 0, W, H};
    static int which;
    if (s.get_window_property_pv(win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)buf) != 0 || !buf[0]) {
        s.destroy_window_buffers(win);
        s.create_window_buffers(win, 2);
        note("render buffers rebuilt");
        return;
    }
    screen_buffer_t target = buf[1] ? buf[which & 1] : buf[0];
    which++;
    if (s.get_buffer_property_pv(target, SCREEN_PROPERTY_POINTER, &ptr) != 0 || !ptr) return;
    s.get_buffer_property_iv(target, SCREEN_PROPERTY_STRIDE, &stride);
    long t0 = mono_ms();
    ui_draw((uint32_t *)ptr, stride / 4);
    long t1 = mono_ms();
    if (s.post_window(win, target, 1, rect, SCREEN_WAIT_IDLE) != 0) {
        if (post_fail++ < 5) note("post_window errno=%d", errno);
    } else {
        posts++;
    }
    long t2 = mono_ms();
    /* performance is judged by touch: the first 30 touches log touch-down -> frame posted */
    if (posts == 1) note("first frame: draw %ld ms, post %ld ms", t1 - t0, t2 - t1);
    if (touch_at && lat_logged < 30) {
        note("touch->frame %ld ms (draw %ld ms, post %ld ms)", t2 - touch_at, t1 - t0, t2 - t1);
        lat_logged++;
    }
    touch_at = 0;
}

/* ---------------------------------------------------------------- input */
static int unknown_logged, touch_down, joy_acc;

static void key_event(int flags, int sym)
{
    if (!(flags & KEY_DOWN) || !(flags & KEY_SYM_VALID)) return;
    switch (sym) {
    case KEYCODE_UP: ui_key(UK_UP); return;
    case KEYCODE_DOWN: ui_key(UK_DOWN); return;
    case KEYCODE_LEFT: ui_key(UK_LEFT); return;
    case KEYCODE_RIGHT: ui_key(UK_RIGHT); return;
    case KEYCODE_RETURN: case KEYCODE_KP_ENTER: case KEYCODE_SPACE: ui_key(UK_SELECT); return;
    case KEYCODE_ESCAPE: case KEYCODE_BACKSPACE: ui_key(UK_BACK); return;
    }
    if (sym >= 'a' && sym <= 'z') ui_key(sym);
    else if (sym >= 'A' && sym <= 'Z') ui_key(sym - 'A' + 'a');
    else if (unknown_logged++ < 40) note("key sym=0x%x flags=0x%x (unused)", sym, flags);
}

static void screen_event(screen_event_t e)
{
    int type = SCREEN_EVENT_NONE, pos[2] = {0, 0}, flags = 0, sym = 0, buttons = 0, disp[2] = {0, 0};
    s.get_event_property_iv(e, SCREEN_PROPERTY_TYPE, &type);
    switch (type) {
    case SCREEN_EVENT_MTOUCH_TOUCH:
    case SCREEN_EVENT_MTOUCH_MOVE:
    case SCREEN_EVENT_MTOUCH_RELEASE:
        s.get_event_property_iv(e, SCREEN_PROPERTY_SOURCE_POSITION, pos);
        if (type != SCREEN_EVENT_MTOUCH_MOVE) touch_at = mono_ms();
        ui_touch(pos[0], pos[1], type == SCREEN_EVENT_MTOUCH_TOUCH ? 0 : type == SCREEN_EVENT_MTOUCH_MOVE ? 1 : 2);
        break;
    case SCREEN_EVENT_POINTER:
        s.get_event_property_iv(e, SCREEN_PROPERTY_SOURCE_POSITION, pos);
        s.get_event_property_iv(e, SCREEN_PROPERTY_BUTTONS, &buttons);
        if (buttons && !touch_down) { touch_down = 1; ui_touch(pos[0], pos[1], 0); }
        else if (!buttons && touch_down) { touch_down = 0; ui_touch(pos[0], pos[1], 2); }
        break;
    case SCREEN_EVENT_KEYBOARD:
        s.get_event_property_iv(e, SCREEN_PROPERTY_KEY_FLAGS, &flags);
        s.get_event_property_iv(e, SCREEN_PROPERTY_KEY_SYM, &sym);
        key_event(flags, sym);
        break;
    case SCREEN_EVENT_JOYSTICK:
        /* the Classic trackpad: vertical motion moves the focus, a press selects (format not seen on the device yet) */
        s.get_event_property_iv(e, SCREEN_PROPERTY_DISPLACEMENT, disp);
        s.get_event_property_iv(e, SCREEN_PROPERTY_BUTTONS, &buttons);
        if (unknown_logged++ < 40) note("joystick disp=%d,%d buttons=0x%x", disp[0], disp[1], buttons);
        joy_acc += disp[1] ? disp[1] : disp[0];
        if (joy_acc >= 4) { ui_key(UK_DOWN); joy_acc = 0; }
        else if (joy_acc <= -4) { ui_key(UK_UP); joy_acc = 0; }
        if (buttons) ui_key(UK_SELECT);
        break;
    case SCREEN_EVENT_CLOSE:
        note("window closed");
        exit(0);
    case SCREEN_EVENT_NONE:
        break;
    default:
        if (unknown_logged++ < 40) note("screen event type=%d (unused)", type);
        break;
    }
}

/* ---------------------------------------------------------------- status object: reader thread (?wait,delta) */
/* The thread blocks in read() on status?wait,delta and merges each delta into obj. The main loop takes a copy
 * whenever gen changes. Every 5 s (visible) the main loop also reads the whole object once, in case a delta was
 * missed or ?wait does not behave as documented on this OS build. */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static struct chan_obj obj;
static volatile int gen, reader_up, reader_gone = 1, reader_reads;

static void *reader(void *unused)
{
    static char buf[16384];
    (void)unused;
    for (;;) {
        int fd = open(CH_DIR "/status?wait,delta", O_RDONLY);
        if (fd < 0) {
            pthread_mutex_lock(&mu); reader_gone = 1; reader_up = 0; gen++; pthread_mutex_unlock(&mu);
            sleep(2);
            continue;
        }
        pthread_mutex_lock(&mu); chan_clear(&obj); reader_up = 1; pthread_mutex_unlock(&mu);
        for (;;) {
            int n = (int)read(fd, buf, sizeof buf - 1);
            if (n <= 0) break;
            buf[n] = 0;
            pthread_mutex_lock(&mu);
            int deleted = chan_apply(&obj, buf);
            reader_gone = deleted;
            reader_reads++;
            gen++;
            pthread_mutex_unlock(&mu);
            if (deleted) break;   /* serve made a new object: open it again */
        }
        close(fd);
        pthread_mutex_lock(&mu); reader_up = 0; gen++; pthread_mutex_unlock(&mu);
        sleep(1);
    }
    return NULL;
}

/* ---------------------------------------------------------------- requests */
static char inflight[48], inflight_verb[16];
static long inflight_at, hello_at, seen_at;
static int hello_acked, hello_failed, svc = SVC_WAIT, fg = 1;
static const char *want_seen;   /* "fg" / "bg" to send before the UI's next request */

static int send_req(const char *verb, const char *arg, long now)
{
    if (chan_send(CH_DIR, verb, arg, inflight, sizeof inflight) != 0) {
        note("send %s failed errno=%d", verb, errno);
        inflight[0] = 0;
        if (!strcmp(verb, "hello")) { hello_failed = 1; hello_at = now; }
        return -1;
    }
    snprintf(inflight_verb, sizeof inflight_verb, "%s", verb);
    inflight_at = now;
    if (!strcmp(verb, "hello")) hello_at = now;
    if (!strcmp(verb, "seen") || !strcmp(verb, "hello")) seen_at = now;
    return 0;
}

static void pump_requests(long now)
{
    char verb[16], arg[48];
    if (inflight[0]) {
        if (now - inflight_at < ACK_WAIT_MS) return;
        note("no ack for %s %s", inflight_verb, inflight);
        if (!strcmp(inflight_verb, "hello")) { hello_acked = 0; hello_failed = 1; }
        inflight[0] = 0;
    }
    if (!hello_acked) {   /* nothing else before the boot chooser answered hello; try again every 5 s */
        if (now - hello_at >= 5000 || hello_at == 0) send_req("hello", "", now);
        while (ui_take_request(verb, sizeof verb, arg, sizeof arg))
            if (!strcmp(verb, "hello")) hello_at = 0;   /* Retry: the next turn says hello at once */
        return;
    }
    if (want_seen) { const char *w = want_seen; want_seen = NULL; send_req("seen", w, now); return; }
    if (ui_take_request(verb, sizeof verb, arg, sizeof arg)) { send_req(verb, arg, now); return; }
    if (fg && now - seen_at >= 20000) send_req("seen", "fg", now);   /* heartbeat: the boot chooser keeps dialogs away while we are in front */
}

static void check_ack(const char *text)
{
    char ack[48] = "";
    const char *p = strstr(text, "ack::");
    while (p && p != text && p[-1] != '\n') p = strstr(p + 1, "ack::");
    if (p) {
        size_t l = strcspn(p + 5, "\n");
        if (l >= sizeof ack) l = sizeof ack - 1;
        memcpy(ack, p + 5, l);
        ack[l] = 0;
    }
    if (inflight[0] && !strcmp(ack, inflight)) {
        if (!strcmp(inflight_verb, "hello")) { hello_acked = 1; hello_failed = 0; }
        inflight[0] = 0;
    }
}

/* Feeds the UI with the merged object; full = text of a whole-object read to merge first (may be NULL) */
static void refresh_ui(const char *full)
{
    static char text[16384];
    int up, gone;
    pthread_mutex_lock(&mu);
    if (full) { chan_clear(&obj); chan_apply(&obj, full); }
    chan_text(&obj, text, sizeof text);
    up = reader_up || full;
    gone = reader_gone && !full;
    pthread_mutex_unlock(&mu);
    check_ack(text);
    if (!up || gone || !text[0]) {
        svc = hello_acked || hello_failed ? SVC_NONE : SVC_WAIT;
        hello_acked = 0;   /* the boot chooser went away: say hello again when it is back */
    } else if (strstr(text, "state::down")) svc = SVC_DOWN;
    else if (hello_acked) svc = SVC_OK;
    else svc = hello_failed ? SVC_NOREPLY : SVC_WAIT;
    ui_status(text, svc);
}

int main(void)
{
    static char full[16384];
    logf = fopen("logs/boot-chooser-app.log", "a");
    note("start v2 pid=%d uid=%d gid=%d", (int)getpid(), (int)getuid(), (int)getgid());
    if (load_libs() != 0 || make_window() != 0) return 2;
    if (have_bps) {
        if (b.initialize() != 0) { note("bps_initialize failed (screen events only)"); have_bps = 0; }
        else { b.nav_request_events(0); b.scr_request_events(ctx); note("bps on"); }
    }
    ui_init(W, H);
    pthread_t th;
    if (pthread_create(&th, NULL, reader, NULL) != 0) note("reader thread failed errno=%d", errno);
    long last_full = -100000, last_gen = -1;
    int frames = 0;
    for (;;) {
        int wait = visible ? 250 : 2000;
        if (have_bps) {
            bps_event_t *ev = NULL;
            /* hidden: sleep until the navigator or the screen has something (no timer wake-ups in the background) */
            if (b.get_event(&ev, visible ? wait : -1) == BPS_SUCCESS && ev) {
                int dom = b.event_get_domain(ev);
                if (dom == b.scr_get_domain()) {
                    screen_event(b.scr_event_get_event(ev));
                } else if (dom == b.nav_get_domain()) {
                    unsigned code = b.event_get_code(ev);
                    if (code == NAVIGATOR_EXIT) {
                        note("navigator exit frames=%d posts=%d reads=%d", frames, posts, reader_reads);
                        if (!inflight[0]) chan_send(CH_DIR, "seen", "bg", inflight, sizeof inflight);
                        return 0;
                    }
                    if (code == NAVIGATOR_BACK) ui_key(UK_BACK);
                    if (code == NAVIGATOR_WINDOW_STATE) {
                        navigator_window_state_t st = b.nav_window_state(ev);
                        int was_fg = fg;
                        visible = st != NAVIGATOR_WINDOW_INVISIBLE;
                        fg = st == NAVIGATOR_WINDOW_FULLSCREEN;
                        if (fg != was_fg) want_seen = fg ? "fg" : "bg";
                        if (visible) ui_key(0);   /* redraw */
                        note("window state %d", (int)st);
                    }
                }
            }
        } else if (s.get_event(ctx, sev, (uint64_t)wait * 1000000ull) == 0) {
            screen_event(sev);
        }
        long now = mono_ms();
        ui_time((long)time(NULL), now);
        if (gen != last_gen) { last_gen = gen; refresh_ui(NULL); }
        if (now - last_full >= (visible ? 5000 : 30000)) {
            last_full = now;
            if (chan_read(CH_DIR, full, sizeof full) >= 0) refresh_ui(full);
            else refresh_ui(NULL);
        }
        pump_requests(now);
        if (ui_dirty() && visible) { present(); frames++; }
    }
}
