/* SPDX-License-Identifier: MIT
 * Stands in for malum_direct.h in test_app_copies.sh: no monitor. The byte after the texture's rows, which the test writes,
 * says what happens: 0 not shown, 1 shown, 2 shown and the texels are to go back as well, 3 a frame for the desktop instead
 * (malum_app_frames.h). */
static int direct_show(struct obj *t, int *back) {
    const uint8_t how = t->texels[(size_t)t->stride * t->shape.height];
    *back = how == 2;
    return how && how != 3;
}
#define frames_wanted() 1
static void frame_drop(struct obj *t) { (void)t; }
static int frame_show(struct obj *t, struct ma_shown *at) {
    if (t->texels[(size_t)t->stride * t->shape.height] != 3) return 0;
    at->at = 4096;
    return 1;
}
