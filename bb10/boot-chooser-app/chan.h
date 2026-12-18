/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app — channel to the boot chooser (see chan.c) */
#ifndef CHAN_H
#define CHAN_H
/* bytes read (buf NUL-terminated) or -1 */
int chan_read(const char *dir, char *buf, int size);
/* 0 = sent, -1 = cannot open (errno), -2 = short write; nonce gets the request's nonce */
int chan_send(const char *dir, const char *verb, const char *arg, char *nonce, int nlen);

/* The status object as the app knows it: merged from full reads and ?delta reads */
#define CHAN_MAX 64
struct chan_obj {
    int n;
    char key[CHAN_MAX][24];
    char val[CHAN_MAX][640];
};
void chan_clear(struct chan_obj *o);
/* Applies PPS text (a full object or a delta): "name:enc:value" sets, "-name" deletes, "@obj" is skipped,
 * "-@obj" (object deleted) clears and returns 1. "[flags]" prefixes are skipped. Returns 0 otherwise. */
int chan_apply(struct chan_obj *o, const char *text);
/* "name::value" lines, NUL-terminated; returns the length */
int chan_text(const struct chan_obj *o, char *buf, int size);
#endif
