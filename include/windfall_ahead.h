/* SPDX-License-Identifier: MIT
 * windfall_ahead.h - which of the desktop's frames are finished, between the renderer (malum_gpud), which may say that a frame is
 * done before it is, and `windfall-nvidia serve`, which shows it: only once it is. Also which buffers the monitor may still
 * read, for the renderer. `serve` makes this small file, both are root. Buffers count from 1, as in WF_SEL_SCREEN. */
#pragma once
#include <stdint.h>

#define WF_AHEAD_PATH "/private/var/run/windfall-nvidia.ahead"
#define WF_AHEAD_MAGIC 0x44484157u /* "WAHD" */
#define WF_AHEAD_VERSION 1u
#define WF_AHEAD_BUFFERS 3u

struct wf_ahead {
    uint32_t magic, version;
    int32_t server;                             /* its process ID while it has a monitor, or 0 */
    uint32_t monitor;                           /* serve: a bit for each buffer that the monitor reads, or is about to */
    uint32_t newest;                            /* renderer: the newest whole frame's buffer, or 0 */
    uint32_t unfinished[WF_AHEAD_BUFFERS + 1u]; /* renderer: 1 from before the frame's first write until after its last one */
};

/* renderer: a frame will go into this buffer. From here on it isn't shown until it is done */
static inline void wf_ahead_begin(struct wf_ahead *a, uint32_t buffer) { __atomic_store_n(&a->unfinished[buffer], 1u, __ATOMIC_SEQ_CST); }
/* renderer, after that: whether the monitor still reads it, so that nothing may be written yet */
static inline int wf_ahead_busy(const struct wf_ahead *a, uint32_t buffer) { return __atomic_load_n(&a->monitor, __ATOMIC_SEQ_CST) >> buffer & 1u; }
/* renderer: the card has written all of it */
static inline void wf_ahead_done(struct wf_ahead *a, uint32_t buffer) { __atomic_store_n(&a->unfinished[buffer], 0u, __ATOMIC_SEQ_CST); }
/* renderer: and the next frame begins, so nothing more is drawn into this one: the monitor may turn to it in any case */
static inline void wf_ahead_whole(struct wf_ahead *a, uint32_t buffer) { __atomic_store_n(&a->newest, buffer, __ATOMIC_SEQ_CST); }

/* serve: the monitor reads the buffers in `now` and no others */
static inline void wf_ahead_reads(struct wf_ahead *a, uint32_t now) { __atomic_store_n(&a->monitor, now, __ATOMIC_SEQ_CST); }
/* serve: whether the monitor may turn to this buffer as well. The renderer writes first and then looks, so does this: one of the
 * two always sees the other */
static inline int wf_ahead_show(struct wf_ahead *a, uint32_t now, uint32_t buffer)
{
    wf_ahead_reads(a, now | 1u << buffer);
    if (!__atomic_load_n(&a->unfinished[buffer], __ATOMIC_SEQ_CST)) return 1;
    wf_ahead_reads(a, now);
    return 0;
}
/* serve: the buffer that the monitor, which reads those in `now` and shows `shown`, turns to; or 0. That is the one swapped in,
 * and while this isn't finished, the newest that is: the renderer may wait for the one that is shown */
static inline uint32_t wf_ahead_next(struct wf_ahead *a, uint32_t now, uint32_t shown, uint32_t swapped)
{
    if (swapped && swapped <= WF_AHEAD_BUFFERS) {
        if (swapped != shown && wf_ahead_show(a, now, swapped)) return swapped;
        const uint32_t newest = __atomic_load_n(&a->newest, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&a->unfinished[swapped], __ATOMIC_SEQ_CST) && newest && newest != shown && newest <= WF_AHEAD_BUFFERS && wf_ahead_show(a, now, newest)) return newest;
    }
    wf_ahead_reads(a, now);
    return 0;
}
