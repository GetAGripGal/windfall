/* SPDX-License-Identifier: MIT
 * What an OpenGL window's surface says of its picture, and how long the desktop waits (malum_pending.h).
 * cc -Wall -Werror -o /tmp/t renderer/test/test_app_pending.c && /tmp/t */
#include "../metal/malum_pending.h"
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(x) do { if (!(x)) printf("line %d: %s\n", __LINE__, #x), failed = 1; } while (0)
int main(void) {
    static struct malum_pendings p;
    CHECK(malum_pending_count(&p, 7, 1));   /* the blit */
    CHECK(!malum_pending_count(&p, 7, 1));  /* the flush */
    CHECK(malum_pending_count(&p, 8, 1));   /* another surface */
    CHECK(!malum_pending_count(&p, 7, -1)); /* one is done, the other isn't */
    CHECK(malum_pending_count(&p, 7, -1));
    CHECK(!malum_pending_count(&p, 7, -1)); /* one that was never counted */
    CHECK(malum_pending_count(&p, 7, 1));   /* the next frame */
    CHECK(malum_pending_count(&p, 7, -1) && malum_pending_count(&p, 8, -1));
    for (uint32_t i = 0; i < MALUM_PENDINGS; i++) CHECK(malum_pending_count(&p, 100 + i, 1));
    CHECK(!malum_pending_count(&p, 999, 1) && !malum_pending_count(&p, 999, -1)); /* no room: it says nothing */
    for (uint32_t i = 0; i < MALUM_PENDINGS; i++) CHECK(malum_pending_count(&p, 100 + i, -1));

    struct malum_patience w = {0};
    CHECK(malum_patience_waits(&w, 1));
    malum_patience_after(&w, 26, 0), malum_patience_after(&w, 52, 0), malum_patience_after(&w, 60, 1);
    CHECK(malum_patience_waits(&w, 61)); /* one came in between */
    malum_patience_after(&w, 90, 0), malum_patience_after(&w, 120, 0), malum_patience_after(&w, 150, 0);
    CHECK(!malum_patience_waits(&w, 1149) && malum_patience_waits(&w, 1150));
    puts(failed ? "FAILED" : "ok");
    return failed;
}
