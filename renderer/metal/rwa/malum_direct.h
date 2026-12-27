/* SPDX-License-Identifier: MIT
 * malum_direct.h - an app that fills the card's monitor, shown from VRAM: no copy to the Mac and back (WINDFALL_MIRROR).
 *
 * The protocol of include/rx_scanout.h, at the RV_RXD paths: each frame the app presents is copied into one of five
 * buffers in this process's VRAM, and `windfall-amdgpu desktop` flips the display to it at the next vertical blank. While
 * that doesn't run, or for another size or format, the app's frames go the usual way. Included by malum_appd.c. */
#include <mach/mach_time.h>
#include <sys/mman.h>
#include "rx_scanout.h"

unsigned ac_windfall_scanout_alloc(uint64_t bytes, uint64_t *mc); /* ac_windfall_drm.c */

#define DIRECT_BACK_MS 500 /* how often the texels also go back: macOS has an old picture of the window, not none */

static struct {
    int off; /* cannot */
    RvRxsFile *file;
    const RvRxsAck *ack;
    struct rwa_texture *buf[RV_RXS_BUFFERS];
    unsigned w, h;
    uint64_t seq;
    double retry_at, back_at;
} direct;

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

static int direct_setup(unsigned w, unsigned h) {
    const unsigned pitch = (w * 4 + 255) & ~255u, step = (pitch * h + (1u << 20) - 1) >> 20; /* MiB each */
    if (direct.file) __atomic_store_n(&direct.file->active, 0u, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < RV_RXS_BUFFERS; i++) {
        if (direct.buf[i]) rwa_texture_destroy(direct.buf[i]);
        direct.buf[i] = NULL;
    }
    direct.w = direct.h = 0;
    direct.off = 1;
    uint64_t mc = 0;
    const unsigned at = ac_windfall_scanout_alloc((uint64_t)step * RV_RXS_BUFFERS << 20, &mc);
    if (!at) return printf("direct: no VRAM for %u buffers of %u MiB\n", RV_RXS_BUFFERS, step), 0;
    const struct rwa_texture_shape sh = {.pixel_format = 80 /* BGRA8Unorm */, .type = 2, .width = w, .height = h, .depth = 1,
                                         .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 1 | 4};
    for (unsigned i = 0; i < RV_RXS_BUFFERS; i++) {
        direct.buf[i] = rwa_texture_from_surface(dev, &sh, (int)(at + i * step), 0, pitch, why, sizeof why);
        if (!direct.buf[i]) return printf("direct: buffer %u: %s\n", i, why), 0;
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
    for (unsigned i = 0; i < RV_RXS_BUFFERS; i++) f->mc[i] = mc + ((uint64_t)i * step << 20);
    f->pid = getpid();
    f->width = w, f->height = h, f->pitch = pitch, f->format = 0;
    f->version = RV_RXS_VERSION, f->magic = RV_RXS_MAGIC;
    __atomic_store_n(&f->generation, mach_absolute_time(), __ATOMIC_SEQ_CST);
    __atomic_store_n(&f->active, 1u, __ATOMIC_SEQ_CST);
    direct.w = w, direct.h = h, direct.seq = 0, direct.off = 0;
    printf("direct: %ux%u frames go to the card's monitor from VRAM\n", w, h);
    return 1;
}

/* a buffer that is neither shown, about to be, nor the newest; RV_RXS_BUFFERS: none */
static unsigned direct_slot(uint64_t seq) {
    RvRxsFile *f = direct.file;
    /* before the display follows this generation, its taken and pending belong to another */
    const int follows = __atomic_load_n(&direct.ack->generation, __ATOMIC_ACQUIRE) == f->generation;
    for (unsigned i = 0; i < RV_RXS_BUFFERS; i++) {
        const uint64_t was = f->owner[i];
        if (was && (was == direct.seq || (follows && (was == __atomic_load_n(&direct.ack->pending, __ATOMIC_SEQ_CST) ||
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

/* 1: the monitor gets this texture. *back: its texels are to go to the app's memory all the same. */
static int direct_show(struct obj *t, int *back) {
    const unsigned w = t->shape.width, h = t->shape.height;
    if (direct.off || !direct_alive() || direct.ack->reserved[0] != (w | (uint64_t)h << 32)) return 0;
    if ((t->shape.pixel_format != 80 && t->shape.pixel_format != 81) || t->shape.sample_count > 1) return 0;
    if ((w != direct.w || h != direct.h) && !direct_setup(w, h)) return 0;
    RvRxsFile *f = direct.file;
    const uint64_t seq = direct.seq + 1;
    const unsigned slot = direct_slot(seq), size[3] = {w, h, 1};
    if (slot == RV_RXS_BUFFERS) return 0;
    pending = 1;
    if (rwa_texture_copy(t->tex, 0, 0, zero3, size, direct.buf[slot], 0, 0, zero3, why, sizeof why) || settle()) {
        printf("direct: %s\n", why);
        __atomic_store_n(&f->owner[slot], 0ull, __ATOMIC_SEQ_CST);
        return 0;
    }
    RvRxsFrame *r = &f->ring[seq % RV_RXS_RING];
    __atomic_store_n(&r->seq, 0ull, __ATOMIC_SEQ_CST);
    r->index = slot;
    r->fence = r->pi = r->handle = 0; /* finished above */
    __atomic_store_n(&r->seq, seq, __ATOMIC_SEQ_CST);
    __atomic_store_n(&f->head, seq, __ATOMIC_SEQ_CST);
    direct.seq = seq;
    *back = now_ms() - direct.back_at >= DIRECT_BACK_MS;
    if (*back) direct.back_at = now_ms();
    return 1;
}
