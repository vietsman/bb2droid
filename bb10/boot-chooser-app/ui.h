/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app — screens, layout and input. Platform independent: main.c (QNX) and hosttest/uitest.c (host)
 * feed it the text of the boot chooser's status object, the time and input, and take its requests. */
#ifndef UI_H
#define UI_H
#include <stdint.h>

enum ui_key { UK_UP = 1, UK_DOWN, UK_LEFT, UK_RIGHT, UK_SELECT, UK_BACK };
enum ui_svc { SVC_NONE = 0, SVC_WAIT, SVC_OK, SVC_DOWN, SVC_NOREPLY };

void ui_init(int w, int h);
/* Status object text (PPS "attr::value" lines; the last line of an attribute wins). svc: see enum ui_svc */
void ui_status(const char *text, int svc);
/* Wall clock (seconds since the epoch, as date -t on the device) and a monotonic millisecond clock */
void ui_time(long now_s, long now_ms);
/* Draws the current screen into px (w x h, stride in pixels) */
void ui_draw(uint32_t *px, int stride);
/* Touch: phase 0 = down, 1 = move, 2 = up */
void ui_touch(int x, int y, int phase);
/* Keys (enum ui_key) and letters ('a'..'z') */
void ui_key(int key);
/* 1 = the screen changed and should be drawn again */
int ui_dirty(void);
/* Next request for the boot chooser: verb (hello go cancel set reset refresh choose) and arg; 0 = none */
int ui_take_request(char *verb, int vlen, char *arg, int alen);
/* For the host test: jump to a screen by name (home progress settings details how confirm choose noservice connect),
 * find a button of the last drawn screen by its label (centre, enabled), and a one-line summary of the UI state */
void ui_goto(const char *screen);
int ui_find(const char *label, int *cx, int *cy, int *enabled);
const char *ui_test_state(void);

#endif
