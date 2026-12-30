/* SPDX-License-Identifier: MIT
 * malum_direct.h - an app, or a stock Mac's whole desktop, that fills the card's monitor: shown from VRAM, no copy to the Mac
 * and back.
 *
 * The protocol of include/rx_scanout.h, at the RV_RXD paths: each frame is copied into one of up to five buffers, in this
 * process's VRAM or lent by the display, and `desktop` (windfall-amdgpu or windfall-nvidia) flips the display to it at the next
 * vertical blank. While that doesn't run, or for another size, frames go the usual way. Included by malum_appd.c and
 * malum_gpud.c, on every card. */
#include <mach/mach_time.h>
#include <sys/mman.h>
#include "rx_scanout.h"

#ifdef GALLIUM_RADEONSI
unsigned ac_windfall_scanout_alloc(uint64_t bytes, uint64_t *mc); /* ac_windfall_drm.c */
#else
#define ac_windfall_scanout_alloc(bytes, mc) ((void)(bytes), (void)(mc), 0u) /* only what the display lends */
#endif

static struct {
    int off; /* cannot */
    RvRxsFile *file;
    const RvRxsAck *ack;
    struct rwa_texture *buf[RV_RXS_BUFFERS];
    unsigned w, h, count;
    uint64_t seq, lent;
    double retry_at;
} direct;
static char direct_why[300];

static int direct_alive(void) {
    if (!direct.ack) {
        if (now_ms() < direct.retry_at) return 0;
        direct.retry_at = now_ms() + 500;
        const int fd = open(RV_RXD_ACK_PATH, O_RDONLY | O_NOFOLLOW);
        struct stat st;
        if (fd < 0) return 0;
        void *m = !fstat(fd, &st) && st.st_size >= RV_RXS_FILE_BYTES
                      ? mmap(NULL, RV_RXS_FILE_BYTES, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
        close(fd);
        if (m == MAP_FAILED) return 0;
        direct.ack = m;
    }
    if (direct.ack->magic != RV_RXS_ACK_MAGIC || direct.ack->version != RV_RXS_VERSION) return 0;
    const uint64_t beat = __atomic_load_n(&direct.ack->beat, __ATOMIC_ACQUIRE), now = mach_absolute_time();
    return beat && (now < beat || now - beat < RV_RXS_BEAT_TICKS);
}

/* stays: include/rx_scanout.h, reserved[0] */
static int direct_setup(unsigned w, unsigned h, int stays) {
    const unsigned pitch = (w * 4 + 255) & ~255u, need = (pitch * h + (1u << 20) - 1) >> 20; /* MiB each */
    const uint64_t lent = direct.ack->reserved[1];
    if (direct.file) __atomic_store_n(&direct.file->active, 0u, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < RV_RXS_BUFFERS; i++) {
        if (direct.buf[i]) rwa_texture_destroy(direct.buf[i]);
        direct.buf[i] = NULL;
    }
    direct.w = direct.h = 0;
    direct.off = 1;
    uint64_t mc = 0;
    unsigned at, step = need, count = RV_RXS_BUFFERS;
    if (lent) {
        at = RV_RXD_LENT_AT(lent), step = RV_RXD_LENT_STEP(lent);
        if (RV_RXD_LENT_COUNT(lent) < count) count = RV_RXD_LENT_COUNT(lent);
        mc = (uint64_t)at << 20;
        if (!at || step < need || count < 2) return printf("direct: the display lends too little memory\n"), 0;
    } else {
        at = ac_windfall_scanout_alloc((uint64_t)step * count << 20, &mc);
        if (!at) return printf("direct: no VRAM for %u buffers of %u MiB\n", count, step), 0;
    }
    const struct rwa_texture_shape sh = {.pixel_format = 80 /* BGRA8Unorm */, .type = 2, .width = w, .height = h, .depth = 1,
                                         .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 1 | 4};
    for (unsigned i = 0; i < count; i++) {
        direct.buf[i] = rwa_texture_from_surface(dev, &sh, (int)(at + i * step), 0, pitch, direct_why, sizeof direct_why);
        if (!direct.buf[i]) return printf("direct: buffer %u: %s\n", i, direct_why), 0;
    }
    if (!direct.file) {
        const int fd = open(RV_RXD_PATH, O_RDWR | O_CREAT | O_NOFOLLOW, 0644);
        void *m = fd >= 0 && !ftruncate(fd, RV_RXS_FILE_BYTES)
                      ? mmap(NULL, RV_RXS_FILE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (fd >= 0) close(fd);
        if (m == MAP_FAILED) return printf("direct: cannot write %s: %s\n", RV_RXD_PATH, strerror(errno)), 0;
        direct.file = m;
    }
    RvRxsFile *f = direct.file;
    __atomic_store_n(&f->active, 0u, __ATOMIC_SEQ_CST);
    f->head = f->promised = f->other = 0;
    memset(f->ring, 0, sizeof f->ring);
    memset(f->rect, 0, sizeof f->rect);
    memset(f->surface, 0, sizeof f->surface);
    memset(f->owner, 0, sizeof f->owner);
    for (unsigned i = 0; i < RV_RXS_BUFFERS; i++) f->mc[i] = i < count ? mc + ((uint64_t)i * step << 20) : 0;
    f->reserved[0] = stays != 0;
    __atomic_store_n(&f->reserved[1], 0ull, __ATOMIC_SEQ_CST);
    f->pid = getpid();
    f->width = w, f->height = h, f->pitch = pitch, f->format = 0;
    f->version = RV_RXS_VERSION, f->magic = RV_RXS_MAGIC;
    __atomic_store_n(&f->generation, mach_absolute_time(), __ATOMIC_SEQ_CST);
    __atomic_store_n(&f->active, 1u, __ATOMIC_SEQ_CST);
    direct.w = w, direct.h = h, direct.count = count, direct.lent = lent, direct.seq = 0, direct.off = 0;
    printf("direct: %ux%u frames go to the card's monitor from VRAM, through %u buffers%s\n", w, h, count, lent ? " of the display's" : "");
    return 1;
}

/* a buffer that is neither shown nor about to be, nor the newest finished picture's, nor the newest frame's. `spare`: 1, even the
 * newest frame's, 2, either's. RV_RXS_BUFFERS: none */
static unsigned direct_slot(uint64_t seq, int spare) {
    RvRxsFile *f = direct.file;
    /* before the display follows this generation, its taken and pending belong to another */
    const int follows = __atomic_load_n(&direct.ack->generation, __ATOMIC_ACQUIRE) == f->generation;
    for (unsigned i = 0; i < direct.count; i++) {
        const uint64_t was = f->owner[i];
        if (was && ((was == direct.seq && !spare) || (was == f->reserved[1] && spare < 2) || (follows && (was == __atomic_load_n(&direct.ack->pending, __ATOMIC_SEQ_CST) ||
                                                      was == __atomic_load_n(&direct.ack->taken, __ATOMIC_SEQ_CST)))))
            continue;
        __atomic_store_n(&f->owner[i], seq, __ATOMIC_SEQ_CST);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (!was || !follows || (was != __atomic_load_n(&direct.ack->pending, __ATOMIC_SEQ_CST) &&
                                 was != __atomic_load_n(&direct.ack->taken, __ATOMIC_SEQ_CST)))
            return i;
        __atomic_store_n(&f->owner[i], was, __ATOMIC_SEQ_CST); /* the display has just taken it */
    }
    return RV_RXS_BUFFERS;
}

/* Copies this texture, w x h texels large, into a buffer for the monitor, once it has been drawn: which one, or -1. The caller
 * waits for the card and then calls direct_publish() with what `seq` is now, before the next direct_copy(). */
static int direct_copy(struct rwa_texture *tex, unsigned w, unsigned h, int stays, uint64_t *number) {
    if (direct.off || !direct_alive() || direct.ack->reserved[0] != (w | (uint64_t)h << 32)) return -1;
    if (stays && __atomic_load_n(&direct.ack->promises, __ATOMIC_ACQUIRE)) return -1;
    if ((w != direct.w || h != direct.h || direct.ack->reserved[1] != direct.lent) && !direct_setup(w, h, stays)) return -1;
    RvRxsFile *f = direct.file;
    const uint64_t seq = direct.seq + 1;
    const unsigned zero[3] = {0, 0, 0}, size[3] = {w, h, 1};
    unsigned slot = direct_slot(seq, 0);
    /* With three or four buffers all may be taken, when frames come too fast for the monitor: this one takes the newest's place,
     * or, last of all, the newest finished picture's. With two it may take until the next vertical blank, 33 ms at 30 Hz */
    for (const double since = now_ms(); slot == RV_RXS_BUFFERS && now_ms() - since < 40; slot = direct_slot(seq, 0)) {
        if (direct.count > 2 && ((slot = direct_slot(seq, 1)) != RV_RXS_BUFFERS || (slot = direct_slot(seq, 2)) != RV_RXS_BUFFERS)) break;
        usleep(300);
    }
    if (slot == RV_RXS_BUFFERS) return -1;
    direct.seq = *number = seq;
    if (!rwa_texture_copy(tex, 0, 0, zero, size, direct.buf[slot], 0, 0, zero, direct_why, sizeof direct_why)) return (int)slot;
    printf("direct: %s\n", direct_why);
    __atomic_store_n(&f->owner[slot], 0ull, __ATOMIC_SEQ_CST);
    return -1;
}
/* The card has finished that copy, or failed to (`done`). On any thread */
static void direct_publish(uint64_t seq, unsigned slot, int done) {
    RvRxsFile *f = direct.file;
    if (!done) {
        __atomic_store_n(&f->owner[slot], 0ull, __ATOMIC_SEQ_CST);
        return;
    }
    RvRxsFrame *r = &f->ring[seq % RV_RXS_RING];
    __atomic_store_n(&r->seq, 0ull, __ATOMIC_SEQ_CST);
    r->index = slot;
    r->fence = r->pi = r->handle = 0; /* finished */
    __atomic_store_n(&r->seq, seq, __ATOMIC_SEQ_CST);
    __atomic_store_n(&f->head, seq, __ATOMIC_SEQ_CST);
}
/* the newest frame is a finished picture (include/rx_scanout.h, reserved[1]) */
static void direct_whole(void) {
    if (direct.file && direct.w && direct.file->head == direct.seq) __atomic_store_n(&direct.file->reserved[1], direct.seq, __ATOMIC_SEQ_CST);
}
/* 1: the monitor gets this texture, now */
static int direct_texture(struct rwa_texture *tex, unsigned w, unsigned h, int stays) {
    uint64_t seq;
    const int slot = direct_copy(tex, w, h, stays, &seq);
    if (slot < 0) return 0;
    const int done = !rwa_finish(dev, direct_why, sizeof direct_why);
    if (!done) printf("direct: %s\n", direct_why);
    direct_publish(seq, (unsigned)slot, done);
    return done;
}
