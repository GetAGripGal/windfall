// SPDX-License-Identifier: MIT
// Argument encoders (argument_encoder.h) against what an Apple GPU said about the same lists, and against the encoders of a
// Metal device here: length, alignment, where values go, and the bytes that buffers leave. With no name that is the Mac's
// own GPU, which needs no card. Then kernels follow the addresses in such a buffer, and sample the textures. With the card's name it is the plug-in's encoder, on the card's buffers.
// clang -O2 -fno-objc-arc -framework Metal -framework Foundation -framework CoreGraphics test_arguments.m -o test_arguments
// test_arguments [part of the device's name]
#include "argument_encoder.h"

static int failed;
static void check(BOOL ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += !ok;
}

struct arg { NSUInteger index, type, length, block; };
enum { kMost = 12 };
static NSArray *list_of(const struct arg *a) { /* up to the first without a type */
    NSMutableArray *list = [NSMutableArray array];
    for (int i = 0; i < kMost && a[i].type; ++i) {
        MTLArgumentDescriptor *d = [MTLArgumentDescriptor argumentDescriptor];
        d.index = a[i].index;
        d.dataType = (MTLDataType)a[i].type;
        d.arrayLength = a[i].length;
        d.constantBlockAlignment = a[i].block;
        [list addObject:d];
    }
    return list;
}

/* The first two and their numbers are renderer/test/app_reflection.txt's, from Metal on macOS 15. at: of the values, in order */
static const struct { const char *name; struct arg a[kMost]; NSUInteger length, align, at[kMost]; } lists[] = {
    {"floats, buffers and textures", {{0, 3}, {1, 3}, {10, 60}, {20, 58}, {33, 60}, {34, 58}}, 40, 8, {0, 4}},
    {"vectors, matrices, arrays and a block",
     {{0, 58}, {2, 5}, {3, 53}, {4, 18, 3}, {8, 15}, {9, 3, 5}, {20, 58, 2}, {30, 45, 0, 64}, {31, 34}, {32, 20}},
     224, 16, {16, 32, 40, 64, 128, 192, 200, 208}},
    {"Blender's kernel parameters", {{0, 60, 100}}, 800, 8, {0}},
    {"Blender's textures and buffers", {{0, 60}, {1, 60}, {2, 60}}, 24, 8, {0}},
    {"one texture", {{0, 58}}, 8, 8, {0}},
};

static BOOL is_value(NSUInteger type) { return type != MTLDataTypeTexture && type != MTLDataTypePointer; }

/* Encodes a list's arguments: values by constantDataAtIndex:, each pointer to its own place in target, every third one nil */
static void encode(id<MTLArgumentEncoder> e, const struct arg *a, id<MTLBuffer> into, NSUInteger at, id<MTLBuffer> target) {
    [e setArgumentBuffer:into offset:at];
    for (int i = 0; i < kMost && a[i].type; ++i)
        for (NSUInteger k = 0; k < MAX(a[i].length, 1u); ++k) {
            const NSUInteger index = a[i].index + k;
            if (a[i].type == MTLDataTypePointer) [e setBuffer:index % 3 == 2 ? nil : target offset:index % 3 == 2 ? 0 : index * 256 atIndex:index];
            else if (a[i].type == MTLDataTypeTexture) [e setTexture:nil atIndex:index];
            else *(uint8_t *)[e constantDataAtIndex:index] = (uint8_t)(index + 1);
        }
}

/* Kernels that reach buffers only through the addresses in an argument buffer, and useResource: */
static NSString *const kSource = @"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct node { device node *next; uint value; uint pad; };\n"
    "struct args { device uint *out; constant uint *in; device atomic_uint *sum; device float4 *v; device node *list; };\n"
    "kernel void follow(constant args &a [[buffer(0)]], constant uint &add [[buffer(1)]], uint i [[thread_position_in_grid]]) {\n"
    "    a.out[i] = a.in[i] * 3 + add; atomic_fetch_add_explicit(a.sum + 1, i, memory_order_relaxed);\n"
    "    device float4 *v = a.v + i; v[0] = v[0].wzyx + float4(i); }\n"
    "kernel void choose(constant args &a [[buffer(0)]], device uint *own [[buffer(1)]], uint i [[thread_position_in_grid]]) {\n"
    "    device uint *to = i & 1 ? own : a.out; for (uint k = 0; k < i % 5; ++k) to += 2; to[i] = i + 1000; }\n"
    "kernel void walk(constant args &a [[buffer(0)]], device uint *own [[buffer(1)]], uint i [[thread_position_in_grid]]) {\n"
    "    uint sum = 0; for (device node *n = a.list + i % 4; n; n = n->next) sum += n->value; own[i] = sum; }\n";
/* Textures from lists in memory and samplers from a constant one, each thread its own, as Blender's Cycles has them */
static NSString *const kTextureSource = @"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct flat { texture2d<float, access::sample> tex; };\nstruct solid { texture3d<float, access::sample> tex; };\n"
    "struct lists { device flat *flats; device solid *solids; };\n"
    "constant constexpr array<sampler, 4> samplers = {sampler(address::repeat, filter::nearest), sampler(address::clamp_to_edge, filter::nearest),\n"
    "    sampler(address::clamp_to_zero, filter::nearest), sampler(address::repeat, filter::linear)};\n"
    "kernel void pick(constant lists &a [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]]) {\n"
    "    const uint t = i % 5, s = i / 5 % 4; const float x = (float(i / 20) + 0.3) / 25 - 0.5;\n"
    "    out[i * 3] = a.flats[t].tex.sample(samplers[s], float2(x, 0.375));\n"
    "    out[i * 3 + 1] = a.solids[t].tex.sample(samplers[s], float3(x, 0.375, 0.75));\n"
    "    out[i * 3 + 2] = float4(a.flats[t].tex.get_width(), a.solids[t].tex.get_depth(), a.flats[t].tex.read(uint2(i % 4, 2)).xy); }\n";
enum { kThreads = 1000 };
struct node { uint64_t next; uint32_t value, pad; };

static BOOL dispatch(id<MTLCommandQueue> q, id<MTLComputePipelineState> p, id<MTLBuffer> args, id<MTLBuffer> own,
                     const id<MTLResource> *used, NSUInteger count, MTLResourceUsage usage) {
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
    [e setComputePipelineState:p];
    [e setBuffer:args offset:0 atIndex:0];
    if (own) [e setBuffer:own offset:0 atIndex:1];
    else [e setBytes:&(uint32_t){7} length:4 atIndex:1];
    [e useResource:used[0] usage:MTLResourceUsageRead];
    [e useResources:used count:count usage:usage];
    [e dispatchThreads:MTLSizeMake(kThreads, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [e endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.error) printf("      %s\n", cb.error.description.UTF8String);
    return cb.status == MTLCommandBufferStatusCompleted;
}

static void run_kernels(id<MTLDevice> dev) {
    printf("Kernels that follow the addresses\n");
    NSError *err = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:kSource options:nil error:&err];
    id<MTLComputePipelineState> p[3] = {nil, nil, nil};
    NSString *const names[3] = {@"follow", @"choose", @"walk"};
    for (int i = 0; i < 3 && lib; ++i) p[i] = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:names[i]] error:&err];
    check(p[0] && p[1] && p[2], "they compile");
    if (!p[0] || !p[1] || !p[2]) return (void)printf("      %s\n", err.description.UTF8String);
    id<MTLCommandQueue> q = [dev newCommandQueue];
    const struct arg list[kMost] = {{0, 60, 5}};
    WindfallArgumentEncoder *e = new_argument_encoder(dev, list_of(list));
    id<MTLBuffer> args = [dev newBufferWithLength:e.encodedLength options:MTLResourceStorageModeShared];
    id<MTLBuffer> b[5]; /* out, in, sum, v, list */
    const NSUInteger offset[5] = {16, 4, 0, 16, 0};
    [e setArgumentBuffer:args offset:0];
    for (int i = 0; i < 5; ++i) {
        b[i] = [dev newBufferWithLength:(kThreads + 16) * 16 options:MTLResourceStorageModeShared];
        [e setBuffer:b[i] offset:offset[i] atIndex:(NSUInteger)i];
    }
    uint32_t *out = (uint32_t *)b[0].contents + 4, *in = (uint32_t *)b[1].contents + 1, *sum = b[2].contents;
    float *v = (float *)b[3].contents + 4;
    for (uint32_t round = 0; round < 3; ++round) { /* the CPU changes what only an address leads to */
        for (uint32_t i = 0; i < kThreads; ++i) {
            in[i] = i * i + round;
            for (uint32_t k = 0; k < 4; ++k) v[i * 4 + k] = (float)(k + round);
        }
        sum[1] = round;
        const BOOL ran = dispatch(q, p[0], args, nil, (const id<MTLResource> *)b, 5, MTLResourceUsageRead | MTLResourceUsageWrite);
        uint32_t wrong = 0;
        for (uint32_t i = 0; i < kThreads; ++i) {
            wrong += out[i] != (i * i + round) * 3 + 7;
            for (uint32_t k = 0; k < 4; ++k) wrong += v[i * 4 + k] != (float)(3 - k + round + i);
        }
        if (wrong) printf("      %u wrong\n", wrong);
        check(ran && !wrong && sum[1] == round + kThreads * (kThreads - 1) / 2, "buffers read, written and counted in by address");
    }
    id<MTLBuffer> own = [dev newBufferWithLength:(kThreads + 16) * 4 options:MTLResourceStorageModeShared];
    uint32_t wrong = 0;
    memset(out, 0, kThreads * 4);
    BOOL ran = dispatch(q, p[1], args, own, (const id<MTLResource> *)b, 5, MTLResourceUsageRead | MTLResourceUsageWrite);
    static uint32_t want[2][kThreads + 16];
    for (uint32_t i = 0; i < kThreads; ++i) want[i & 1][i + i % 5 * 2] = 1; /* several threads can store to one place */
    for (uint32_t i = 0; i < kThreads + 8; ++i) {
        const uint32_t got[2] = {out[i], ((uint32_t *)own.contents)[i]};
        for (uint32_t k = 0; k < 2; ++k) {
            const uint32_t by = got[k] - 1000;
            if (i < kThreads || want[k][i]) wrong += want[k][i] ? by >= kThreads || (by & 1) != k || by + by % 5 * 2 != i : got[k] != 0;
        }
    }
    check(ran && !wrong, "an address or the kernel's own buffer, whichever a thread picks");

    /* the plug-in says tier 1, since its argument buffers hold no samplers yet */
    if (dev.argumentBuffersSupport < MTLArgumentBuffersTier2 && strcmp(object_getClassName(dev), "WindfallDevice")) return (void)printf("      no addresses inside buffers on this device\n");
    struct node *n = b[4].contents;
    for (uint32_t i = 0; i < 100; ++i) n[i] = (struct node){i + 4 < 100 ? b[4].gpuAddress + (i + 4) * sizeof *n : 0, i, 0};
    ran = dispatch(q, p[2], args, own, (const id<MTLResource> *)b, 5, MTLResourceUsageRead | MTLResourceUsageWrite);
    wrong = 0;
    for (uint32_t i = 0; i < kThreads; ++i) {
        uint32_t s = 0;
        for (uint32_t k = i % 4; k < 100; k += 4) s += k;
        wrong += ((uint32_t *)own.contents)[i] != s;
    }
    check(ran && !wrong, "linked lists");
}

/* Red of texel x in row 1 of texture t (plane 1 of a 3D one), of 255; the widths differ */
enum { kTextures = 5, kHeight = 4, kDepth = 2 };
static uint32_t texel(uint32_t t, uint32_t x, BOOL solid) { return 20 + t * 40 + x * 7 + (solid ? 3 : 0); }
static float sampled(uint32_t t, uint32_t s, float at, BOOL solid) {
    const int n = 4 + (int)t;
    const float u = at * (float)n - (s == 3 ? 0.5f : 0);
    const int i = (int)__builtin_floorf(u);
    if (s == 1) return (float)texel(t, (uint32_t)(i < 0 ? 0 : i >= n ? n - 1 : i), solid) / 255;
    if (s == 2) return i < 0 || i >= n ? 0 : (float)texel(t, (uint32_t)i, solid) / 255;
    const float a = (float)texel(t, (uint32_t)((i + 4 * n) % n), solid), b = (float)texel(t, (uint32_t)((i + 1 + 4 * n) % n), solid);
    return (s == 3 ? a + (b - a) * (u - (float)i) : a) / 255;
}
static void run_textures(id<MTLDevice> dev) {
    printf("Textures from memory\n");
    if (dev.argumentBuffersSupport < MTLArgumentBuffersTier2 && strcmp(object_getClassName(dev), "WindfallDevice")) return (void)printf("      no lists of textures on this device\n");
    NSError *err = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:kTextureSource options:nil error:&err];
    id<MTLComputePipelineState> p = lib ? [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"pick"] error:&err] : nil;
    check(p != nil, "the kernel compiles");
    if (!p) return (void)printf("      %s\n", err.description.UTF8String);
    const struct arg one[kMost] = {{0, 58}}, two[kMost] = {{0, 60, 2}};
    WindfallArgumentEncoder *e = new_argument_encoder(dev, list_of(one)), *lists2 = new_argument_encoder(dev, list_of(two));
    id<MTLArgumentEncoder> theirs = [dev newArgumentEncoderWithArguments:list_of(one)];
    id<MTLBuffer> list[2], again = [dev newBufferWithLength:kTextures * 8 options:MTLResourceStorageModeShared];
    id<MTLBuffer> args = [dev newBufferWithLength:16 options:MTLResourceStorageModeShared];
    id<MTLResource> used[2 + 2 * kTextures];
    int same = 1;
    [lists2 setArgumentBuffer:args offset:0];
    for (uint32_t k = 0; k < 2; ++k) {
        used[k] = list[k] = [dev newBufferWithLength:kTextures * 8 options:MTLResourceStorageModeShared];
        [lists2 setBuffer:list[k] offset:0 atIndex:k];
        for (uint32_t t = 0; t < kTextures; ++t) {
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:4 + t height:kHeight mipmapped:NO];
            if (k) {
                d.textureType = MTLTextureType3D;
                d.depth = kDepth;
            }
            id<MTLTexture> tex = [dev newTextureWithDescriptor:d];
            uint8_t texels[kDepth][kHeight][4 + kTextures][4];
            for (uint32_t z = 0; z < kDepth; ++z)
                for (uint32_t y = 0; y < kHeight; ++y)
                    for (uint32_t x = 0; x < 4 + t; ++x) {
                        uint8_t *c = texels[z][y][x];
                        c[0] = (uint8_t)(y == 1 && z == k ? texel(t, x, k) : 0);
                        c[1] = (uint8_t)(y * 9 + x);
                        c[2] = 0;
                        c[3] = 255;
                    }
            for (uint32_t z = 0; z < (k ? kDepth : 1u); ++z)
                [tex replaceRegion:MTLRegionMake3D(0, 0, z, 4 + t, kHeight, 1) mipmapLevel:0 slice:0 withBytes:texels[z] bytesPerRow:sizeof texels[0][0] bytesPerImage:sizeof texels[0]];
            used[2 + k * kTextures + t] = tex;
            [e setArgumentBuffer:list[k] offset:t * 8];
            [e setTexture:tex atIndex:0];
            [theirs setArgumentBuffer:again offset:t * 8];
            [theirs setTexture:tex atIndex:0];
        }
        same &= !memcmp(list[k].contents, again.contents, kTextures * 8) && *(uint64_t *)list[k].contents;
    }
    check(same, "the same bytes as the device's encoder");
    id<MTLBuffer> own = [dev newBufferWithLength:kThreads * 48 options:MTLResourceStorageModeShared];
    const BOOL ran = dispatch([dev newCommandQueue], p, args, own, used, 2 + 2 * kTextures, MTLResourceUsageRead);
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < kThreads; ++i) {
        const float(*o)[4] = (const float(*)[4])own.contents + i * 3, x = ((float)(i / 20) + 0.3f) / 25 - 0.5f;
        const uint32_t t = i % 5, s = i / 5 % 4;
        const float want[6] = {sampled(t, s, x, NO), sampled(t, s, x, YES), (float)(4 + t), kDepth, 0, (float)(18 + i % 4) / 255};
        const float got[6] = {o[0][0], o[1][0], o[2][0], o[2][1], o[2][2], o[2][3]};
        for (int k = 0; k < 6; ++k)
            if (!(__builtin_fabsf(got[k] - want[k]) <= 0.003f) && wrong++ < 16) printf("      thread %u, value %d: %f, not %f\n", i, k, (double)got[k], (double)want[k]);
    }
    check(ran && !wrong, "each thread samples its own texture with its own sampler");
}

int main(int argc, char **argv) {
    @autoreleasepool {
        id<MTLDevice> dev = nil;
        if (argc < 2) dev = MTLCreateSystemDefaultDevice();
        for (id<MTLDevice> d in argc < 2 ? @[] : MTLCopyAllDevices())
            if (strstr(d.name.UTF8String, argv[1])) dev = d;
        if (!dev) return printf("no such device\n"), 2;
        printf("%s\n", dev.name.UTF8String);
        id<MTLBuffer> target = [dev newBufferWithLength:65536 options:MTLResourceStorageModeShared];
        const NSUInteger start = 256;
        for (size_t l = 0; l < sizeof lists / sizeof *lists; ++l) {
            const struct arg *a = lists[l].a;
            NSArray *list = list_of(a);
            printf("%s\n", lists[l].name);
            WindfallArgumentEncoder *ours = new_argument_encoder(dev, list);
            id<MTLArgumentEncoder> theirs = [dev newArgumentEncoderWithArguments:list];
            check(ours && ours.encodedLength == lists[l].length && ours.alignment == lists[l].align, "length and alignment, as expected");
            printf("      the device says %lu and %lu\n", (unsigned long)theirs.encodedLength, (unsigned long)theirs.alignment);
            check(theirs && ours.encodedLength == theirs.encodedLength && ours.alignment == theirs.alignment, "and as the device's");
            if (!ours || !theirs || ours.encodedLength != theirs.encodedLength) continue;

            id<MTLBuffer> b[2];
            for (int i = 0; i < 2; ++i) {
                b[i] = [dev newBufferWithLength:start + ours.encodedLength + 64 options:MTLResourceStorageModeShared];
                memset(b[i].contents, 0xcc, b[i].length);
                encode(i ? theirs : (id)ours, a, b[i], start, target);
            }
            [ours setArgumentBuffer:b[0] offset:start];
            int wrong = 0;
            for (int i = 0, v = 0; i < kMost && a[i].type; ++i)
                if (is_value(a[i].type)) wrong += (uint8_t *)[ours constantDataAtIndex:a[i].index] - (uint8_t *)b[0].contents != (long)(start + lists[l].at[v++]);
            check(!wrong, "where the values go");
            for (NSUInteger i = 0; i < b[0].length; ++i) {
                const uint8_t x = ((uint8_t *)b[0].contents)[i], y = ((uint8_t *)b[1].contents)[i];
                if (x != y && wrong++ < 16) printf("      byte %lu: %02x, the device's %02x\n", (unsigned long)i, x, y);
            }
            check(!wrong, "the same bytes as the device's encoder");
            const uint64_t *p = (const uint64_t *)((const uint8_t *)b[0].contents + start);
            if (a[0].type == MTLDataTypePointer) {
                check(p[0] == target.gpuAddress && p[1] == target.gpuAddress + 256 && !p[2], "addresses with their offsets, 0 for nil");
                [ours setArgumentBuffer:b[0] startOffset:start arrayElement:1]; /* lies past the end, all but the first 64 bytes */
                uint8_t before[64];
                const uint8_t *tail = (const uint8_t *)b[0].contents + start + ours.encodedLength;
                memcpy(before, tail, sizeof before);
                [ours setBuffer:target offset:0 atIndex:0];
                check(!memcmp(tail, &(uint64_t){target.gpuAddress}, 8) && !memcmp(tail + 8, before + 8, 56), "the next element of an array of them");
            }
        }
        /* refused */
        const struct arg twice[kMost] = {{0, 60, 4}, {3, 60}}, structure[kMost] = {{0, 1}}, block[kMost] = {{0, 3, 0, 48}};
        check(!new_argument_encoder(dev, list_of(twice)), "two arguments with one index: none");
        check(!new_argument_encoder(dev, list_of(structure)), "a structure: none");
        check(!new_argument_encoder(dev, list_of(block)), "a block aligned to 48 bytes: none");
        WindfallArgumentEncoder *e = new_argument_encoder(dev, list_of(lists[0].a));
        id<MTLBuffer> small = [dev newBufferWithLength:16 options:MTLResourceStorageModeShared];
        memset(small.contents, 0xcc, 16);
        [e setArgumentBuffer:small offset:0];
        [e setBuffer:target offset:0 atIndex:33]; /* past its end */
        [e setBuffer:target offset:0 atIndex:0];  /* a float */
        [e setBuffer:target offset:0 atIndex:5];  /* nothing */
        int touched = 0;
        for (int i = 0; i < 16; ++i) touched += ((uint8_t *)small.contents)[i] != 0xcc;
        check(!touched && ![e constantDataAtIndex:10], "wrong places are left alone");
        [e setArgumentBuffer:[dev newBufferWithLength:64 options:MTLResourceStorageModePrivate] offset:0];
        [e setBuffer:target offset:0 atIndex:10];
        check(![e constantDataAtIndex:0], "a private argument buffer is left alone");
        run_kernels(dev);
        run_textures(dev);
        printf("%d failed\n", failed);
    }
    return failed != 0;
}
