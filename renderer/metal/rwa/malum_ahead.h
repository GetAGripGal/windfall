/* SPDX-License-Identifier: MIT
 * malum_ahead.h - presents that the renderer answers before their frame is done, so that WindowServer prepares the next one
 * meanwhile. The monitor shows such a frame once it is finished (windfall_ahead.h). At most one waits: the next present is
 * answered when this one is done. Two threads: the reader sees the requests as they come, the renderer carries them out.
 * Included by malum_gpud.c and test_ahead.c, which have ahead_answer(). */
#pragma once
#include <pthread.h>
#include <string.h>
#include "windfall_ahead.h"

struct ahead_present { struct mg_present p; uint32_t seq; };

static struct {
    pthread_mutex_t mu;
    struct wf_ahead *file;
    int leave;                   /* `file` is to go: no new promises with it */
    int ok;                      /* the last present went the usual way, so what the next one's answer says is known */
    uint32_t w, h;               /* its size */
    int buffer_of[2], last;      /* the buffer (from 0) of each of WindowServer's two framebuffers, and which came last */
    int took, was;               /* the framebuffer of the present being carried out (or -1), and its buffer before that */
    int borrowed;                /* the frame being read draws from memory that its owner writes to after the answer */
    int waiting;                 /* a present was answered and isn't done */
    uint32_t promised;           /* the buffer (from 1) that its answer named */
    struct ahead_present queued; /* came while one waited; seq 0: none */
    struct mg_reply before;      /* the results of the last frame that was answered early, for the next answer */
    unsigned long long n, failed;
} ahead = {.mu = PTHREAD_MUTEX_INITIALIZER, .buffer_of = {-1, -1}, .last = -1, .took = -1};

static void ahead_answer(uint32_t seq, const struct mg_reply *r); /* sends it */

/* The buffer for framebuffer fb's next frame: neither the other's nor its own last one, which the monitor may show */
static int ahead_buffer(const int of[2], int fb, int last)
{
    if (of[fb] >= 0 && fb == last) return of[fb]; /* more of the same frame */
    int s = 0;
    while (s == of[0] || s == of[1]) s++;
    return s;
}

/* renderer: framebuffer fb's next frame goes into this buffer (from 0) */
static int ahead_take(int fb)
{
    pthread_mutex_lock(&ahead.mu);
    const int b = ahead_buffer(ahead.buffer_of, fb, ahead.last);
    ahead.took = fb, ahead.was = ahead.buffer_of[fb];
    ahead.buffer_of[fb] = b, ahead.last = fb;
    pthread_mutex_unlock(&ahead.mu);
    return b;
}

/* with the lock */
static int ahead_try(const struct ahead_present *q)
{
    const struct mg_present *m = &q->p;
    const int fb = (int)m->slot - 1;
    if (!ahead.ok || !ahead.file || ahead.leave || !ahead.file->server || ahead.borrowed || ahead.waiting || m->dw || fb < 0 || fb > 1 ||
        !m->surface || m->w != ahead.w || m->h != ahead.h || fb == ahead.last || ahead.buffer_of[fb] < 0)
        return 0;
    struct mg_reply r = ahead.before; /* what a frame that nobody waited for had to say */
    memset(&ahead.before, 0, sizeof ahead.before);
    r.status = 0, r.x = r.y = r.w = r.h = 0;
    ahead.waiting = 1;
    ahead.promised = r.slot = (uint32_t)ahead_buffer(ahead.buffer_of, fb, ahead.last) + 1;
    ahead.n++;
    wf_ahead_begin(ahead.file, ahead.promised); /* before WindowServer can swap it in */
    ahead_answer(q->seq, &r);
    return 1;
}

/* reader: a request begins */
static void ahead_sees(uint32_t type)
{
    if (type != MG_FRAME) return; /* an app's own memory. All else comes with the request */
    pthread_mutex_lock(&ahead.mu);
    ahead.borrowed = 1;
    pthread_mutex_unlock(&ahead.mu);
}
/* reader: a present has come whole */
static void ahead_comes(const struct mg_present *m, uint32_t seq)
{
    const struct ahead_present q = {*m, seq};
    pthread_mutex_lock(&ahead.mu);
    if (!ahead_try(&q) && ahead.waiting && !ahead.borrowed) ahead.queued = q;
    if (!m->dw) ahead.borrowed = 0; /* a copy for the CPU doesn't end the frame */
    pthread_mutex_unlock(&ahead.mu);
}
/* renderer: whether the present it carries out has its answer, and in which buffer (from 1) the frame must be */
static uint32_t ahead_promised(void)
{
    pthread_mutex_lock(&ahead.mu);
    const uint32_t b = ahead.waiting ? ahead.promised : 0;
    pthread_mutex_unlock(&ahead.mu);
    return b;
}
/* renderer: stop using the file; 1 once no promised frame needs it. ahead_use() then takes another one, or NULL */
static int ahead_leave(void)
{
    pthread_mutex_lock(&ahead.mu);
    ahead.leave = 1;
    const int free = !ahead.waiting;
    pthread_mutex_unlock(&ahead.mu);
    return free;
}
static void ahead_use(struct wf_ahead *f)
{
    pthread_mutex_lock(&ahead.mu);
    ahead.file = f, ahead.leave = 0;
    pthread_mutex_unlock(&ahead.mu);
}
/* renderer: a present for a screen is done, `r` says how. usual: it is in its buffer and nowhere else.
 * 1 when `r` has still to be sent */
static int ahead_settle(const struct mg_present *m, const struct mg_reply *r, int usual)
{
    pthread_mutex_lock(&ahead.mu);
    const int early = ahead.waiting;
    if (early) {
        ahead.before.draws += r->draws, ahead.before.drawn += r->drawn, ahead.before.refused += r->refused;
        ahead.failed += !usual;
        /* Never shown, so the monitor may stay on an older one for longer. The next frame gets this buffer, not that one */
        if (!usual && ahead.took >= 0 && ahead.file && ahead.file->unfinished[ahead.promised]) ahead.buffer_of[ahead.took] = ahead.was, ahead.last = -1;
    }
    ahead.took = -1;
    ahead.waiting = 0;
    ahead.ok = usual; /* after a failure the next one waits, and its answer says what is wrong */
    ahead.w = m->w, ahead.h = m->h;
    if (ahead.queued.seq) {
        const struct ahead_present q = ahead.queued;
        ahead.queued.seq = 0;
        ahead_try(&q);
    }
    pthread_mutex_unlock(&ahead.mu);
    return !early;
}
/* a new client: nothing it sent is waiting */
static void ahead_forget(void)
{
    pthread_mutex_lock(&ahead.mu);
    ahead.ok = ahead.waiting = ahead.borrowed = 0;
    ahead.queued.seq = 0;
    memset(&ahead.before, 0, sizeof ahead.before);
    pthread_mutex_unlock(&ahead.mu);
}
