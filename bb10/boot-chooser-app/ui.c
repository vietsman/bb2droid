/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app - screens, layout and input. See ui.h.
 *
 * Screens: CONNECT (waiting for the boot chooser's first answer), NOSERVICE, HOME, PROGRESS, SETTINGS, DETAILS, HOW, CHOOSE
 * (boot choice when the boot chooser launched the app at boot), plus the CONFIRM overlay before a switch.
 * The status object (written by the boot chooser, boot-chooser.sh) carries:
 *   state ack t                       service state, last acked nonce, time of the write
 *   cfg  default=;auto=;countdown=;skip=;boot=;armed=;confirm=
 *   info fails=;maxf=;card=;bundle=;tools=;folder=;lock=;batt=;ready=     readywhy  last  notice nseq
 *   flow fseq step steps left log result why todo                         progress of a switch or rehearsal
 *   choose chseq chleft chdef chauto chwhy                                 boot choice
 * All text the user sees is English and ASCII except a few symbols from the font (check, cross, dots, ellipsis).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfx.h"
#include "ui.h"

/* ---------------------------------------------------------------- colours */
#define C_BG     RGB(16, 20, 24)
#define C_CARD   RGB(28, 35, 42)
#define C_LINE   RGB(48, 58, 68)
#define C_TEXT   RGB(236, 239, 241)
#define C_SUB    RGB(154, 165, 174)
#define C_DIM    RGB(100, 110, 120)
#define C_ACC    RGB(61, 220, 132)    /* Android green */
#define C_ACCD   RGB(10, 36, 22)      /* text on green */
#define C_BLUE   RGB(79, 179, 246)
#define C_WARN   RGB(245, 185, 66)
#define C_BAD    RGB(242, 104, 94)
#define C_SCRIM  RGB(0, 0, 0)

#define CHECK "\xe2\x9c\x93"
#define CROSS "\xe2\x9c\x97"
#define DOT   "\xc2\xb7"
#define ELL   "\xe2\x80\xa6"

/* ---------------------------------------------------------------- model */
#define NSTEP 8
static const char *STEP_ID[NSTEP] = {"check", "reserve", "verify", "wait", "export", "dry", "wake", "handover"};
static const char *STEP_NAME[NSTEP] = {"Check tools", "Reserve memory", "Verify kernel bundle", "Wait for a safe window",
                                       "Export watchdog state", "Dry run", "Wake screen, pause watchdog", "Hand over to Linux"};
static const int STEP_WEIGHT[NSTEP] = {1, 1, 1, 6, 1, 1, 1, 1};

struct step { char st[8]; long t0; int dur; char clk[12]; };
static struct {
    int svc;
    char state[16], ack[48];
    /* cfg */
    char def[12], skip[16], confirm[12];
    int autos, countdown, bootdlg, armed;
    /* info */
    int fails, maxf, batt, ready;
    char card[16], bundle[16], tools[40], folder[16], lock[16], readywhy[120], last[200], notice[160];
    char nseq[40];
    /* flow */
    char flow[16], step[16], log[600], result[16], why[200], todo[200];
    char fseq[40];
    long tw;                  /* tw = "t" of the last status write */
    int left;
    struct step steps[NSTEP];
    /* boot choice */
    int ch_on, ch_left, ch_auto;
    char ch_seq[40];
    char ch_def[12], ch_why[160];
} M;

/* ---------------------------------------------------------------- ui state */
enum scr { S_CONNECT, S_NOSERVICE, S_HOME, S_PROGRESS, S_SETTINGS, S_DETAILS, S_HOW, S_CHOOSE };
static int W = 720, H = 720;
static int screen = S_CONNECT, confirm_on, dirty = 1;
static long now_s, now_ms, left_at_ms;          /* left_at_ms: when M.left was read (to count down between writes) */
static long ch_left_at_ms;
static char seen_fseq[40], seen_nseq[40], seen_chseq[40];
static char banner[200];
static long banner_until;
static int focus_want;   /* button id to focus after the next draw (the safe button of the confirm overlay) */
/* optimistic settings: shown until cfg confirms them or 4 s pass */
static char pend_key[16], pend_val[16];
static long pend_until;

#define QREQ 8
static struct { char verb[12]; char arg[40]; } reqq[QREQ];
static int reqn;

static void request(const char *verb, const char *arg)
{
    if (reqn >= QREQ) return;
    snprintf(reqq[reqn].verb, sizeof reqq[reqn].verb, "%s", verb);
    snprintf(reqq[reqn].arg, sizeof reqq[reqn].arg, "%s", arg ? arg : "");
    reqn++;
}

int ui_take_request(char *verb, int vlen, char *arg, int alen)
{
    if (reqn == 0) return 0;
    snprintf(verb, (size_t)vlen, "%s", reqq[0].verb);
    snprintf(arg, (size_t)alen, "%s", reqq[0].arg);
    memmove(&reqq[0], &reqq[1], sizeof reqq[0] * (size_t)(reqn - 1));
    reqn--;
    return 1;
}

static void show_banner(const char *msg)
{
    snprintf(banner, sizeof banner, "%s", msg);
    banner_until = now_ms + 3500;
    dirty = 1;
}

/* ---------------------------------------------------------------- status parsing */
/* Value of the last "name:enc:value" line (PPS flags like "[n]" skipped) */
static int attr(const char *t, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    int found = 0;
    out[0] = 0;
    while (t && *t) {
        const char *e = strchr(t, '\n');
        size_t len = e ? (size_t)(e - t) : strlen(t);
        const char *l = t;
        if (len && *l == '[') {
            const char *b = memchr(l, ']', len);
            if (b) { len -= (size_t)(b + 1 - l); l = b + 1; }
        }
        if (len > nl && !strncmp(l, name, nl) && l[nl] == ':') {
            const char *v = memchr(l + nl + 1, ':', len - nl - 1);
            if (v) {
                size_t vl = len - (size_t)(v + 1 - l);
                if (vl >= n) vl = n - 1;
                memcpy(out, v + 1, vl);
                out[vl] = 0;
                found = 1;
            }
        }
        if (!e) break;
        t = e + 1;
    }
    return found;
}

/* "a=1;b=x" -> value of key */
static int kv(const char *list, const char *key, char *out, size_t n)
{
    size_t kl = strlen(key);
    const char *p = list;
    out[0] = 0;
    while (p && *p) {
        const char *e = strchr(p, ';');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t vl = len - kl - 1;
            if (vl >= n) vl = n - 1;
            memcpy(out, p + kl + 1, vl);
            out[vl] = 0;
            return 1;
        }
        p = e ? e + 1 : NULL;
    }
    return 0;
}

static int kvi(const char *list, const char *key, int dflt)
{
    char v[24];
    return kv(list, key, v, sizeof v) && v[0] ? atoi(v) : dflt;
}

static int running(void) { return !strcmp(M.flow, "switch") || !strcmp(M.flow, "rehearsal") || !strcmp(M.flow, "boot"); }

void ui_status(const char *t, int svc)
{
    char cfg[200], info[300], v[64], steps[600];
    int old_left = M.left, old_ch_left = M.ch_left;
    char snapshot[sizeof M];
    memcpy(snapshot, &M, sizeof M);
    memset(&M, 0, sizeof M);
    M.svc = svc;
    attr(t, "state", M.state, sizeof M.state);
    attr(t, "ack", M.ack, sizeof M.ack);
    if (attr(t, "t", v, sizeof v)) M.tw = atol(v);
    attr(t, "cfg", cfg, sizeof cfg);
    kv(cfg, "default", M.def, sizeof M.def);
    kv(cfg, "skip", M.skip, sizeof M.skip);
    kv(cfg, "confirm", M.confirm, sizeof M.confirm);
    M.autos = kvi(cfg, "auto", 0);
    M.countdown = kvi(cfg, "countdown", 10);
    M.bootdlg = kvi(cfg, "boot", 1);
    M.armed = kvi(cfg, "armed", 0);
    attr(t, "info", info, sizeof info);
    M.fails = kvi(info, "fails", 0);
    M.maxf = kvi(info, "maxf", 2);
    M.batt = kvi(info, "batt", -1);
    M.ready = kvi(info, "ready", 0);
    kv(info, "card", M.card, sizeof M.card);
    kv(info, "bundle", M.bundle, sizeof M.bundle);
    kv(info, "tools", M.tools, sizeof M.tools);
    kv(info, "folder", M.folder, sizeof M.folder);
    kv(info, "lock", M.lock, sizeof M.lock);
    attr(t, "readywhy", M.readywhy, sizeof M.readywhy);
    attr(t, "last", M.last, sizeof M.last);
    attr(t, "notice", M.notice, sizeof M.notice);
    attr(t, "nseq", M.nseq, sizeof M.nseq);
    attr(t, "flow", M.flow, sizeof M.flow);
    attr(t, "fseq", M.fseq, sizeof M.fseq);
    attr(t, "step", M.step, sizeof M.step);
    M.left = attr(t, "left", v, sizeof v) && v[0] ? atoi(v) : -1;
    attr(t, "log", M.log, sizeof M.log);
    attr(t, "result", M.result, sizeof M.result);
    attr(t, "why", M.why, sizeof M.why);
    attr(t, "todo", M.todo, sizeof M.todo);
    attr(t, "steps", steps, sizeof steps);
    for (int i = 0; i < NSTEP; i++) snprintf(M.steps[i].st, sizeof M.steps[i].st, "pend");
    {   /* id:state:start:dur:HHMMSS,... */
        char *p = steps;
        while (p && *p) {
            char *e = strchr(p, ',');
            if (e) *e = 0;
            char id[16] = "", st[8] = "", clk[12] = "";
            long t0 = 0;
            int dur = 0;
            if (sscanf(p, "%15[^:]:%7[^:]:%ld:%d:%11s", id, st, &t0, &dur, clk) >= 2)
                for (int i = 0; i < NSTEP; i++)
                    if (!strcmp(id, STEP_ID[i])) {
                        snprintf(M.steps[i].st, sizeof M.steps[i].st, "%s", st);
                        M.steps[i].t0 = t0;
                        M.steps[i].dur = dur;
                        snprintf(M.steps[i].clk, sizeof M.steps[i].clk, "%s", clk);
                    }
            p = e ? e + 1 : NULL;
        }
    }
    M.ch_on = attr(t, "choose", v, sizeof v) && !strcmp(v, "1");
    attr(t, "chseq", M.ch_seq, sizeof M.ch_seq);
    M.ch_left = attr(t, "chleft", v, sizeof v) && v[0] ? atoi(v) : -1;
    M.ch_auto = attr(t, "chauto", v, sizeof v) && !strcmp(v, "1");
    attr(t, "chdef", M.ch_def, sizeof M.ch_def);
    attr(t, "chwhy", M.ch_why, sizeof M.ch_why);

    /* Only a changed value restarts a countdown.  The status heartbeat ("t") changes every
     * 20 s while the app is in front (seen fg), and resetting on it made "Wait for a safe
     * window" jump back to the same value every 20 s (380 s -> 360 s -> 380 s). */
    if (M.left != old_left) left_at_ms = now_ms;
    if (M.ch_left != old_ch_left) ch_left_at_ms = now_ms;
    if (memcmp(snapshot, &M, sizeof M) != 0) dirty = 1;

    /* screen changes driven by the boot chooser */
    if (svc == SVC_NONE || svc == SVC_DOWN || svc == SVC_NOREPLY) {
        if (screen != S_HOW) screen = S_NOSERVICE;
        return;
    }
    if (svc == SVC_WAIT) { if (screen == S_NOSERVICE) screen = S_CONNECT; return; }
    if (screen == S_CONNECT || screen == S_NOSERVICE) { screen = running() ? S_PROGRESS : S_HOME; dirty = 1; }
    if (M.ch_on && M.ch_seq[0] && strcmp(M.ch_seq, seen_chseq)) { snprintf(seen_chseq, sizeof seen_chseq, "%s", M.ch_seq); screen = S_CHOOSE; confirm_on = 0; dirty = 1; }
    if (screen == S_CHOOSE && !M.ch_on) { screen = running() ? S_PROGRESS : S_HOME; dirty = 1; }
    if (M.fseq[0] && strcmp(M.fseq, seen_fseq)) {
        /* a new switch or rehearsal: show its progress (the first status after start only if it is still running) */
        int first = !seen_fseq[0];
        snprintf(seen_fseq, sizeof seen_fseq, "%s", M.fseq);
        if ((!first || running()) && screen != S_CHOOSE) { screen = S_PROGRESS; confirm_on = 0; }
        dirty = 1;
    }
    if (M.nseq[0] && strcmp(M.nseq, seen_nseq)) {
        int first = !seen_nseq[0];
        snprintf(seen_nseq, sizeof seen_nseq, "%s", M.nseq);
        if (!first && M.notice[0]) show_banner(M.notice);   /* an old notice from before the app started is not news */
    }
    if (pend_key[0]) {
        char cur[16] = "";
        if (!strcmp(pend_key, "default")) snprintf(cur, sizeof cur, "%s", M.def);
        else if (!strcmp(pend_key, "auto")) snprintf(cur, sizeof cur, "%d", M.autos);
        else if (!strcmp(pend_key, "countdown")) snprintf(cur, sizeof cur, "%d", M.countdown);
        else if (!strcmp(pend_key, "skip_key")) snprintf(cur, sizeof cur, "%s", M.skip);
        else if (!strcmp(pend_key, "boot_dialog")) snprintf(cur, sizeof cur, "%d", M.bootdlg);
        if (!strcmp(cur, pend_val)) { pend_key[0] = 0; show_banner("Saved."); }
    }
}

void ui_time(long s, long ms)
{
    long old_s = now_s;
    now_s = s;
    now_ms = ms;
    if (banner[0] && ms > banner_until) { banner[0] = 0; dirty = 1; }
    if (pend_key[0] && ms > pend_until) { pend_key[0] = 0; show_banner("Not saved. Try again."); }
    /* countdowns move once a second */
    if (s != old_s && ((screen == S_PROGRESS && running()) || screen == S_CHOOSE || (screen == S_HOME && running())))
        dirty = 1;
}

int ui_dirty(void) { int d = dirty; dirty = 0; return d; }

void ui_init(int w, int h) { W = w; H = h; screen = S_CONNECT; dirty = 1; }

/* ---------------------------------------------------------------- widgets */
#define NBTN 24
enum { B_NORMAL, B_PRIMARY, B_DANGER, B_DISABLED, B_SEG_ON, B_SEG_OFF, B_TOGGLE };
static struct btn { int id, x, y, w, h, style; const char *label; } btns[NBTN];
static int nbtn, focus = -1, pressed = -1;
static canvas_t *cv;

/* ids */
enum { ID_START = 1, ID_SETTINGS, ID_DETAILS, ID_HOW, ID_BACK, ID_PROGRESS, ID_CANCEL, ID_DONE, ID_RETRY, ID_REFRESH,
       ID_CONF_NO, ID_CONF_YES, ID_DEF_A, ID_DEF_B, ID_AUTO, ID_CD5, ID_CD10, ID_CD20, ID_SK_M, ID_SK_P, ID_SK_N,
       ID_BOOTDLG, ID_RESET, ID_CH_BB10, ID_CH_ANDROID };

static void add_btn(int id, int x, int y, int w, int h, int style, const char *label)
{
    if (nbtn < NBTN) btns[nbtn++] = (struct btn){id, x, y, w, h, style, label};
}

static int focused_id(void) { return focus >= 0 && focus < nbtn ? btns[focus].id : 0; }

static void button(int id, int x, int y, int w, int h, int style, const char *label)
{
    int is_focus = focused_id() == id, is_press = pressed == id;
    uint32_t bg, fg, border = 0;
    switch (style) {
    case B_PRIMARY: bg = is_press ? RGB(40, 170, 100) : C_ACC; fg = C_ACCD; break;
    case B_DANGER: bg = is_press ? RGB(70, 30, 30) : C_CARD; fg = C_BAD; border = C_BAD; break;
    case B_DISABLED: bg = C_CARD; fg = C_DIM; border = C_LINE; break;
    case B_SEG_ON: bg = C_ACC; fg = C_ACCD; break;
    case B_SEG_OFF: bg = is_press ? C_LINE : C_CARD; fg = C_SUB; border = C_LINE; break;
    default: bg = is_press ? C_LINE : C_CARD; fg = C_TEXT; border = C_LINE; break;
    }
    gfx_round(cv, x, y, w, h, 14, bg, 0);
    if (border) gfx_round(cv, x, y, w, h, 14, border, 2);
    if (is_focus) gfx_round(cv, x - 4, y - 4, w + 8, h + 8, 18, C_BLUE, 3);
    const struct bitmap_font *f = &F_BODYB;
    int tw = gfx_text_width(f, label);
    if (tw > w - 12) { f = &F_SMALL; tw = gfx_text_width(f, label); }
    gfx_text_fit(cv, f, x + (w - tw) / 2 > x + 8 ? x + (w - tw) / 2 : x + 8, y + h / 2 + (f->ascent - f->descent) / 2 - 2, w - 16, fg, label);
    add_btn(id, x, y, w, h, style, label);
}

static void toggle(int id, int x, int y, int on, const char *label)
{
    int w = 104, h = 56, is_focus = focused_id() == id;
    gfx_round(cv, x, y, w, h, h / 2, on ? C_ACC : C_LINE, 0);
    gfx_circle(cv, on ? x + w - h / 2 : x + h / 2, y + h / 2, h / 2 - 6, on ? RGB(255, 255, 255) : C_SUB);
    if (is_focus) gfx_round(cv, x - 4, y - 4, w + 8, h + 8, h / 2 + 4, C_BLUE, 3);
    add_btn(id, x, y, w, h, B_TOGGLE, label);
}

static void topbar(const char *title, const char *chip, uint32_t chip_col)
{
    gfx_text_fit(cv, &F_TITLE, 28, 58, chip ? 440 : 660, C_TEXT, title);
    if (chip && chip[0]) {
        int tw = gfx_text_width(&F_SMALL, chip);
        int x = W - 28 - tw - 28;
        gfx_round(cv, x, 22, tw + 28, 44, 22, chip_col, 2);
        gfx_text(cv, &F_SMALL, x + 14, 52, chip_col, chip);
    }
    gfx_fill(cv, 0, 84, W, 2, C_LINE);
}

static void draw_banner(void)
{
    if (!banner[0]) return;
    /* over the title bar for a few seconds, so it never hides a result or a button */
    int w = gfx_text_width(&F_BODY, banner) + 48;
    if (w > W - 32) w = W - 32;
    int x = (W - w) / 2, y = 12;
    gfx_round(cv, x, y, w, 62, 31, RGB(58, 70, 82), 0);
    gfx_round(cv, x, y, w, 62, 31, C_BLUE, 2);
    gfx_text_fit(cv, &F_BODY, x + 24, y + 41, w - 48, C_TEXT, banner);
}

/* ---------------------------------------------------------------- text helpers */
static const char *skip_name(const char *s)
{
    return !strcmp(s, "bid_plus") ? "Volume Up" : !strcmp(s, "none") ? "None" : "Volume Down";
}

static void next_boot_text(char *a, size_t na, char *b, size_t nb)
{
    if (!M.bootdlg) snprintf(a, na, "BB10, no prompt");
    else if (M.autos) snprintf(a, na, "%s after a %d s countdown", !strcmp(M.def, "android") ? "Android" : "BB10", M.countdown);
    else snprintf(a, na, "Ask; BB10 if there is no answer");
    snprintf(b, nb, "Skip key: %s  " DOT "  Unconfirmed tries: %d/%d", skip_name(M.skip), M.fails, M.maxf);
}

static int left_now(void)
{
    if (M.left < 0) return -1;
    int l = M.left - (int)((now_ms - left_at_ms) / 1000);
    return l < 0 ? 0 : l;
}

static int step_index(const char *id)
{
    for (int i = 0; i < NSTEP; i++) if (!strcmp(id, STEP_ID[i])) return i;
    return -1;
}

/* 0..1000 */
static int progress_permille(void)
{
    int total = 0, got = 0;
    for (int i = 0; i < NSTEP; i++) {
        total += STEP_WEIGHT[i] * 1000;
        if (!strcmp(M.steps[i].st, "done") || !strcmp(M.steps[i].st, "skip")) got += STEP_WEIGHT[i] * 1000;
        else if (!strcmp(M.steps[i].st, "run") && i == 3) {
            int l = left_now();
            int frac = l < 0 ? 0 : 1000 - (l > 480 ? 480 : l) * 1000 / 480;
            got += STEP_WEIGHT[i] * frac;
        }
    }
    return got * 1000 / total;
}

/* seconds until the handover, -1 if unknown */
static int eta_seconds(void)
{
    int wi = 3;
    if (!strcmp(M.steps[wi].st, "pend")) return -1;
    if (!strcmp(M.steps[wi].st, "run")) { int l = left_now(); return l < 0 ? -1 : l + 20; }
    int rest = 0;
    for (int i = wi + 1; i < NSTEP; i++) if (!strcmp(M.steps[i].st, "pend") || !strcmp(M.steps[i].st, "run")) rest += 4;
    return rest;
}

static void fmt_mmss(char *o, size_t n, int s) { snprintf(o, n, "%d:%02d", s / 60, s % 60); }

/* "HHMMSS" (local time written by the boot chooser) -> "HH:MM:SS"; "" if not given */
static void clock_of(char *o, size_t n, const char *c)
{
    if (strlen(c) == 6 && strspn(c, "0123456789") == 6) snprintf(o, n, "%.2s:%.2s:%.2s", c, c + 2, c + 4);
    else o[0] = 0;
}

/* ---------------------------------------------------------------- screens */
static void scr_connect(const char *msg, const char *sub)
{
    topbar("Android Switcher", NULL, 0);
    gfx_wrap(cv, &F_TITLE, 48, 300, W - 96, 44, C_TEXT, msg, 3);
    if (sub) gfx_wrap(cv, &F_BODY, 48, 400, W - 96, 38, C_SUB, sub, 5);
}

static void scr_noservice(void)
{
    const char *msg = M.svc == SVC_DOWN ? "The boot chooser is turned off." : M.svc == SVC_NOREPLY ? "The boot chooser is not responding."
                                                                                       : "The boot chooser is still starting.";
    const char *sub = M.svc == SVC_DOWN ? "Turn it on from a root shell: boot-chooser.sh enable"
                    : "Right after a restart the service starts once BB10 is unlocked. Wait a moment and tap Retry.";
    scr_connect(msg, sub);
    button(ID_RETRY, 24, H - 112, 324, 88, B_PRIMARY, "Retry");
    button(ID_HOW, 372, H - 112, 324, 88, B_NORMAL, "How it works");
}

static void scr_home(void)
{
    char chip[24], a[160], b[200], l1[200];
    int run = running();
    snprintf(chip, sizeof chip, "%s", M.armed ? "Armed" : "Rehearsal mode");
    topbar("Android Switcher", chip, M.armed ? C_ACC : C_WARN);

    /* status card */
    gfx_round(cv, 24, 104, W - 48, 212, 18, C_CARD, 0);
    uint32_t dot = run ? C_BLUE : M.ready ? C_ACC : C_WARN;
    const char *head = run ? (!strcmp(M.flow, "rehearsal") ? "Rehearsal running" : "Preparing Android")
                     : M.ready ? "BB10 is running" : "Not ready";
    gfx_circle(cv, 56, 150, 11, dot);
    gfx_text_fit(cv, &F_HEAD, 80, 166, W - 128, C_TEXT, head);
    if (run) {
        int si = step_index(M.step), l = left_now(), rw = 0;
        char r[24] = "";
        if (si == 3 && l >= 0) { snprintf(r, sizeof r, "%d s left", l); rw = gfx_text_width(&F_BODY, r) + 16; gfx_text(cv, &F_BODY, W - 48 - rw + 16, 216, C_BLUE, r); }
        if (si >= 0) snprintf(l1, sizeof l1, "%d/%d  %s", si + 1, NSTEP, STEP_NAME[si]);
        else snprintf(l1, sizeof l1, "Starting" ELL);
        gfx_text_fit(cv, &F_BODY, 48, 216, W - 96 - rw, C_SUB, l1);
        int pm = progress_permille();
        gfx_round(cv, 48, 236, W - 96, 12, 6, C_LINE, 0);
        if (pm > 0) gfx_round(cv, 48, 236, (W - 96) * pm / 1000 < 12 ? 12 : (W - 96) * pm / 1000, 12, 6, C_BLUE, 0);
    } else if (!M.ready) {
        snprintf(l1, sizeof l1, "%s", M.readywhy[0] ? M.readywhy : "Some checks failed. See Details.");
        gfx_wrap(cv, &F_BODY, 48, 216, W - 96, 34, C_WARN, l1, 2);
    } else {
        gfx_wrap(cv, &F_BODY, 48, 216, W - 96, 34, C_SUB,
                 M.armed ? "Ready to start Android." : "Rehearsal mode: every step runs, then it stops before the switch.", 2);
    }
    snprintf(l1, sizeof l1, "Last: %s", M.last[0] ? M.last : "nothing yet");
    gfx_text_fit(cv, &F_SMALL, 48, 294, W - 96, C_DIM, l1);

    /* next boot card */
    gfx_round(cv, 24, 330, W - 48, 128, 18, C_CARD, 0);
    gfx_text(cv, &F_SMALL, 48, 366, C_DIM, "NEXT BOOT");
    next_boot_text(a, sizeof a, b, sizeof b);
    gfx_text_fit(cv, &F_BODYB, 48, 406, W - 96, C_TEXT, a);
    gfx_text_fit(cv, &F_SMALL, 48, 440, W - 96, C_SUB, b);

    /* actions */
    if (run) button(ID_PROGRESS, 24, 476, W - 48, 96, B_PRIMARY, "Show progress");
    else button(ID_START, 24, 476, W - 48, 96, M.ready ? B_PRIMARY : B_DISABLED, M.armed ? "Start Android" : "Rehearse");
    int bw = (W - 48 - 24) / 3;
    button(ID_SETTINGS, 24, 592, bw, 88, B_NORMAL, "Settings");
    button(ID_DETAILS, 24 + bw + 12, 592, bw, 88, B_NORMAL, "Details");
    button(ID_HOW, 24 + 2 * (bw + 12), 592, bw, 88, B_NORMAL, "How it works");
}

static void scr_progress(void)
{
    char chip[32] = "", t[120];
    int run = running();
    const char *title = !strcmp(M.flow, "rehearsal") || (!run && !M.armed) ? "Rehearsal" : "Switching to Android";
    uint32_t chipc = C_BLUE;
    if (run) {
        int e = eta_seconds();
        if (e >= 0) { char mm[16]; fmt_mmss(mm, sizeof mm, e); snprintf(chip, sizeof chip, "about %s left", mm); }
    } else if (!strcmp(M.result, "ok")) { snprintf(chip, sizeof chip, "Finished"); chipc = C_ACC; }
    else if (!strcmp(M.result, "launch")) { snprintf(chip, sizeof chip, "Handing over"); chipc = C_ACC; }
    else if (!strcmp(M.result, "cancel")) { snprintf(chip, sizeof chip, "Cancelled"); chipc = C_WARN; }
    else if (!strcmp(M.result, "fail")) { snprintf(chip, sizeof chip, "Stopped"); chipc = C_BAD; }
    topbar(title, chip, chipc);

    int pm = run ? progress_permille() : !strcmp(M.result, "fail") || !strcmp(M.result, "cancel") ? progress_permille() : 1000;
    gfx_round(cv, 24, 100, W - 48, 14, 7, C_LINE, 0);
    if (pm > 0) gfx_round(cv, 24, 100, (W - 48) * pm / 1000 < 14 ? 14 : (W - 48) * pm / 1000, 14, 7,
                          !strcmp(M.result, "fail") ? C_BAD : run ? C_BLUE : C_ACC, 0);

    int y = 128;
    for (int i = 0; i < NSTEP; i++, y += 48) {
        const struct step *s = &M.steps[i];
        int cur = !strcmp(s->st, "run");
        if (cur) gfx_round(cv, 16, y, W - 32, 46, 12, RGB(26, 44, 60), 0);
        int cy = y + 23;
        if (!strcmp(s->st, "done")) { gfx_circle(cv, 46, cy, 13, C_ACC); gfx_text(cv, &F_SMALL, 37, cy + 8, C_ACCD, CHECK); }
        else if (!strcmp(s->st, "fail")) { gfx_circle(cv, 46, cy, 13, C_BAD); gfx_text(cv, &F_SMALL, 37, cy + 8, RGB(40, 10, 10), CROSS); }
        else if (cur) { gfx_circle(cv, 46, cy, 13, C_BLUE); gfx_circle(cv, 46, cy, 5, RGB(255, 255, 255)); }
        else if (!strcmp(s->st, "skip") || !strcmp(s->st, "stop")) { gfx_round(cv, 33, cy - 13, 26, 26, 13, !strcmp(s->st, "stop") ? C_WARN : C_LINE, 2); gfx_fill(cv, 39, cy - 1, 14, 3, !strcmp(s->st, "stop") ? C_WARN : C_DIM); }
        else gfx_round(cv, 33, cy - 13, 26, 26, 13, C_LINE, 2);
        /* right side: start time (boot chooser's local clock) and duration, or what is going on */
        char clk[16];
        clock_of(clk, sizeof clk, s->clk);
        t[0] = 0;
        if (cur && i == 3 && left_now() >= 0) snprintf(t, sizeof t, "%s%s%d s left", clk, clk[0] ? "  " : "", left_now());
        else if (cur) snprintf(t, sizeof t, "%s%s%ld s" ELL, clk, clk[0] ? "  " : "", s->t0 > 0 && now_s >= s->t0 ? now_s - s->t0 : 0L);
        else if (!strcmp(s->st, "done")) snprintf(t, sizeof t, "%s%s%d s " CHECK, clk, clk[0] ? "  " : "", s->dur);
        else if (!strcmp(s->st, "fail")) snprintf(t, sizeof t, "%s%sfailed " CROSS, clk, clk[0] ? "  " : "");
        else if (!strcmp(s->st, "stop")) snprintf(t, sizeof t, "%s%sstopped", clk, clk[0] ? "  " : "");
        else if (!strcmp(s->st, "skip")) snprintf(t, sizeof t, "skipped");
        int tw = t[0] ? gfx_text_width(&F_SMALL, t) : 0;
        if (t[0]) gfx_text(cv, &F_SMALL, W - 36 - tw, y + 32, cur ? C_BLUE : !strcmp(s->st, "fail") ? C_BAD : !strcmp(s->st, "stop") ? C_WARN : C_SUB, t);
        const char *name = STEP_NAME[i];
        if (i == 7 && (!strcmp(M.flow, "rehearsal") || (!run && !M.armed))) name = "Stop before the handover";
        gfx_text_fit(cv, cur ? &F_BODYB : &F_BODY, 74, y + 33, W - 36 - tw - 14 - 74, !strcmp(s->st, "pend") ? C_DIM : C_TEXT, name);

    }

    /* result or recent log */
    int by = 520;
    if (!run && M.result[0]) {
        uint32_t col = !strcmp(M.result, "fail") ? C_BAD : !strcmp(M.result, "cancel") ? C_WARN : C_ACC;
        gfx_round(cv, 24, by, W - 48, 84, 14, C_CARD, 0);
        gfx_fill(cv, 24, by, 6, 84, col);
        const char *l1 = M.why[0] ? M.why : !strcmp(M.result, "ok") ? "Rehearsal finished: every step passed."
                       : !strcmp(M.result, "launch") ? "Handing over to Linux. BB10 is shutting down."
                       : !strcmp(M.result, "cancel") ? "The switch was cancelled." : "Android did not start.";
        const char *l2 = M.todo[0] ? M.todo : !strcmp(M.result, "launch") ? "Android starts in about 2-3 minutes." : "BB10 stays on.";
        gfx_text_fit(cv, &F_BODYB, 44, by + 34, W - 92, C_TEXT, l1);
        gfx_text_fit(cv, &F_SMALL, 44, by + 68, W - 92, C_SUB, l2);
    } else {
        gfx_round(cv, 24, by, W - 48, 84, 14, RGB(22, 27, 32), 0);
        /* last three log lines ("a | b | c | d") */
        const char *p[8];
        int n = 0;
        char buf[600];
        snprintf(buf, sizeof buf, "%s", M.log);
        char *s = buf;
        while (s && *s && n < 8) {
            p[n++] = s;
            char *e = strstr(s, " | ");
            if (e) { *e = 0; s = e + 3; } else s = NULL;
        }
        int first = n > 3 ? n - 3 : 0;
        for (int i = first, ly = by + 26; i < n; i++, ly += 26)
            gfx_text_fit(cv, &F_SMALL, 40, ly, W - 80, i == n - 1 ? C_SUB : C_DIM, p[i]);
        if (n == 0) gfx_text(cv, &F_SMALL, 40, by + 50, C_DIM, run ? "Waiting for the first step" ELL : "No switch has run yet.");
    }
    if (run) {
        button(ID_CANCEL, 24, 620, 324, 84, B_DANGER, "Cancel");
        button(ID_BACK, 372, 620, 324, 84, B_NORMAL, "Back");
    } else {
        button(ID_DONE, 24, 620, W - 48, 84, B_NORMAL, "Done");
    }
}

static void seg(int id, int x, int y, int w, int on, const char *label)
{
    button(id, x, y, w, 56, on ? B_SEG_ON : B_SEG_OFF, label);
}

static const char *pend_or(const char *key, const char *cur)
{
    return pend_key[0] && !strcmp(pend_key, key) ? pend_val : cur;
}

static void scr_settings(void)
{
    char v[16], lab[64];
    topbar("Settings", NULL, 0);
    int y = 96, rh = 86;
    const char *def = pend_or("default", M.def);
    gfx_text(cv, &F_BODY, 28, y + 52, C_TEXT, "Default system");
    seg(ID_DEF_A, 388, y + 15, 150, !strcmp(def, "android"), "Android");
    seg(ID_DEF_B, 546, y + 15, 150, strcmp(def, "android") != 0, "BB10");
    y += rh;
    snprintf(v, sizeof v, "%d", M.autos);
    gfx_text(cv, &F_BODY, 28, y + 40, C_TEXT, "Start automatically");
    gfx_text(cv, &F_SMALL, 28, y + 70, C_SUB, "Count down at boot, then start the default");
    toggle(ID_AUTO, 592, y + 15, !strcmp(pend_or("auto", v), "1"), "Start automatically");
    y += rh;
    snprintf(v, sizeof v, "%d", M.countdown);
    const char *cd = pend_or("countdown", v);
    gfx_text(cv, &F_BODY, 28, y + 52, C_TEXT, "Countdown");
    seg(ID_CD5, 370, y + 15, 100, !strcmp(cd, "5"), "5 s");
    seg(ID_CD10, 483, y + 15, 100, !strcmp(cd, "10"), "10 s");
    seg(ID_CD20, 596, y + 15, 100, !strcmp(cd, "20"), "20 s");
    y += rh;
    const char *sk = pend_or("skip_key", M.skip);
    gfx_text(cv, &F_BODY, 28, y + 40, C_TEXT, "Skip key");
    gfx_text(cv, &F_SMALL, 28, y + 70, C_SUB, "Volume key to hold for BB10");
    seg(ID_SK_M, 370, y + 15, 100, !strcmp(sk, "bid_minus") || !sk[0], "Down");
    seg(ID_SK_P, 483, y + 15, 100, !strcmp(sk, "bid_plus"), "Up");
    seg(ID_SK_N, 596, y + 15, 100, !strcmp(sk, "none"), "None");
    y += rh;
    snprintf(v, sizeof v, "%d", M.bootdlg);
    gfx_text(cv, &F_BODY, 28, y + 40, C_TEXT, "Chooser at boot");
    gfx_text(cv, &F_SMALL, 28, y + 70, C_SUB, "Off: BB10 always starts; switch from this app");
    toggle(ID_BOOTDLG, 592, y + 15, !strcmp(pend_or("boot_dialog", v), "1"), "Chooser at boot");
    y += rh;
    snprintf(lab, sizeof lab, "Unconfirmed attempts: %d of %d", M.fails, M.maxf);
    gfx_text(cv, &F_BODY, 28, y + 40, C_TEXT, lab);
    gfx_text(cv, &F_SMALL, 28, y + 70, C_SUB, "Auto start pauses when this reaches the limit");
    button(ID_RESET, 556, y + 15, 140, 56, M.fails > 0 ? B_NORMAL : B_DISABLED, "Reset");
    button(ID_BACK, 24, H - 92, W - 48, 76, B_NORMAL, "Back");
}

static void scr_details(void)
{
    char rows[13][2][160];
    int n = 0;
#define ROW(k, ...) do { snprintf(rows[n][0], 160, "%s", k); snprintf(rows[n][1], 160, __VA_ARGS__); n++; } while (0)
    topbar("Details", NULL, 0);
    ROW("Chooser at boot", "%s", M.bootdlg ? "shown" : "not shown");
    ROW("Default system", "%s", !strcmp(M.def, "android") ? "Android" : "BB10");
    if (M.autos) ROW("Start automatically", "on, %d s", M.countdown); else ROW("Start automatically", "off");
    ROW("Skip key", "%s", skip_name(M.skip));
    ROW("Mode", "%s", M.armed ? "armed (real switch)" : "rehearsal (armed=0)");
    ROW("Unconfirmed attempts", "%d of %d", M.fails, M.maxf);
    ROW("SD card", "%s", !strcmp(M.card, "ok") ? "OK" : "not found");
    ROW("Kernel bundle", "%s", M.bundle[0] ? M.bundle : "-");
    ROW("Tools", "%s", M.tools[0] ? M.tools : "-");
    ROW("Handoff folder", "%s", !strcmp(M.folder, "ok") ? "OK" : "needs chmod +t /var/rootdata");
    if (M.batt >= 0) ROW("Lock " DOT " battery", "%s " DOT " %d%%", M.lock[0] ? M.lock : "-", M.batt);
    else ROW("Lock " DOT " battery", "%s " DOT " -", M.lock[0] ? M.lock : "-");
#undef ROW
    int y = 96;
    for (int i = 0; i < n; i++, y += 40) {
        gfx_text(cv, &F_SMALL, 28, y + 30, C_SUB, rows[i][0]);
        gfx_text_fit(cv, &F_SMALL, 330, y + 30, W - 358, C_TEXT, rows[i][1]);
    }
    gfx_fill(cv, 28, y + 8, W - 56, 1, C_LINE);
    char last[240];
    snprintf(last, sizeof last, "Last: %s", M.last[0] ? M.last : "nothing yet");
    gfx_wrap(cv, &F_SMALL, 28, y + 40, W - 56, 28, C_SUB, last, 2);
    button(ID_REFRESH, 24, H - 92, 324, 76, B_NORMAL, "Refresh");
    button(ID_BACK, 372, H - 92, 324, 76, B_NORMAL, "Back");
}

static void scr_how(void)
{
    topbar("How it works", NULL, 0);
    static const char *items[] = {
        "BB10 keeps running while the boot chooser checks its tools and the Android kernel bundle.",
        "It waits for a safe moment right after BB10 feeds the TrustZone watchdog, so Linux gets a full 8-minute window. This wait is why a switch takes up to 8 minutes.",
        "It pauses the hardware watchdog and hands the phone to Linux. BB10 shuts down; Android starts from the SD card in 2-3 minutes.",
        "To return to BB10, restart the phone. At boot the boot chooser asks, counts down or stays on BB10 (see Settings).",
        "Cancel any time before the handover: tap Cancel or hold the skip key for 2 s. Rehearsal mode stops before the handover.",
    };
    int y = 128;
    for (int i = 0; i < 5; i++) {
        char num[4];
        snprintf(num, sizeof num, "%d", i + 1);
        gfx_circle(cv, 44, y - 9, 15, C_CARD);
        gfx_text(cv, &F_SMALL, 37, y - 1, C_ACC, num);
        int lines = gfx_wrap(cv, &F_SMALL, 74, y, W - 102, 29, C_TEXT, items[i], 5);
        y += lines * 29 + 12;
    }
    button(ID_BACK, 24, H - 92, W - 48, 76, B_NORMAL, "Back");
}

static void scr_choose(void)
{
    char head[120], t[200];
    int l = M.ch_left < 0 ? -1 : M.ch_left - (int)((now_ms - ch_left_at_ms) / 1000);
    if (l < 0 && M.ch_left >= 0) l = 0;
    topbar("Boot choice", "Android Switcher", C_SUB);
    gfx_round(cv, 24, 110, W - 48, 260, 18, C_CARD, 0);
    if (!M.ch_auto) snprintf(head, sizeof head, "Start Android?");
    else if (!strcmp(M.ch_def, "android")) snprintf(head, sizeof head, "Starting Android in %d s", l < 0 ? 0 : l);
    else snprintf(head, sizeof head, "Staying on BB10 in %d s", l < 0 ? 0 : l);
    gfx_text_fit(cv, &F_HEAD, 48, 176, W - 96, C_TEXT, head);
    if (!M.ch_auto) snprintf(t, sizeof t, "Android won't start on its own: %s. If you don't choose, BB10 stays on.", M.ch_why[0] ? M.ch_why : "auto start is off");
    else snprintf(t, sizeof t, "%s", !strcmp(M.ch_def, "android") ? "Tap Stay on BB10 to cancel, or hold the skip key." : "Tap Start Android to switch.");
    gfx_wrap(cv, &F_BODY, 48, 226, W - 96, 36, C_SUB, t, 3);
    if (M.ch_auto && M.countdown > 0 && l >= 0) {
        int full = M.countdown > 0 ? M.countdown : 10, pm = 1000 - (l > full ? full : l) * 1000 / full;
        gfx_round(cv, 48, 330, W - 96, 12, 6, C_LINE, 0);
        if (pm > 0) gfx_round(cv, 48, 330, (W - 96) * pm / 1000 < 12 ? 12 : (W - 96) * pm / 1000, 12, 6, C_BLUE, 0);
    }
    button(ID_CH_BB10, 24, 420, W - 48, 100, B_NORMAL, "Stay on BB10");
    button(ID_CH_ANDROID, 24, 540, W - 48, 100, B_PRIMARY, "Start Android");
}

static void overlay_confirm(void)
{
    /* darken what is behind */
    for (int y = 0; y < H; y++) {
        uint32_t *p = cv->px + (long)y * cv->stride;
        for (int x = 0; x < W; x++) {
            uint32_t c = p[x];
            p[x] = (((c >> 16) & 255) * 2 / 5) << 16 | (((c >> 8) & 255) * 2 / 5) << 8 | ((c & 255) * 2 / 5);
        }
    }
    nbtn = 0;   /* only the dialog's buttons are live */
    int x = 40, y = 150, w = W - 80, h = 420;
    char body[300];
    gfx_round(cv, x, y, w, h, 22, RGB(34, 42, 50), 0);
    gfx_round(cv, x, y, w, h, 22, C_LINE, 2);
    gfx_text_fit(cv, &F_TITLE, x + 32, y + 62, w - 64, C_TEXT, M.armed ? "Start Android now?" : "Run a rehearsal?");
    if (M.armed)
        snprintf(body, sizeof body, "BB10 will close and Android starts in about 5-8 minutes (waiting for TrustZone). Save your work. You can cancel until the handover.");
    else
        snprintf(body, sizeof body, "Every step runs up to the handover, then BB10 stays on. Takes about 5-8 minutes. You can cancel any time.");
    int lines = gfx_wrap(cv, &F_BODY, x + 32, y + 116, w - 64, 38, C_SUB, body, 5);
    if (M.batt >= 0) {
        char b[40];
        snprintf(b, sizeof b, "Battery %d%%", M.batt);
        gfx_text(cv, &F_SMALL, x + 32, y + 116 + lines * 38 + 6, C_DIM, b);
    }
    int bw = (w - 64 - 20) / 2;
    button(ID_CONF_NO, x + 32, y + h - 116, bw, 88, B_NORMAL, "Cancel");
    button(ID_CONF_YES, x + 32 + bw + 20, y + h - 116, bw, 88, B_PRIMARY, M.armed ? "Start Android" : "Start rehearsal");
}

void ui_draw(uint32_t *px, int stride)
{
    canvas_t c = {px, W, H, stride};
    cv = &c;
    int old_focus_id = focused_id();
    nbtn = 0;
    gfx_fill(cv, 0, 0, W, H, C_BG);
    switch (screen) {
    case S_CONNECT: scr_connect("Connecting to the boot chooser" ELL, NULL); break;
    case S_NOSERVICE: scr_noservice(); break;
    case S_HOME: scr_home(); break;
    case S_PROGRESS: scr_progress(); break;
    case S_SETTINGS: scr_settings(); break;
    case S_DETAILS: scr_details(); break;
    case S_HOW: scr_how(); break;
    case S_CHOOSE: scr_choose(); break;
    }
    if (confirm_on && screen == S_HOME) overlay_confirm();
    if (banner[0]) draw_banner();
    if (focus_want) {
        for (int i = 0; i < nbtn; i++) if (btns[i].id == focus_want) focus = i;
        focus_want = 0;
    } else if (focus >= 0) {   /* keep the focus on the same button id across redraws */
        int found = -1;
        for (int i = 0; i < nbtn; i++) if (btns[i].id == old_focus_id) found = i;
        focus = found;
        if (found < 0) focus = -1;
    }
    cv = NULL;
}

/* ---------------------------------------------------------------- actions */
static void set_pending(const char *key, const char *val)
{
    char arg[40];
    snprintf(pend_key, sizeof pend_key, "%s", key);
    snprintf(pend_val, sizeof pend_val, "%s", val);
    pend_until = now_ms + 4000;
    snprintf(arg, sizeof arg, "%s=%s", key, val);
    request("set", arg);
    dirty = 1;
}

static void go_screen(int s)
{
    screen = s;
    focus = -1;
    pressed = -1;
    dirty = 1;
    if (s == S_DETAILS || s == S_SETTINGS || s == S_HOME) request("refresh", NULL);
}

static void activate(int id)
{
    switch (id) {
    case ID_START:
        if (!M.ready) { show_banner(M.readywhy[0] ? M.readywhy : "Not ready. See Details."); break; }
        confirm_on = 1; focus = -1; focus_want = ID_CONF_NO; dirty = 1;   /* the safe button has the focus */
        break;
    case ID_CONF_NO: confirm_on = 0; dirty = 1; break;
    case ID_CONF_YES: confirm_on = 0; request("go", NULL); show_banner("Starting" ELL); break;
    case ID_SETTINGS: go_screen(S_SETTINGS); break;
    case ID_DETAILS: go_screen(S_DETAILS); break;
    case ID_HOW: go_screen(S_HOW); break;
    case ID_PROGRESS: go_screen(S_PROGRESS); break;
    case ID_BACK: case ID_DONE: go_screen(M.svc == SVC_OK ? S_HOME : S_NOSERVICE); break;
    case ID_CANCEL: request("cancel", NULL); show_banner("Cancelling" ELL); break;
    case ID_RETRY: request("hello", NULL); screen = S_CONNECT; dirty = 1; break;
    case ID_REFRESH: request("refresh", NULL); show_banner("Refreshing" ELL); break;
    case ID_DEF_A: set_pending("default", "android"); break;
    case ID_DEF_B: set_pending("default", "bbos"); break;
    case ID_AUTO: { char v[16]; snprintf(v, sizeof v, "%d", M.autos); set_pending("auto", !strcmp(pend_or("auto", v), "1") ? "0" : "1"); break; }
    case ID_CD5: set_pending("countdown", "5"); break;
    case ID_CD10: set_pending("countdown", "10"); break;
    case ID_CD20: set_pending("countdown", "20"); break;
    case ID_SK_M: set_pending("skip_key", "bid_minus"); break;
    case ID_SK_P: set_pending("skip_key", "bid_plus"); break;
    case ID_SK_N: set_pending("skip_key", "none"); break;
    case ID_BOOTDLG: { char v[16]; snprintf(v, sizeof v, "%d", M.bootdlg); set_pending("boot_dialog", !strcmp(pend_or("boot_dialog", v), "1") ? "0" : "1"); break; }
    case ID_RESET: if (M.fails > 0) { request("reset", NULL); show_banner("Resetting" ELL); } break;
    case ID_CH_BB10: request("choose", "bbos"); show_banner("Staying on BB10."); break;
    case ID_CH_ANDROID: request("choose", "android"); show_banner("Starting Android" ELL); break;
    }
}

static int hit(int x, int y)
{
    for (int i = nbtn - 1; i >= 0; i--)
        if (x >= btns[i].x && x < btns[i].x + btns[i].w && y >= btns[i].y && y < btns[i].y + btns[i].h)
            return i;
    return -1;
}

void ui_touch(int x, int y, int phase)
{
    int i = hit(x, y);
    if (phase == 0) { pressed = i >= 0 ? btns[i].id : -1; focus = -1; dirty = 1; return; }
    if (phase == 1) { if (pressed >= 0 && (i < 0 || btns[i].id != pressed)) { pressed = -1; dirty = 1; } return; }
    int was = pressed;
    pressed = -1;
    dirty = 1;
    if (was >= 0 && i >= 0 && btns[i].id == was && btns[i].style != B_DISABLED) activate(was);
    else if (was >= 0 && i >= 0 && btns[i].id == was && was == ID_START) activate(was);   /* explains why */
}

static void back(void)
{
    if (confirm_on) { confirm_on = 0; dirty = 1; return; }
    if (screen == S_SETTINGS || screen == S_DETAILS || screen == S_PROGRESS || screen == S_HOW)
        go_screen(M.svc == SVC_OK ? S_HOME : S_NOSERVICE);
}

void ui_key(int key)
{
    dirty = 1;
    switch (key) {
    case UK_UP: case UK_LEFT:
        if (nbtn) focus = focus <= 0 ? nbtn - 1 : focus - 1;
        return;
    case UK_DOWN: case UK_RIGHT:
        if (nbtn) focus = focus < 0 || focus >= nbtn - 1 ? 0 : focus + 1;
        return;
    case UK_SELECT:
        if (focus >= 0 && focus < nbtn) activate(btns[focus].id);
        else if (confirm_on) focus = 0;
        return;
    case UK_BACK: back(); return;
    }
    /* letters: the first letter of the main buttons */
    if (confirm_on) { if (key == 'c' || key == 'n') activate(ID_CONF_NO); else if (key == 's' || key == 'y') activate(ID_CONF_YES); return; }
    switch (screen) {
    case S_HOME:
        if (key == 's') activate(ID_SETTINGS);
        else if (key == 'd') activate(ID_DETAILS);
        else if (key == 'h') activate(ID_HOW);
        else if (key == 'a' || key == 'r') activate(running() ? ID_PROGRESS : ID_START);
        else if (key == 'p' && running()) activate(ID_PROGRESS);
        break;
    case S_PROGRESS:
        if (key == 'c' && running()) activate(ID_CANCEL);
        else if (key == 'b' || key == 'd') activate(running() ? ID_BACK : ID_DONE);
        break;
    case S_CHOOSE:
        if (key == 'b') activate(ID_CH_BB10);
        else if (key == 'a') activate(ID_CH_ANDROID);
        break;
    case S_NOSERVICE:
        if (key == 'r') activate(ID_RETRY);
        break;
    default:
        if (key == 'b') back();
        break;
    }
}

void ui_goto(const char *s)
{
    confirm_on = 0;
    if (!strcmp(s, "home")) screen = S_HOME;
    else if (!strcmp(s, "progress")) screen = S_PROGRESS;
    else if (!strcmp(s, "settings")) screen = S_SETTINGS;
    else if (!strcmp(s, "details")) screen = S_DETAILS;
    else if (!strcmp(s, "how")) screen = S_HOW;
    else if (!strcmp(s, "choose")) screen = S_CHOOSE;
    else if (!strcmp(s, "confirm")) { screen = S_HOME; confirm_on = 1; }
    else if (!strcmp(s, "noservice")) screen = S_NOSERVICE;
    else if (!strcmp(s, "connect")) screen = S_CONNECT;
    dirty = 1;
}

/* ---------------------------------------------------------------- for the host test */
int ui_find(const char *label, int *cx, int *cy, int *enabled)
{
    for (int i = 0; i < nbtn; i++)
        if (btns[i].label && !strcmp(btns[i].label, label)) {
            *cx = btns[i].x + btns[i].w / 2;
            *cy = btns[i].y + btns[i].h / 2;
            if (enabled) *enabled = btns[i].style != B_DISABLED;
            return 1;
        }
    return 0;
}

const char *ui_test_state(void)
{
    static const char *names[] = {"connect", "noservice", "home", "progress", "settings", "details", "how", "choose"};
    static char out[320];
    snprintf(out, sizeof out, "screen=%s confirm=%d focus=%s banner=%s", names[screen], confirm_on,
             focus >= 0 && focus < nbtn && btns[focus].label ? btns[focus].label : "-", banner[0] ? banner : "-");
    return out;
}
