// SPDX-License-Identifier: GPL-3.0-or-later
// test_app_quiet [SEED [SECONDS]]: a kernel reads words of a 48 MB and a 6 MB shared buffer that nobody changes for up to
// 200 frames; then one word changes, through a pointer from long ago. Does the next command buffer see it, and all later ones?
// It reads them bound, named in an argument buffer, through a pointer in memory, set by an argument encoder, or in a visible function; in some frames
// the app only declares them (useResource:). Frames overlap, three command buffers each, so that a renderer that looks for changes early does it while the app writes.
#import <Metal/Metal.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
static uint32_t x;
static uint32_t rnd(uint32_t n) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x % n; }
static NSString *const src = @"#include <metal_stdlib>\nusing namespace metal;"
    "kernel void get(const device uint *b [[buffer(0)]], const device uint *at [[buffer(1)]], device uint *o [[buffer(2)]],"
    " uint i [[thread_position_in_grid]]) { o[i] = b[at[i]]; }"
    "struct Set { const device uint *b; };"
    "kernel void member(constant Set &s [[buffer(0)]], const device uint *at [[buffer(1)]], device uint *o [[buffer(2)]],"
    " uint i [[thread_position_in_grid]]) { o[i] = s.b[at[i]]; }"
    "kernel void pointer(const device Set *s [[buffer(0)]], const device uint *at [[buffer(1)]], device uint *o [[buffer(2)]],"
    " constant uint &k [[buffer(3)]], uint i [[thread_position_in_grid]]) { o[i] = s[k + (at[i] >> 31)].b[at[i]]; }"
    "[[visible]] uint fetch(const device Set *s, uint k, uint at) { return s[k].b[at]; }"
    "kernel void table(visible_function_table<uint(const device Set *, uint, uint)> t [[buffer(4)]],"
    " const device Set *s [[buffer(0)]], const device uint *at [[buffer(1)]], device uint *o [[buffer(2)]],"
    " constant uint &k [[buffer(3)]], uint i [[thread_position_in_grid]]) { o[i] = t[at[i] >> 31](s, k, at[i]); }"
    "kernel void put(device uint *b [[buffer(0)]], constant uint2 &w [[buffer(1)]]) { b[w.x] = w.y; }";
enum { PROBES = 64, FRAMES = 3, WAYS = 6, READS = 6 };
static const char *const ways[WAYS] = {"the main thread", "a second thread", "read()", "the CPU between two commits", "a kernel", "a blit"};
static const char *const reads[READS] = {"bound", "named in an argument buffer", "through a pointer in memory", "set by an argument encoder", "read in a visible function", "only declared"};
static struct { pthread_mutex_t lock; pthread_cond_t go, done; uint32_t *to, value; } other = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, NULL, 0};
static void *second(void *unused) {
    (void)unused;
    pthread_mutex_lock(&other.lock);
    for (;;) {
        while (!other.to) pthread_cond_wait(&other.go, &other.lock);
        *other.to = other.value;
        other.to = NULL;
        pthread_cond_signal(&other.done);
    }
    return NULL;
}
static void write_second(uint32_t *to, uint32_t value) {
    pthread_mutex_lock(&other.lock);
    other.to = to, other.value = value;
    pthread_cond_signal(&other.go);
    while (other.to) pthread_cond_wait(&other.done, &other.lock);
    pthread_mutex_unlock(&other.lock);
}
static int fds[2];
static int change(int how, uint32_t *to, uint32_t v) {
    if (how == 0) *to = v;
    if (how == 1) write_second(to, v);
    return how != 2 || (write(fds[1], &v, 4) == 4 && read(fds[0], to, 4) == 4);
}
int main(int argc, char **argv) {
    @autoreleasepool {
        const uint32_t seed = argc > 1 ? (uint32_t)atoi(argv[1]) : 1;
        const double seconds = argc > 2 ? atof(argv[2]) : 12;
        x = seed * 2654435761u | 1;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        printf("device: %s\n", d.name.UTF8String);
        NSError *e = nil;
        id<MTLLibrary> l = [d newLibraryWithSource:src options:nil error:&e];
        id<MTLComputePipelineState> get = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"get"] error:&e] : nil;
        id<MTLComputePipelineState> put = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"put"] error:&e] : nil;
        id<MTLFunction> named = [l newFunctionWithName:@"member"];
        id<MTLComputePipelineState> member = l ? [d newComputePipelineStateWithFunction:named error:&e] : nil;
        id<MTLComputePipelineState> pointer = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"pointer"] error:&e] : nil;
        id<MTLFunction> fetch = [l newFunctionWithName:@"fetch"];
        MTLComputePipelineDescriptor *td = [MTLComputePipelineDescriptor new];
        td.computeFunction = [l newFunctionWithName:@"table"];
        td.linkedFunctions = [MTLLinkedFunctions linkedFunctions];
        if (fetch) td.linkedFunctions.functions = @[fetch];
        id<MTLComputePipelineState> table = fetch ? [d newComputePipelineStateWithDescriptor:td options:0 reflection:nil error:&e] : nil;
        if (!get || !put || !member || !pointer || !table) return printf("FAIL no pipeline: %s\n", e.description.UTF8String), 1;
        id<MTLCommandQueue> q = [d newCommandQueue];
        const uint32_t words[2] = {12u << 20, 3u << 19};
        id<MTLBuffer> b[2], at[FRAMES][2], out[FRAMES][2];
        uint32_t *p[2], *m[2];
        for (int k = 0; k < 2; k++) {
            b[k] = [d newBufferWithLength:words[k] * 4ul options:MTLResourceStorageModeShared];
            p[k] = b[k].contents, m[k] = malloc(words[k] * 4ul);
            for (uint32_t i = 0; i < words[k]; i++) p[k][i] = m[k][i] = rnd(~0u);
            for (int f = 0; f < FRAMES; f++) at[f][k] = [d newBufferWithLength:PROBES * 4 options:0], out[f][k] = [d newBufferWithLength:PROBES * 4 options:0];
        }
        id<MTLArgumentEncoder> encoder = [named newArgumentEncoderWithBufferIndex:0];
        id<MTLBuffer> addresses = [d newBufferWithLength:64 options:0], encoded[2];
        for (int k = 0; k < 2; k++) {
            ((uint64_t *)addresses.contents)[2 * k] = b[k].gpuAddress; /* 16 bytes apart: an offset for a constant */
            encoded[k] = [d newBufferWithLength:MAX(encoder.encodedLength, 16ul) options:0];
            [encoder setArgumentBuffer:encoded[k] offset:0];
            [encoder setBuffer:b[k] offset:0 atIndex:0];
        }
        MTLVisibleFunctionTableDescriptor *vd = [MTLVisibleFunctionTableDescriptor visibleFunctionTableDescriptor];
        vd.functionCount = 1;
        id<MTLVisibleFunctionTable> functions = [table newVisibleFunctionTableWithDescriptor:vd];
        [functions setFunction:[table functionHandleWithFunction:fetch] atIndex:0];
        pthread_t t;
        pthread_create(&t, NULL, second, NULL);
        if (pipe(fds)) return 1;
        uint32_t want[FRAMES][2][PROBES], recent[2][16] = {{0}};
        int wrong[WAYS] = {0}, changes[WAYS] = {0}, last = 0, way[FRAMES] = {0}, how_read[FRAMES][2] = {{0}}, missed[READS] = {0}, times[READS] = {0};
        long frames = 0;
        id<MTLCommandBuffer> flying[FRAMES] = {nil};
        uint32_t quiet = 30;
        const double begun = CFAbsoluteTimeGetCurrent();
        for (long n = 0; CFAbsoluteTimeGetCurrent() - begun < seconds || n % FRAMES; n++) {
            @autoreleasepool {
                const int f = (int)(n % FRAMES);
                if (flying[f]) {
                    [flying[f] waitUntilCompleted];
                    if (flying[f].error) return printf("FAIL %s\n", flying[f].error.description.UTF8String), 1;
                    for (int k = 0; k < 2; k++) {
                        const uint32_t *o = out[f][k].contents;
                        for (int i = 0; i < PROBES && how_read[f][k] < READS - 1; i++) if (o[i] != want[f][k][i]) wrong[way[f]]++, missed[how_read[f][k]]++;
                    }
                    [flying[f] release];
                    flying[f] = nil;
                }
                int now = -1, k = 0;
                uint32_t a = 0, v = 0;
                if (!quiet--) {
                    now = (int)rnd(WAYS), k = (int)rnd(2), a = rnd(words[k]), v = rnd(~0u);
                    quiet = rnd(4) ? rnd(12) : rnd(200);
                    changes[now]++, last = now;
                    memmove(recent[k] + 1, recent[k], 15 * 4), recent[k][0] = a;
                    /* what earlier frames still read is theirs until they are done: only words that they don't probe */
                    for (int g = 0; g < FRAMES; g++) if (flying[g]) { const uint32_t *i = at[g][k].contents; for (int j = 0; j < PROBES; j++) if (i[j] == a) [flying[g] waitUntilCompleted]; }
                }
                const int how = now == 3 ? (int)rnd(3) : now;
                if (now >= 0 && now < 3 && !change(how, p[k] + a, v)) return printf("FAIL read() into the buffer\n"), 1;
                id<MTLCommandBuffer> cb = [q commandBuffer]; /* nothing to do with them, as in a game */
                id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder];
                [bl fillBuffer:out[f][0] range:NSMakeRange(0, PROBES * 4) value:0xee];
                [bl endEncoding];
                [cb commit];
                if (now == 3) { /* late, when an early look for this frame has seen that page already */
                    usleep(rnd(6000));
                    if (!change(how, p[k] + a, v)) return printf("FAIL read() into the buffer\n"), 1;
                }
                cb = [q commandBuffer];
                if (now == 4) {
                    const uint32_t w[2] = {a, v};
                    id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
                    [en setComputePipelineState:put];
                    [en setBuffer:b[k] offset:0 atIndex:0];
                    [en setBytes:w length:8 atIndex:1];
                    [en dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
                    [en endEncoding];
                } else if (now == 5) {
                    bl = [cb blitCommandEncoder];
                    [bl copyFromBuffer:[d newBufferWithBytes:&v length:4 options:0] sourceOffset:0 toBuffer:b[k] destinationOffset:a * 4ul size:4];
                    [bl endEncoding];
                }
                [cb commit];
                if (now >= 0) m[k][a] = v;
                cb = [q commandBuffer];
                for (int j = 0; j < 2; j++) {
                    uint32_t *i = at[f][j].contents;
                    for (int g = 0; g < PROBES; g++) i[g] = g < 16 ? recent[j][g] : rnd(words[j]), want[f][j][g] = m[j][i[g]];
                    id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
                    const int how_now = how_read[f][j] = (int)rnd(READS);
                    times[how_now]++;
                    if (how_now) [en useResource:b[j] usage:MTLResourceUsageRead];
                    if (how_now == READS - 1) { /* the next frame that reads it has to see all of the changes until then */
                        [en endEncoding];
                        continue;
                    }
                    [en setComputePipelineState:how_now == 0 ? get : how_now == 2 ? pointer : how_now == 4 ? table : member];
                    if (how_now == 0) [en setBuffer:b[j] offset:0 atIndex:0];
                    if (how_now == 1) [en setBuffer:addresses offset:16 * j atIndex:0];
                    if (how_now == 4) [en setVisibleFunctionTable:functions atBufferIndex:4];
                    if (how_now == 2 || how_now == 4) [en setBuffer:addresses offset:0 atIndex:0], [en setBytes:&(uint32_t){2 * j} length:4 atIndex:3];
                    if (how_now == 3) [en setBuffer:encoded[j] offset:0 atIndex:0];
                    [en setBuffer:at[f][j] offset:0 atIndex:1];
                    [en setBuffer:out[f][j] offset:0 atIndex:2];
                    [en dispatchThreads:MTLSizeMake(PROBES, 1, 1) threadsPerThreadgroup:MTLSizeMake(PROBES, 1, 1)];
                    [en endEncoding];
                }
                way[f] = last;
                [cb commit];
                flying[f] = [cb retain];
                frames++;
            }
        }
        int bad = 0;
        for (int f = 0; f < FRAMES; f++) if (flying[f]) {
            [flying[f] waitUntilCompleted];
            for (int k = 0; k < 2; k++) for (int i = 0; i < PROBES && how_read[f][k] < READS - 1; i++) wrong[way[f]] += ((uint32_t *)out[f][k].contents)[i] != want[f][k][i];
        }
        [q release];
        for (int k = 0; k < 2; k++) for (uint32_t i = 0; i < words[k]; i++) bad += p[k][i] != m[k][i];
        for (int w = 0; w < WAYS; w++) printf("%s a word changed by %s: %d words wrong after %d changes\n", wrong[w] || !changes[w] ? "FAIL" : "PASS", ways[w], wrong[w], changes[w]);
        for (int w = 0; w < READS - 1; w++) printf("%s a buffer %s: %d words wrong in %d reads\n", missed[w] || !times[w] ? "FAIL" : "PASS", reads[w], missed[w], times[w]);
        printf("%s the app's own side at the end: %d words wrong\n%ld frames, %.2f ms each\n", bad ? "FAIL" : "PASS", bad, frames, (CFAbsoluteTimeGetCurrent() - begun) * 1000 / (double)frames);
        return 0;
    }
}
