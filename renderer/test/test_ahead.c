/*
 * SPDX-License-Identifier: MIT
 * Presents answered before their frame is done (metal/rwa/malum_ahead.h, include/windfall_ahead.h), with real threads:
 * WindowServer, the request reader, the renderer and the monitor. What must hold: every present gets one answer, WindowServer is
 * never more than one frame ahead, the monitor never shows a buffer that is being written, and results of early frames arrive.
 *   cc -O2 -Wall -Wextra -Irenderer/metal -Iinclude renderer/test/test_ahead.c -o /tmp/ahead -lpthread && /tmp/ahead
 */
#define TARGET_ALTRA 1
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "malum_gpu_proto.h"
#include "rwa/malum_ahead.h"

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(__atomic_fetch_add(&fails, 1, __ATOMIC_SEQ_CST) < 20 && printf("line %d: %s\n", __LINE__, #c)))
static void us(unsigned n) { nanosleep(&(struct timespec){0, n * 1000l}, NULL); }

/* one place for one message, both ways */
struct box { pthread_mutex_t mu; pthread_cond_t cv; int full; };
static struct box answers = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0};
static struct mg_reply answer;
static uint32_t answerSeq;
static void ahead_answer(uint32_t seq, const struct mg_reply *r) {
    pthread_mutex_lock(&answers.mu);
    CHECK(!answers.full);
    answers.full = 1, answer = *r, answerSeq = seq;
    pthread_cond_broadcast(&answers.cv);
    pthread_mutex_unlock(&answers.mu);
}
static struct mg_reply wait_answer(uint32_t seq) {
    pthread_mutex_lock(&answers.mu);
    while (!answers.full) pthread_cond_wait(&answers.cv, &answers.mu);
    CHECK(answerSeq == seq);
    answers.full = 0;
    const struct mg_reply r = answer;
    pthread_mutex_unlock(&answers.mu);
    return r;
}

static struct wf_ahead file = {.magic = WF_AHEAD_MAGIC, .version = WF_AHEAD_VERSION, .server = 1};

/* --- step by step ------------------------------------------------------------------------------------------------- */
static struct mg_present frame(uint32_t slot) { return (struct mg_present){.id = 1, .w = 100, .h = 50, .slot = slot, .surface = 6 + slot}; }
static const struct mg_reply good = {.draws = 5, .drawn = 4, .refused = 1};
static int answered(uint32_t seq) {
    const int is = answers.full && answerSeq == seq;
    answers.full = 0;
    return is;
}
/* the renderer's part of a present */
static int draw(uint32_t slot, int usual, uint32_t *buffer) {
    const struct mg_present p = frame(slot);
    const uint32_t promised = ahead_promised();
    const int b = ahead_take((int)slot - 1);
    CHECK(!promised || promised == (uint32_t)b + 1);
    *buffer = (uint32_t)b + 1;
    wf_ahead_begin(&file, *buffer);
    if (usual) wf_ahead_done(&file, *buffer);
    return ahead_settle(&p, &good, usual);
}
static void steps(void) {
    uint32_t b, seq = 0;
    struct mg_present p = frame(1), q = frame(2);
    const struct mg_present copy = {.id = 1, .w = 100, .h = 50, .dw = 1, .dh = 1};
    ahead_comes(&p, ++seq), CHECK(!answered(seq) && draw(1, 1, &b) && b == 1); /* no file yet */
    ahead.file = &file;
    ahead_comes(&q, ++seq), CHECK(!answered(seq) && draw(2, 1, &b) && b == 2); /* nothing known of this framebuffer yet */
    ahead_comes(&p, ++seq), CHECK(answered(seq) && answer.slot == 3 && !answer.status && !answer.draws && !answer.w);
    CHECK(file.unfinished[3] && !file.unfinished[1]);
    ahead_comes(&q, ++seq), CHECK(!answered(seq)); /* one frame ahead, not two */
    CHECK(!draw(1, 1, &b) && b == 3);
    CHECK(answered(seq) && answer.slot == 1 && answer.draws == 5 && answer.drawn == 4 && answer.refused == 1); /* the first one's results */
    CHECK(!file.unfinished[3] && file.unfinished[1]);
    CHECK(!draw(2, 1, &b) && b == 1);
    ahead_comes(&q, ++seq), CHECK(!answered(seq) && draw(2, 1, &b) && b == 1); /* more of the same frame */
    ahead_comes(&copy, ++seq), CHECK(!answered(seq)); /* a copy for the CPU */
    ahead_comes(&p, ++seq), CHECK(answered(seq) && answer.slot == 2);
    ahead_comes(&copy, ++seq), CHECK(!answered(seq));
    CHECK(!draw(1, 0, &b) && b == 2 && !answered(seq) && file.unfinished[2] && ahead.failed == 1); /* a failure: never shown */
    ahead_comes(&q, ++seq), CHECK(!answered(seq) && draw(2, 1, &b) && b == 2); /* its buffer is free, and the next one waits for its own result */
    ahead_comes(&p, ++seq), CHECK(answered(seq) && answer.draws == 5 && !draw(1, 1, &b));
    ahead_sees(MG_DRAW), ahead_sees(MG_FRAME), ahead_sees(MG_DRAW); /* an app's frame, still in the app's memory */
    ahead_comes(&copy, ++seq);
    ahead_comes(&q, ++seq), CHECK(!answered(seq) && draw(2, 1, &b));
    ahead_comes(&p, ++seq), CHECK(answered(seq));
    ahead_sees(MG_FRAME);
    ahead_comes(&q, ++seq), CHECK(!answered(seq) && !draw(1, 1, &b) && !answered(seq) && draw(2, 1, &b)); /* also behind another */
    p.w = 200, ahead_comes(&p, ++seq), CHECK(!answered(seq) && draw(1, 1, &b)); /* another size */
    q.surface = 0, ahead_comes(&q, ++seq), CHECK(!answered(seq) && draw(2, 1, &b));
    p = frame(1), file.server = 0, ahead_comes(&p, ++seq), CHECK(!answered(seq) && draw(1, 1, &b)); /* no monitor */
    file.server = 1, q = frame(2), ahead_comes(&q, ++seq), CHECK(answered(seq));
    CHECK(!ahead_leave()); /* another monitor: the promised frame first */
    ahead_comes(&p, ++seq), CHECK(!answered(seq) && !draw(2, 1, &b) && !answered(seq));
    CHECK(ahead_leave()), ahead_use(&file);
    CHECK(draw(1, 1, &b)), ahead_comes(&q, ++seq), CHECK(answered(seq));
    ahead_forget(); /* the client has gone */
    CHECK(!ahead_promised());
    ahead_comes(&p, ++seq), CHECK(!answered(seq) && draw(1, 1, &b));
}

/* --- threads ------------------------------------------------------------------------------------------------------ */
enum { FRAMES = 6000, WF_FAIL = 97, WF_BORROW = 13 };
static struct { struct mg_present p; uint32_t seq; int borrow; } ring[8]; /* requests: reader to renderer */
static unsigned head, tail;
static struct box reqs = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0};
static uint32_t content[4], swapped, stop; /* a buffer's frame number, 0 while it is being written; the swapped-in buffer */
static unsigned shows, sentRefused, gotRefused, firstDone, early;

static void *window_server(void *a) {
    (void)a;
    unsigned r = 1;
    for (uint32_t n = 1; n <= FRAMES; n++) {
        us(rand_r(&r) % 60);
        const struct mg_present p = frame(1 + n % 2);
        const int borrow = n % WF_BORROW == 0;
        /* as the reader thread: it sees the request before the renderer can */
        if (borrow) ahead_sees(MG_FRAME);
        ahead_comes(&p, n);
        pthread_mutex_lock(&reqs.mu);
        ring[head % 8].p = p, ring[head % 8].seq = n, ring[head % 8].borrow = borrow, head++;
        CHECK(head - tail <= 2);
        pthread_cond_broadcast(&reqs.cv);
        pthread_mutex_unlock(&reqs.mu);
        const struct mg_reply r2 = wait_answer(n);
        gotRefused += r2.refused;
        const uint32_t done = __atomic_load_n(&firstDone, __ATOMIC_SEQ_CST);
        CHECK(done + 1 >= n); /* one ahead at most */
        early += done < n;
        CHECK(!borrow || done >= n);
        if (r2.slot) __atomic_store_n(&swapped, r2.slot, __ATOMIC_SEQ_CST);
    }
    return NULL;
}
static void *renderer(void *a) {
    (void)a;
    unsigned r = 2;
    for (uint32_t n = 1; n <= FRAMES; n++) {
        pthread_mutex_lock(&reqs.mu);
        while (head == tail) pthread_cond_wait(&reqs.cv, &reqs.mu);
        const struct mg_present p = ring[tail % 8].p;
        const uint32_t seq = ring[tail % 8].seq;
        tail++;
        pthread_mutex_unlock(&reqs.mu);
        if ((n % 500 < 9 || ahead.leave) && ahead_leave()) ahead_use(&file); /* as if it were another monitor's */
        us(rand_r(&r) % 90); /* draws */
        const uint32_t promised = ahead_promised();
        const int b = ahead_take((int)p.slot - 1), ok = n % WF_FAIL != 0;
        CHECK(!promised || promised == (uint32_t)b + 1);
        wf_ahead_begin(&file, (uint32_t)b + 1);
        for (int i = 0; wf_ahead_busy(&file, (uint32_t)b + 1); i++) CHECK(i < 20000), us(5);
        __atomic_store_n(&content[b + 1], 0u, __ATOMIC_SEQ_CST);
        us(rand_r(&r) % 30); /* the copy */
        struct mg_reply rep = {.draws = 1, .refused = n % 7 == 0};
        sentRefused += rep.refused;
        if (ok) {
            __atomic_store_n(&content[b + 1], n, __ATOMIC_SEQ_CST);
            wf_ahead_done(&file, (uint32_t)b + 1);
            rep.slot = (uint32_t)b + 1;
        } else {
            rep.status = 6;
        }
        __atomic_store_n(&firstDone, n, __ATOMIC_SEQ_CST);
        if (ahead_settle(&p, &rep, ok)) ahead_answer(seq, &rep);
    }
    return NULL;
}
static void *monitor(void *a) {
    (void)a;
    unsigned r = 3;
    uint32_t shown = 0, before = 0, newest = 0;
    while (!__atomic_load_n(&stop, __ATOMIC_SEQ_CST)) {
        if (rand_r(&r) % 3 == 0) before = 0; /* the next picture has begun */
        const uint32_t reads = 1u << shown | 1u << before, next = __atomic_load_n(&swapped, __ATOMIC_SEQ_CST);
        const uint32_t to = wf_ahead_next(&file, reads, shown, next); /* as Screen::tick() */
        if (to) before = shown, shown = to, shows++;
        if (shown) { /* whole, and stays so while it is on the monitor */
            const uint32_t was = __atomic_load_n(&content[shown], __ATOMIC_SEQ_CST);
            CHECK(was);
            CHECK(was + 1 >= newest); /* a swap back is possible after a failed frame, no more */
            if (was > newest) newest = was;
            us(rand_r(&r) % 20);
            CHECK(__atomic_load_n(&content[shown], __ATOMIC_SEQ_CST) == was);
        }
        if (before) CHECK(__atomic_load_n(&content[before], __ATOMIC_SEQ_CST));
    }
    CHECK(newest >= FRAMES - 1);
    return NULL;
}

int main(void) {
    steps();
    ahead_forget();
    memset(&file.unfinished, 0, sizeof file.unfinished);
    file.monitor = 0, answers.full = 0;
    ahead.buffer_of[0] = ahead.buffer_of[1] = ahead.last = -1;
    ahead.failed = 0;
    pthread_t t[3];
    pthread_create(&t[0], NULL, monitor, NULL);
    pthread_create(&t[1], NULL, renderer, NULL);
    pthread_create(&t[2], NULL, window_server, NULL);
    pthread_join(t[2], NULL);
    pthread_join(t[1], NULL);
    us(20000);
    __atomic_store_n(&stop, 1u, __ATOMIC_SEQ_CST);
    pthread_join(t[0], NULL);
    gotRefused += ahead.before.refused;
    CHECK(gotRefused == sentRefused && early > FRAMES / 4 && shows > FRAMES / 4 && ahead.failed);
    printf("%d frames, %u answered early, %u shown, %llu failed late\n", FRAMES, early, shows, ahead.failed);
    printf("%s: %d faults\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
