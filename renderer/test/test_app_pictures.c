/*
 * SPDX-License-Identifier: MIT
 * Frames that an app draws faster than they come back to its memory, on a Mac: textures are drawn into again while the copy of
 * what they showed is still to come (windfall #317). Each of them has to be the frame that was sent. The renderer is
 * windfall's own for Nvidia cards, and the card is nvidia_kernel.c. Built and run by test_app_pictures.sh.
 *   test_app_pictures GPUD FRAMES TEXTURES [blind]
 * blind: only that every frame comes. Without the second channel shaders copy, and nvidia_kernel.c runs none.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "malum_app_proto.h"

enum { ARENA = 1, MEMORY = 10, TEXTURE = 20, W = 640, H = 360, STRIDE = 4096, MOST = 4 };
#define EACH ((size_t)STRIDE * H)
extern int os_sync_wake_by_address_all(void *addr, size_t size, uint32_t flags);
static struct ma_ctl *ctl;
static uint8_t *mem;
static uint32_t len;
static pid_t renderer;

static IOSurfaceRef surface(size_t rows) {
    const void *keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerRow, kIOSurfaceBytesPerElement, CFSTR("IOSurfaceIsGlobal")};
    const int v[] = {MA_ROW / 4, (int)rows, MA_ROW, 4};
    const void *values[5] = {[4] = kCFBooleanTrue};
    for (int i = 0; i < 4; i++) values[i] = CFNumberCreate(NULL, kCFNumberIntType, &v[i]);
    CFDictionaryRef d = CFDictionaryCreate(NULL, keys, values, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    IOSurfaceRef s = IOSurfaceCreate(d);
    if (!s) exit((puts("no surface"), 1));
    memset(IOSurfaceGetBaseAddress(s), 0, IOSurfaceGetAllocSize(s));
    return s;
}
static void *add(uint32_t type, size_t n) {
    struct ma_cmd *c = memset((uint8_t *)ctl + MA_DATA + len, 0, n);
    *c = (struct ma_cmd){type, (uint32_t)n};
    len += (uint32_t)((n + 7) & ~7ul);
    return c;
}
static void until(uint32_t *word, uint32_t n, const char *what) {
    for (int i = 0; (int32_t)(__atomic_load_n(word, __ATOMIC_ACQUIRE) - n) < 0; i++) {
        if (waitpid(renderer, NULL, WNOHANG) == renderer) exit((printf("the renderer died before %s\n", what), 1));
        if (i > 200000) exit((printf("no %s after 20 s\n", what), kill(renderer, SIGKILL), 1));
        usleep(100);
    }
}
static void post(void) {
    ctl->len = len;
    const uint32_t n = __atomic_add_fetch(&ctl->req, 1, __ATOMIC_RELEASE);
    os_sync_wake_by_address_all(&ctl->req, 4, 1);
    until(&ctl->rep, n, "an answer");
    if (ctl->status) exit((printf("refused: %s\n", ctl->err), kill(renderer, SIGTERM), 1));
    len = 0;
}
static int wrong(uint32_t texture, uint32_t value) {
    const uint8_t *p = mem + texture * EACH;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < 4 * W; x++)
            if (p[y * STRIDE + x] != value) return printf("texture %u: %u, not %u at %u, %u\n", texture, p[y * STRIDE + x], value, x, y), 1;
    return 0;
}
int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const uint32_t frames = (uint32_t)atoi(argv[2]), textures = (uint32_t)atoi(argv[3]);
    if (!textures || textures > MOST) return 2;
    IOSurfaceRef control = surface(MA_CTL_ROWS), arena = surface((MOST * EACH + MA_ROW - 1) / MA_ROW);
    ctl = IOSurfaceGetBaseAddress(control), mem = IOSurfaceGetBaseAddress(arena);
    ctl->pid = (uint32_t)getpid(), ctl->version = MA_VERSION, ctl->magic = MA_MAGIC;
    if (!(renderer = fork())) {
        char id[16];
        snprintf(id, sizeof id, "%u", IOSurfaceGetID(control));
        setenv("DYLD_INSERT_LIBRARIES", getenv("STAND_IN"), 1);
        execl(argv[1], argv[1], "--serve", id, NULL);
        _exit(1);
    }
    until(&ctl->claimed, 2, "a renderer");
    struct ma_arena *a = add(MA_ARENA, sizeof *a);
    a->id = ARENA, a->surface = IOSurfaceGetID(arena), a->size = MOST * EACH;
    for (uint32_t i = 0; i < textures; i++) {
        struct ma_buffer *b = add(MA_BUFFER, sizeof *b);
        b->id = MEMORY + i, b->arena = ARENA, b->offset = i * EACH, b->size = EACH;
        struct ma_texture *t = add(MA_TEXTURE, sizeof *t);
        *t = (struct ma_texture){.h = t->h, .id = TEXTURE + i, .format = 80, .type = 2, .w = W, .height = H, .depth = 1, .layers = 1,
                                 .levels = 1, .samples = 1, .usage = 5, .mem = MEMORY + i, .stride = STRIDE};
    }
    post();
    const int blind = argc > 4;
    int bad = 0;
    uint32_t later = 0, value[MOST] = {0}, number = 0;
    for (uint32_t f = 0; f < frames && !bad; f++) {
        const uint32_t i = f % textures;
        value[i] = 1 + f % 255;
        ((struct ma_begin *)add(MA_BEGIN, sizeof(struct ma_begin)))->later = 1;
        struct ma_pass *p = add(MA_PASS, sizeof *p);
        p->colors = 1, p->color[0].tex = TEXTURE + i, p->color[0].clear = 1;
        for (int k = 0; k < 4; k++) p->color[0].color[k] = (float)value[i] / 255;
        add(MA_END, sizeof(struct ma_cmd));
        post();
        if (ctl->later) number = ctl->later, later++;
        if (f % 16 == 15 || f + 1 == frames) { // the stand-in looks at those between
            until(&ctl->came, number, "a picture");
            for (uint32_t k = 0; k < textures && !blind; k++) bad |= wrong(k, value[k]);
        }
    }
    for (uint32_t i = 0; i < 8; i++) if (ctl->bad[i]) bad = printf("picture %u: %s\n", ctl->bad[i], ctl->bad_err);
    kill(renderer, SIGTERM);
    int status;
    waitpid(renderer, &status, 0);
    printf("%u frames into %u textures, %u came after the answer, %s\n", frames, textures, later, bad || status ? "WRONG" : "all right");
    return bad || status || later < frames / 2;
}
