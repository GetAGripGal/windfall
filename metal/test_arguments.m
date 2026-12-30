// SPDX-License-Identifier: MIT
// Argument encoders (argument_encoder.h) against what an Apple GPU said about the same lists, and against the encoders of a
// Metal device here: length, alignment, where values go, and the bytes that buffers leave. With no name that is the Mac's
// own GPU, which needs no card. With the card's name it is the plug-in's encoder, on the card's buffers.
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
        d.access = MTLArgumentAccessReadOnly;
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
        printf("%d failed\n", failed);
    }
    return failed != 0;
}
