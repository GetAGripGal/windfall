// SPDX-License-Identifier: MIT
// test_gl_depth [soft]: OpenGL reads back depth after drawing, as Chess does under the mouse: one pixel and all, with and without stencil and antialiasing.
// "soft": Apple's software renderer. clang -O2 -framework Foundation -framework OpenGL test_gl_depth.m -o test_gl_depth
#define GL_SILENCE_DEPRECATION 1
#import <Foundation/Foundation.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl.h>
#import <OpenGL/glext.h>
#define N 256
static int fails;
static GLuint target(GLenum depth, int samples, GLuint *rb) {
    GLuint fb;
    glGenFramebuffersEXT(1, &fb); glGenRenderbuffersEXT(2, rb); glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    for (int i = 0; i < 2; i++) {
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb[i]);
        GLenum f = i ? depth : GL_RGBA8;
        if (samples) glRenderbufferStorageMultisampleEXT(GL_RENDERBUFFER_EXT, samples, f, N, N); else glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, f, N, N);
    }
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_RENDERBUFFER_EXT, rb[0]);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[1]);
    if (depth == GL_DEPTH24_STENCIL8_EXT || depth == GL_DEPTH32F_STENCIL8) glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[1]);
    return fb;
}
static float want(int x, int y) { return x < N / 2 ? (y < N / 2 ? .25f : .5f) : (y < N / 2 ? .75f : 1.f); } /* the last quarter keeps the clear */
static void scene(void) {
    glViewport(0, 0, N, N); glMatrixMode(GL_PROJECTION); glLoadIdentity(); glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(1); glClearDepth(1); glClearColor(0, 0, 0, 1); glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    for (int q = 0; q < 3; q++) {
        float x = q == 2 ? 0 : -1, y = q == 1 ? 0 : -1, z = want(q == 2 ? N - 1 : 0, q == 1 ? N - 1 : 0) * 2 - 1;
        glColor4f(1, 1, 1, 1); glBegin(GL_QUADS); glVertex3f(x, y, z); glVertex3f(x + 1, y, z); glVertex3f(x + 1, y + 1, z); glVertex3f(x, y + 1, z); glEnd();
    }
}
static void check(const char *what, int nr, const float *p, int bad) { fails += bad != 0; printf("%s  %-34s %d of %d wrong; the four parts: %g %g %g %g, GL error 0x%x\n", bad ? "FAIL" : "PASS", what, bad, nr, p[0], p[1], p[2], p[3], glGetError()); }
int main(int c, char **v) { @autoreleasepool {
    setvbuf(stdout, 0, _IOLBF, 0); alarm(50); BOOL soft = c > 1 && !strcmp(v[1], "soft");
    CGLPixelFormatAttribute at[] = {kCGLPFAColorSize, 24, kCGLPFADepthSize, 24, kCGLPFAAllowOfflineRenderers, soft ? kCGLPFARendererID : 0, soft ? 0x1020400 : 0, 0};
    CGLPixelFormatObj pf; GLint np; CGLContextObj cx;
    if (CGLChoosePixelFormat(at, &pf, &np) || CGLCreateContext(pf, 0, &cx)) return puts("no context"), 1;
    CGLSetCurrentContext(cx); printf("%s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    static const struct { const char *n; GLenum f; } k[] = {{"depth 24", GL_DEPTH_COMPONENT24}, {"depth 24 + stencil", GL_DEPTH24_STENCIL8_EXT}, {"depth 32F", GL_DEPTH_COMPONENT32F}, {"depth 32F + stencil", GL_DEPTH32F_STENCIL8}};
    for (int i = 0; i < 4; i++) for (int s = 0; s <= 4; s += 4) for (int turn = 0; turn < 2; turn++) {
        GLuint rb[4], fb = target(k[i].f, s, rb), one = 0;
        if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) { printf("SKIP  %s, %d samples: no framebuffer\n", k[i].n, s); continue; }
        scene();
        if (s) { one = target(k[i].f, 0, rb + 2); glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, fb); glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, one);
            glBlitFramebufferEXT(0, 0, N, N, 0, 0, N, N, turn ? GL_DEPTH_BUFFER_BIT : GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT, GL_NEAREST); glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, one); }
        char what[80]; float p[4]; int bad = 0; static float all[N * N];
        for (int q = 0; q < 4; q++) { int x = q & 1 ? 3 * N / 4 : N / 4, y = q & 2 ? 3 * N / 4 : N / 4; p[q] = -1; glReadPixels(x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, p + q); bad += fabsf(p[q] - want(x, y)) > 1e-3f; }
        snprintf(what, sizeof what, "%s, %d samples, one pixel", k[i].n, s); check(what, 4, p, bad);
        memset(all, 0xff, sizeof all); glReadPixels(0, 0, N, N, GL_DEPTH_COMPONENT, GL_FLOAT, all); bad = 0;
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) if (abs(x - N / 2) > 1 && abs(y - N / 2) > 1) bad += !(fabsf(all[y * N + x] - want(x, y)) <= 1e-3f);
        for (int q = 0; q < 4; q++) p[q] = all[(q & 2 ? 3 * N / 4 : N / 4) * N + (q & 1 ? 3 * N / 4 : N / 4)];
        snprintf(what, sizeof what, "%s, %d samples, all pixels", k[i].n, s); check(what, N * N, p, bad);
    }
    printf("%d failed\n", fails); return fails != 0; } }
