/* SPDX-License-Identifier: MIT
 * windfall_desktop.h - the desktop's frames on an Nvidia card's monitor, where the host's display driver can't say which of the
 * card's buffers belongs to a framebuffer (the Pi 5). `windfall-nvidia serve` makes this small file once its monitor shows
 * something, and has the monitor. The renderer (malum_gpud) copies each frame into one of three buffers in VRAM and writes
 * here whose it is; `serve` shows it once WindowServer swaps that IOSurface in. */
#pragma once
#include <stdint.h>

#define WF_DESKTOP_PATH "/private/tmp/windfall-nvidia.desktop"
#define WF_DESKTOP_MAGIC 0x44464e57u /* "WNFD" */
#define WF_DESKTOP_VERSION 1u
#define WF_DESKTOP_BUFFERS 3u

struct wf_desktop {
    uint32_t magic, version;
    uint32_t vram_mib, step_mib; /* where the buffers are; rows as malum_gpud's scanout_copy() has them */
    int32_t renderer;            /* its process ID, before it first writes to a buffer; 0: none */
    struct {
        uint32_t surface;        /* the IOSurface whose frame is there, finished; 0: none. Written last */
        uint32_t width, height;
    } buffer[WF_DESKTOP_BUFFERS];
};

/* renderer: a frame begins in buffer i, and is done */
static inline void wf_desktop_begin(struct wf_desktop *d, uint32_t i, int32_t pid)
{
    __atomic_store_n(&d->buffer[i].surface, 0u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&d->renderer, pid, __ATOMIC_SEQ_CST);
}
static inline void wf_desktop_done(struct wf_desktop *d, uint32_t i, uint32_t surface, uint32_t width, uint32_t height)
{
    d->buffer[i].width = width, d->buffer[i].height = height;
    __atomic_store_n(&d->buffer[i].surface, surface, __ATOMIC_SEQ_CST);
    for (uint32_t k = 0; k < WF_DESKTOP_BUFFERS; k++) /* its older frame, only now: until here that may be the one to show */
        if (k != i && d->buffer[k].surface == surface)
            __atomic_store_n(&d->buffer[k].surface, 0u, __ATOMIC_SEQ_CST);
}
/* serve: the buffer (from 1) with this surface's frame, and the frame's size; or 0 */
static inline uint32_t wf_desktop_find(const struct wf_desktop *d, uint32_t surface, uint32_t *width, uint32_t *height)
{
    for (uint32_t i = 0; surface && i < WF_DESKTOP_BUFFERS; i++)
        if (__atomic_load_n(&d->buffer[i].surface, __ATOMIC_SEQ_CST) == surface) {
            *width = d->buffer[i].width, *height = d->buffer[i].height;
            return i + 1;
        }
    return 0;
}
