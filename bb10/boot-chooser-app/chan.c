/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Android Switcher app — the channel to the boot chooser. Plain POSIX, so the host test builds it too.
 *
 *   <dir>/status   root:<app gid> 0640  read: the whole object (PPS text, "attr::value" lines)
 *   <dir>/request  root:<app gid> 0620  write: "req::<verb>\nn::<nonce>\narg::<arg>\n" in one write
 *
 * The nonce is "<pid><2-digit sequence>.<epoch>" (digits only; the boot chooser checks the format and drops requests older
 * than its own start or 120 s). The app sends the next request only after the boot chooser acked the previous one
 * (ack::<nonce> in status), so two quick taps cannot merge into one PPS delta. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "chan.h"

int chan_read(const char *dir, char *buf, int size)
{
    char path[256];
    snprintf(path, sizeof path, "%s/status", dir);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    /* A PPS read with a buffer smaller than the object fails instead of returning part of it: read it in one go */
    int n = (int)read(fd, buf, (size_t)size - 1);
    close(fd);
    if (n < 0)
        return -1;
    buf[n] = 0;
    return n;
}

static int seq;

int chan_send(const char *dir, const char *verb, const char *arg, char *nonce, int nlen)
{
    char path[256], msg[256];
    snprintf(path, sizeof path, "%s/request", dir);
    snprintf(nonce, (size_t)nlen, "%d%02d.%ld", (int)(getpid() % 100000000), seq++ % 100, (long)time(NULL));
    int n = snprintf(msg, sizeof msg, "req::%s\nn::%s\narg::%s\n", verb, nonce, arg ? arg : "");
    int fd = open(path, O_WRONLY);
    if (fd < 0)
        return -1;
    int w = (int)write(fd, msg, (size_t)n);
    int e = errno;
    close(fd);
    errno = e;
    return w == n ? 0 : -2;
}

void chan_clear(struct chan_obj *o) { o->n = 0; }

static void put_attr(struct chan_obj *o, const char *k, size_t kl, const char *v, size_t vl)
{
    int i;
    if (kl == 0 || kl >= sizeof o->key[0]) return;
    if (vl >= sizeof o->val[0]) vl = sizeof o->val[0] - 1;
    for (i = 0; i < o->n; i++)
        if (strlen(o->key[i]) == kl && !memcmp(o->key[i], k, kl)) break;
    if (i == o->n) {
        if (o->n >= CHAN_MAX) return;
        memcpy(o->key[i], k, kl);
        o->key[i][kl] = 0;
        o->n++;
    }
    memcpy(o->val[i], v, vl);
    o->val[i][vl] = 0;
}

static void del_attr(struct chan_obj *o, const char *k, size_t kl)
{
    for (int i = 0; i < o->n; i++)
        if (strlen(o->key[i]) == kl && !memcmp(o->key[i], k, kl)) {
            o->n--;
            if (i != o->n) {
                memcpy(o->key[i], o->key[o->n], sizeof o->key[0]);
                memcpy(o->val[i], o->val[o->n], sizeof o->val[0]);
            }
            return;
        }
}

int chan_apply(struct chan_obj *o, const char *t)
{
    int gone = 0;
    while (t && *t) {
        const char *e = strchr(t, '\n');
        size_t len = e ? (size_t)(e - t) : strlen(t);
        const char *l = t;
        if (len && *l == '[') {
            const char *b = memchr(l, ']', len);
            if (b) { len -= (size_t)(b + 1 - l); l = b + 1; }
        }
        if (len >= 2 && l[0] == '-' && l[1] == '@') { chan_clear(o); gone = 1; }
        else if (len >= 1 && l[0] == '-') del_attr(o, l + 1, len - 1);
        else if (len >= 1 && l[0] != '@' && l[0] != '+' && l[0] != '#') {
            const char *c1 = memchr(l, ':', len);
            if (c1) {
                const char *c2 = memchr(c1 + 1, ':', len - (size_t)(c1 + 1 - l));
                if (c2) put_attr(o, l, (size_t)(c1 - l), c2 + 1, len - (size_t)(c2 + 1 - l));
            }
        }
        if (!e) break;
        t = e + 1;
    }
    return gone;
}

int chan_text(const struct chan_obj *o, char *buf, int size)
{
    int n = 0;
    buf[0] = 0;
    for (int i = 0; i < o->n && n < size - 1; i++) {
        int w = snprintf(buf + n, (size_t)(size - n), "%s::%s\n", o->key[i], o->val[i]);
        if (w < 0 || w >= size - n) { buf[n] = 0; break; }
        n += w;
    }
    return n;
}
