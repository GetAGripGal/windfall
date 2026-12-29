/* SPDX-License-Identifier: MIT
 * malum_pending.h - an OpenGL window whose picture is still on its way.
 *
 * Apple's OpenGL layer gives a window's surface to the window server right after the commit, and leaves the waiting to the
 * kernel, as on a Mac's own GPU. Here the pixels come into the surface once the card is done. Until then the surface says so,
 * and WindowServer's plug-in waits before it reads them: they would be those of a picture from a few frames ago. The program
 * itself doesn't wait. Used by MalumAppMetal.m and MalumAltraMetal.m. */
#ifndef MALUM_PENDING_H
#define MALUM_PENDING_H
#include <stdint.h>

#define MALUM_PENDING_KEY "WindfallPending" /* the value on the IOSurface: the program's process ID in an NSData */
#define MALUM_PENDING_MS 25.0               /* the desktop never waits longer for one */

/* how many command buffers still write each surface */
#define MALUM_PENDINGS 64
struct malum_pendings {
    struct { uint32_t surface, n; } at[MALUM_PENDINGS];
};
/* by: 1 or -1. 1 when the surface has to say something else now */
static inline int malum_pending_count(struct malum_pendings *p, uint32_t surface, int by) {
    unsigned i = 0, room = MALUM_PENDINGS;
    for (; i < MALUM_PENDINGS && !(p->at[i].n && p->at[i].surface == surface); i++)
        if (!p->at[i].n && room == MALUM_PENDINGS) room = i;
    if (i == MALUM_PENDINGS) {
        if (by < 0 || room == MALUM_PENDINGS) return 0;
        p->at[room].surface = surface, p->at[room].n = 1;
        return 1;
    }
    p->at[i].n += (uint32_t)by;
    return !p->at[i].n;
}

/* The desktop's side. After a few that never came in time it stops waiting for a second. */
struct malum_patience {
    double until;
    unsigned lost;
};
static inline int malum_patience_waits(const struct malum_patience *p, double now) { return now >= p->until; }
static inline void malum_patience_after(struct malum_patience *p, double now, int came) {
    p->lost = came ? 0 : p->lost + 1;
    if (p->lost >= 3) p->lost = 0, p->until = now + 1000;
}
#endif
