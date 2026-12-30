/* SPDX-License-Identifier: MIT
 * malum_ahead.h - presents that the renderer answers before their frame is done, so that WindowServer prepares the next one
 * meanwhile. The monitor shows such a frame once it is finished (windfall_ahead.h). At most one frame waits: the next one's
 * present is answered when this one is done. A frame may take several presents: Core Animation ends its command buffer in the
 * middle of a frame when a window's round corners need what is below them. Two threads: the reader sees the requests as they come, the renderer carries them out.
 * Included by malum_gpud.c and test_ahead.c, which have ahead_answer(). */
#pragma once
#include <pthread.h>
#include <string.h>
#include "windfall_ahead.h"

#define AHEAD_PARTS 4 /* presents of one frame that may wait */
struct ahead_present { struct mg_present p; uint32_t seq; };

static struct {
    pthread_mutex_t mu;
    struct wf_ahead *file;
    int leave;                   /* `file` is to go: no new promises with it */
    int ok;                      /* the last present went the usual way, so what the next one's answer says is known */
    uint32_t w, h;               /* its size */
    int buffer_of[2], last;      /* the buffer (from 0) of each of WindowServer's two framebuffers, and which came last */
    int was;                     /* the buffer that the last frame's framebuffer had before */
    int borrowed;                /* the frame being read draws from memory that its owner writes to after the answer */
    int waiting;                 /* presents of one frame that were answered and aren't done */
    int fb, bad;                 /* that frame's framebuffer; one of its presents has failed */
    uint32_t promised;           /* the buffer (from 1) that the answers named */
    struct ahead_present queued; /* came while one waited; seq 0: none */
    struct mg_reply before;      /* the results of the last frame that was answered early, for the next answer */
    unsigned long long n, failed;
} ahead = {.mu = PTHREAD_MUTEX_INITIALIZER, .buffer_of = {-1, -1}, .last = -1};

static void ahead_answer(uint32_t seq, const struct mg_reply *r); /* sends it */

/* The buffer for framebuffer fb's next frame: neither the other's nor its own last one, which the monitor may show */
static int ahead_buffer(const int of[2], int fb, int last)
{
    if (of[fb] >= 0 && fb == last) return of[fb]; /* more of the same frame */
    int s = 0;
    while (s == of[0] || s == of[1]) s++;
    return s;
}

/* with the lock: a frame for framebuffer fb begins, so the last one is whole. Before WindowServer can swap in the new one: while
 * that isn't finished, the monitor turns to the newest whole one */
static void ahead_begins(int fb)
{
    const uint32_t before = fb != ahead.last && ahead.last >= 0 ? (uint32_t)ahead.buffer_of[ahead.last] + 1 : 0;
    if (before && ahead.file && !ahead.file->unfinished[before]) wf_ahead_whole(ahead.file, before);
}

/* renderer: framebuffer fb's next frame goes into this buffer (from 0) */
static int ahead_take(int fb)
{
    pthread_mutex_lock(&ahead.mu);
    ahead_begins(fb);
    const int b = ahead_buffer(ahead.buffer_of, fb, ahead.last);
    if (ahead.buffer_of[fb] != b) ahead.was = ahead.buffer_of[fb];
    ahead.buffer_of[fb] = b, ahead.last = fb;
    pthread_mutex_unlock(&ahead.mu);
    return b;
}

/* with the lock */
static int ahead_try(const struct ahead_present *q)
{
    const struct mg_present *m = &q->p;
    const int fb = (int)m->slot - 1;
    if (!ahead.ok || !ahead.file || ahead.leave || !ahead.file->server || ahead.borrowed || m->dw || fb < 0 || fb > 1 ||
        !m->surface || m->w != ahead.w || m->h != ahead.h || ahead.buffer_of[fb] < 0)
        return 0;
    if (ahead.waiting ? fb != ahead.fb || ahead.waiting == AHEAD_PARTS : fb == ahead.last) return 0;
    struct mg_reply r = ahead.before; /* what a frame that nobody waited for had to say */
    memset(&ahead.before, 0, sizeof ahead.before);
    r.status = 0, r.x = r.y = r.w = r.h = 0;
    if (!ahead.waiting++) {
        ahead_begins(fb);
        ahead.fb = fb, ahead.bad = 0, ahead.promised = (uint32_t)ahead_buffer(ahead.buffer_of, fb, ahead.last) + 1;
    }
    r.slot = ahead.promised;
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
    if (f) { /* what it says of frames may be old */
        for (uint32_t i = 0; i <= WF_AHEAD_BUFFERS; i++) __atomic_store_n(&f->unfinished[i], 0u, __ATOMIC_SEQ_CST);
        wf_ahead_whole(f, 0);
    }
    ahead.file = f, ahead.leave = 0;
    pthread_mutex_unlock(&ahead.mu);
}
/* renderer: whether more of the frame has been answered, so that this present's picture is not the one to show */
static int ahead_more(void)
{
    pthread_mutex_lock(&ahead.mu);
    const int more = ahead.waiting > 1;
    pthread_mutex_unlock(&ahead.mu);
    return more;
}
/* renderer: this present's picture is in its buffer (from 1). The monitor may show it, if it is the whole frame */
static void ahead_done(uint32_t buffer)
{
    pthread_mutex_lock(&ahead.mu); /* the frame's next present may just come */
    if (ahead.file && ahead.waiting < 2 && !(ahead.waiting && ahead.bad)) wf_ahead_done(ahead.file, buffer);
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
        ahead.failed += !usual, ahead.bad |= !usual;
        /* Never shown, so the monitor may stay on an older one for longer. The next frame gets this buffer, not that one */
        if (early == 1 && ahead.bad && ahead.file && ahead.file->unfinished[ahead.promised]) ahead.buffer_of[ahead.fb] = ahead.was, ahead.last = -1;
        usual = !ahead.bad;
    }
    ahead.waiting -= early > 0;
    ahead.ok = usual; /* after a failure the next one waits, and its answer says what is wrong */
    ahead.w = m->w, ahead.h = m->h;
    if (ahead.queued.seq && !ahead.waiting) {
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
