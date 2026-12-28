/* SPDX-License-Identifier: MIT
 * malum_app_frames.h - the app renderer's part of ../malum_frame.h: each drawable's frame in a buffer in VRAM that the
 * desktop's renderer reads. Included by malum_appd.c. */
#include <sys/mman.h>
#include "../malum_frame.h"
#include "rx_scanout.h"

unsigned ac_windfall_frame_alloc(uint64_t bytes, uint64_t *mc); /* these two: ac_windfall_drm.c */
void ac_windfall_frame_free(unsigned name);

/* Buffers of textures that are gone: the desktop may be about to read the last frame in them */
static struct { unsigned name; double at; } leaving[32];
static void frames_leave(unsigned name) {
    unsigned oldest = 0;
    for (unsigned i = 0; i < 32; i++)
        if (leaving[i].at < leaving[oldest].at) oldest = i;
    if (leaving[oldest].name) ac_windfall_frame_free(leaving[oldest].name);
    leaving[oldest].name = name, leaving[oldest].at = now_ms();
}

/* 1: the mirror copies the host's display, because WindowServer has given it an app's surface */
static int frames_foreign(void) {
    static const volatile RvRxsAck *ack;
    if (!ack) {
        const int fd = open(RV_RXS_ACK_PATH, O_RDONLY | O_NOFOLLOW);
        struct stat st;
        void *m = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= (off_t)sizeof *ack
                      ? mmap(NULL, sizeof *ack, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (fd >= 0) close(fd);
        if (m == MAP_FAILED) return 0;
        ack = m;
    }
    return ack->magic == RV_RXS_ACK_MAGIC && ack->foreign;
}

/* 1: the desktop takes frames from VRAM */
static int frames_wanted(void) {
    static const struct malum_frames *file;
    static int wanted;
    static double next;
    const double now = now_ms();
    if (now < next) return wanted;
    next = now + MALUM_FRAMES_MS;
    for (unsigned i = 0; i < 32; i++)
        if (leaving[i].name && now - leaving[i].at > MALUM_FRAMES_MS) ac_windfall_frame_free(leaving[i].name), leaving[i].name = 0, leaving[i].at = 0;
    wanted = 0;
    if (!access(MALUM_FRAMES_OFF, F_OK) || frames_foreign()) return 0;
    for (int again = 0; again < 2; again++) {
        if (file) {
            const pid_t pid = (pid_t)file->pid;
            if (file->magic == MALUM_FRAMES_MAGIC && pid > 0 && (!kill(pid, 0) || errno != ESRCH)) return wanted = 1;
            munmap((void *)(uintptr_t)file, sizeof *file); /* perhaps a new one has its name */
            file = NULL;
        }
        const int fd = again ? -1 : open(MALUM_FRAMES, O_RDONLY | O_NOFOLLOW);
        struct stat st;
        if (fd < 0) break;
        void *m = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= (off_t)sizeof *file
                      ? mmap(NULL, sizeof *file, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
        close(fd);
        if (m != MAP_FAILED) file = m;
    }
    return 0;
}

static void frame_drop(struct obj *t) {
    if (!t->frame) return;
    rwa_texture_destroy(t->frame);
    frames_leave(t->frame_name);
    t->frame = NULL, t->frame_name = 0;
}

/* 1: the frame is in the buffer that *at says */
static int frame_show(struct obj *t, struct ma_shown *at) {
    const uint32_t w = t->shape.width, h = t->shape.height, texel = malum_frame_texel(t->shape.pixel_format);
    if (!frames_wanted() || !texel || t->blocks || t->texels2 || t->shape.type != 2 || t->shape.sample_count > 1) return 0;
    if (!t->frame) {
        if (t->no_frame) return 0;
        t->no_frame = 1;
        const uint32_t pitch = (w * texel + 255) & ~255u;
        const unsigned name = ac_windfall_frame_alloc((uint64_t)pitch * h, &t->frame_at);
        if (!name) return printf("frames: no VRAM for one of %ux%u\n", w, h), 0;
        struct rwa_texture_shape sh = {.pixel_format = t->shape.pixel_format, .type = 2, .width = w, .height = h, .depth = 1,
                                       .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 1 | 4};
        t->frame = rwa_texture_from_surface(dev, &sh, (int)name, 0, pitch, why, sizeof why);
        if (!t->frame) return printf("frames: %s\n", why), ac_windfall_frame_free(name), 0;
        t->frame_name = name, t->frame_pitch = pitch, t->no_frame = 0;
        static int told;
        if (!told++) printf("frames: %ux%u of format %u go to the desktop from VRAM\n", w, h, t->shape.pixel_format);
    }
    const unsigned size[3] = {w, h, 1};
    pending = 1;
    if (rwa_texture_copy(t->tex, 0, 0, zero3, size, t->frame, 0, 0, zero3, why, sizeof why) || settle())
        return printf("frames: %s\n", why), frame_drop(t), t->no_frame = 1, 0;
    at->at = t->frame_at, at->pitch = t->frame_pitch;
    return 1;
}
