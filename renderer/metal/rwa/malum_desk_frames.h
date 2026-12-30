/* SPDX-License-Identifier: MIT
 * malum_desk_frames.h - the desktop renderer's part of ../malum_frame.h: an app's frame, in a buffer of the app's
 * renderer in VRAM, copied to the texture that WindowServer draws the window with. Included by malum_gpud.c. */
#include "../malum_frame.h"

unsigned ac_windfall_frame_guest(uint64_t mc, uint64_t bytes); /* ac_windfall_drm.c, nvkmd_windfall.c */

static struct malum_frames *frames_file;
/* on: apps may send frames so. The file is made again when macOS has cleaned it away */
static int frames_offer(int on) {
    struct stat st;
    if (frames_file && on && stat(MALUM_FRAMES, &st)) {
        munmap(frames_file, sizeof *frames_file);
        frames_file = NULL;
    }
    if (!frames_file && on) {
        const int fd = open(MALUM_FRAMES, O_RDWR | O_CREAT | O_NOFOLLOW, 0644);
        void *m = fd >= 0 && !ftruncate(fd, sizeof *frames_file)
                      ? mmap(NULL, sizeof *frames_file, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (fd >= 0) fchmod(fd, 0644), close(fd);
        if (m == MAP_FAILED) return printf("frames: cannot write %s: %s\n", MALUM_FRAMES, strerror(errno)), 0;
        frames_file = m;
    }
    if (frames_file) {
        frames_file->pid = (uint32_t)getpid();
        __atomic_store_n(&frames_file->magic, on ? MALUM_FRAMES_MAGIC : 0, __ATOMIC_RELEASE);
    }
    return on;
}
/* apps go back to sending texels, which are old until their next frame */
static void frames_refuse(const char *reason) {
    if (!(client_caps & MG_CAP_FRAMES)) return;
    client_caps &= ~MG_CAP_FRAMES;
    printf("frames: %s; apps send their texels again\n", reason);
    frames_offer(0);
}

/* the buffers that apps' frames come in: a few for each window */
static struct frame_from { struct mg_frame m; struct rwa_texture *t; uint64_t used; } from[64];
static struct rwa_texture *frame_from(const struct mg_frame *m, char *reason, size_t n) {
    struct frame_from *f = from;
    for (unsigned i = 0; i < 64; i++) {
        struct frame_from *k = &from[i];
        if (k->t && k->m.at == m->at && k->m.w == m->w && k->m.h == m->h && k->m.pitch == m->pitch && k->m.fmt == m->fmt) {
            k->used = frame_no;
            return k->t;
        }
        if (f->t && (!k->t || k->used < f->used)) f = k;
    }
    if (f->t && dirty_since_finish) finish();
    if (f->t) rwa_texture_destroy(f->t);
    const struct rwa_texture_shape sh = {.pixel_format = m->fmt, .type = 2, .width = m->w, .height = m->h, .depth = 1,
                                         .array_length = 1, .mip_levels = 1, .sample_count = 1, .usage = 1 | 4};
    const unsigned name = ac_windfall_frame_guest(m->at, (uint64_t)m->pitch * m->h);
    snprintf(reason, n, "a frame outside the apps' memory");
    f->t = name ? rwa_texture_from_surface(dev, &sh, (int)name, 0, m->pitch, reason, n) : NULL;
    f->m = *m, f->used = frame_no;
    return f->t;
}

static void on_frame(const struct mg_frame *m) {
    char why[300] = "";
    const uint32_t texel = malum_frame_texel(m->fmt);
    if (traced(m->id))
        printf("trace #%llu frame: %llx %ux%u fmt %u sw %#x at %llx\n", (unsigned long long)frame_no, (unsigned long long)m->id,
               m->w, m->h, m->fmt, m->sw, (unsigned long long)m->at);
    if (!m->at || !texel || !m->w || !m->h || m->w > 16384 || m->h > 16384 || m->pitch < m->w * texel || m->pitch & 255)
        return frames_refuse("one that WindowServer cannot use so");
    struct rwa_texture *src = frame_from(m, why, sizeof why);
    if (!src) return frames_refuse(why);
    const uint32_t sw = m->sw == 0x05040302u ? 0 : m->sw;
    struct tex *e = tex_find(m->id);
    if (e && (e->w != m->w || e->h != m->h || e->fmt != m->fmt || e->rt || e->sw != sw)) {
        tex_drop(e);
        e = NULL;
    }
    if (!e) {
        evict();
        e = tex_make(m->id, m->w, m->h, m->fmt, 0, why, sizeof why);
        if (!e) return frames_refuse(why);
        if (sw && rwa_texture_swizzle(e->t, sw, why, sizeof why)) note("texture swizzle", why);
        e->sw = sw;
    }
    e->last_use = frame_no;
    const unsigned size[3] = {m->w, m->h, 1}, zero[3] = {0, 0, 0};
    if (rwa_texture_copy(src, 0, 0, zero, size, e->t, 0, 0, zero, why, sizeof why)) return frames_refuse(why);
    dirty_since_finish = 1;
}
