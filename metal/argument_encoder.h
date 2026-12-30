// SPDX-License-Identifier: MIT
/* Argument encoders made from a list of MTLArgumentDescriptor (newArgumentEncoderWithArguments:), as Blender's Cycles uses
 * them. Included by device.m, and by test_arguments.m, which compares them with those of the Mac's own GPU.
 *
 * An encoder writes where the CPU sees the argument buffer. A buffer in it is its gpuAddress and the offset, a texture its
 * gpuResourceID, eight bytes each, and values lie as in a structure: the arguments in the order of their indices, each at the next place aligned for it. */
#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <objc/runtime.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* MTLDataType, the ones used by name here */
enum { WfDataTexture = 58, WfDataSampler = 59, WfDataPointer = 60 };

struct wf_argument {
    uint64_t index, count; /* an array takes count indices from index on; 1 for anything else */
    uint32_t type, size, align; /* of one element */
    uint64_t block; /* constantBlockAlignment */
    uint64_t offset;
};

/* Bytes and alignment of one value of an MTLDataType. 0: a type that can't be in a list (a structure, or unknown). */
static uint32_t wf_argument_size(uint64_t type, uint32_t *align) {
    /* scalars, each followed by its vectors of 2, 3 and 4 */
    static const struct { uint8_t first, bytes; } scalars[] = {
        {3, 4} /* float */, {16, 2} /* half */, {29, 4} /* int */, {33, 4} /* uint */, {37, 2} /* short */, {41, 2} /* ushort */,
        {45, 1} /* char */, {49, 1} /* uchar */, {53, 1} /* bool */, {81, 8} /* long */, {85, 8} /* ulong */, {121, 2} /* bfloat */,
    };
    for (size_t i = 0; i < sizeof scalars / sizeof *scalars; ++i) {
        if (type < scalars[i].first || type > scalars[i].first + 3u) continue;
        const uint32_t n = (uint32_t)type - scalars[i].first + 1;
        return *align = scalars[i].bytes * (n == 3 ? 4 : n);
    }
    /* float2x2, 2x3, 2x4, 3x2 and so on to 4x4, then the same of half: columns, each a vector */
    if ((type >= 7 && type <= 15) || (type >= 20 && type <= 28)) {
        const uint32_t half = type >= 20, m = (uint32_t)type - (half ? 20 : 7), rows = m % 3 + 2;
        *align = (half ? 2 : 4) * (rows == 3 ? 4 : rows);
        return *align * (m / 3 + 2);
    }
    /* texture, sampler, pointer; pipeline states and indirect command buffers; function tables and acceleration structures */
    if ((type >= WfDataTexture && type <= WfDataPointer) || (type >= 78 && type <= 80) || (type >= 115 && type <= 118))
        return *align = 8;
    return 0;
}

/* Sorts the arguments by index and places them. 0 if a type isn't known, two of them overlap or the whole is absurdly large. */
static int wf_argument_layout(struct wf_argument *a, size_t n, uint64_t *length, uint64_t *align) {
    uint64_t at = 0;
    *align = 8;
    for (size_t i = 1; i < n; ++i)
        for (size_t k = i; k && a[k].index < a[k - 1].index; --k) {
            const struct wf_argument t = a[k];
            a[k] = a[k - 1];
            a[k - 1] = t;
        }
    for (size_t i = 0; i < n; ++i) {
        if (!a[i].count) a[i].count = 1;
        if (!(a[i].size = wf_argument_size(a[i].type, &a[i].align))) return 0;
        if (i && a[i].index - a[i - 1].index < a[i - 1].count) return 0;
        if (a[i].count > UINT32_MAX || a[i].block > UINT32_MAX || (a[i].block & (a[i].block - 1))) return 0;
        const uint64_t to = a[i].block > a[i].align ? a[i].block : a[i].align;
        a[i].offset = at = (at + to - 1) & ~(to - 1);
        at += a[i].size * a[i].count;
        if (at > UINT32_MAX) return 0;
        if (a[i].align > *align) *align = a[i].align; /* a block's own alignment doesn't count */
    }
    *length = (at + *align - 1) & ~(*align - 1);
    return 1;
}

@interface WindfallArgumentEncoder : NSObject {
@public
    id _device;
    NSString *_label;
    struct wf_argument *_arguments;
    size_t _count;
    uint64_t _length, _alignment;
    id _buffer;      /* retained: the argument buffer, encoded from _start on */
    uint8_t *_bytes; /* its -contents */
    uint64_t _start;
}
@end

@implementation WindfallArgumentEncoder
- (void)dealloc {
    free(_arguments);
    [_buffer release];
    [_label release];
    [_device release];
    [super dealloc];
}
- (BOOL)conformsToProtocol:(Protocol *)p {
    if (!strcmp(protocol_getName(p), "MTLArgumentEncoder")) return YES;
    return [super conformsToProtocol:p];
}
- (id)device { return _device; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label {
    NSString *old = _label;
    _label = [label copy];
    [old release];
}
- (NSUInteger)encodedLength { return (NSUInteger)_length; }
- (NSUInteger)alignment { return (NSUInteger)_alignment; }
- (void)setArgumentBuffer:(id)buffer offset:(NSUInteger)offset {
    [buffer retain];
    [_buffer release];
    _buffer = buffer;
    /* also tells a shared buffer that the CPU looks at it from now on; a managed one's didModifyRange: is up to the app */
    _bytes = [(id<MTLBuffer>)buffer contents];
    _start = offset;
    if (buffer && !_bytes) fprintf(stderr, "WindfallMetal: an argument buffer in private memory can't be encoded\n");
}
- (void)setArgumentBuffer:(id)buffer startOffset:(NSUInteger)offset arrayElement:(NSUInteger)element {
    [self setArgumentBuffer:buffer offset:offset + element * (NSUInteger)_length];
}
/* Where the argument with an index goes, NULL with a message if nowhere. type: what it has to be, or 0 for a value */
- (uint8_t *)at:(NSUInteger)index type:(uint32_t)type {
    if (!_bytes) return NULL;
    for (size_t i = 0; i < _count; ++i) {
        const struct wf_argument *a = &_arguments[i];
        if (index < a->index || index - a->index >= a->count) continue;
        const uint64_t at = _start + a->offset + (index - a->index) * a->size, size = [(id<MTLBuffer>)_buffer length];
        const BOOL value = a->type < WfDataTexture || (a->type >= 81 && a->type <= 88) || a->type >= 121;
        if (type ? a->type != type : !value) break;
        if (at <= size && a->size <= size - at) return _bytes + at;
        fprintf(stderr, "WindfallMetal: argument %lu lies past the end of its argument buffer\n", (unsigned long)index);
        return NULL;
    }
    fprintf(stderr, "WindfallMetal: the argument encoder has no such argument at index %lu\n", (unsigned long)index);
    return NULL;
}
- (void)setBuffer:(id)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
    const uint64_t address = buffer ? [(id<MTLBuffer>)buffer gpuAddress] + offset : 0;
    uint8_t *to = [self at:index type:WfDataPointer];
    if (to) memcpy(to, &address, sizeof address);
}
- (void)setBuffers:(const id __unsafe_unretained *)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
}
- (void)setTexture:(id)texture atIndex:(NSUInteger)index {
    const MTLResourceID handle = texture ? [(id<MTLTexture>)texture gpuResourceID] : (MTLResourceID){0};
    uint8_t *to = [self at:index type:WfDataTexture];
    if (to) memcpy(to, &handle, sizeof handle);
}
- (void)setTextures:(const id __unsafe_unretained *)textures withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setTexture:textures[i] atIndex:range.location + i];
}
/* Kernels can't take samplers from memory yet, so there is nothing to write that would mean one: always none. */
- (void)setSamplerState:(id)sampler atIndex:(NSUInteger)index {
    static BOOL said;
    uint8_t *to = [self at:index type:WfDataSampler];
    if (to) memset(to, 0, 8);
    if (!sampler || said) return;
    said = YES;
    fprintf(stderr, "WindfallMetal: samplers in argument buffers aren't supported yet\n");
}
- (void)setSamplerStates:(const id __unsafe_unretained *)samplers withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setSamplerState:samplers[i] atIndex:range.location + i];
}
- (void *)constantDataAtIndex:(NSUInteger)index { return [self at:index type:0]; }
#ifdef WF_FORWARDING
WF_FORWARDING("MTLArgumentEncoder")
#endif
@end

/* nil with a message if the list can't be laid out */
static WindfallArgumentEncoder *new_argument_encoder(id device, NSArray *list) {
    const size_t n = [list count];
    if (!n) return nil;
    WindfallArgumentEncoder *e = [[WindfallArgumentEncoder alloc] init];
    e->_device = [device retain];
    e->_count = n;
    e->_arguments = calloc(n, sizeof *e->_arguments);
    for (size_t i = 0; e->_arguments && i < n; ++i) {
        MTLArgumentDescriptor *d = [list objectAtIndex:i];
        e->_arguments[i] = (struct wf_argument){.index = [d index], .count = [d arrayLength], .type = (uint32_t)[d dataType],
                                                .block = [d constantBlockAlignment]};
    }
    if (e->_arguments && wf_argument_layout(e->_arguments, n, &e->_length, &e->_alignment)) return e;
    fprintf(stderr, "WindfallMetal: no argument encoder: an unknown data type, or two arguments with the same index\n");
    [e release];
    return nil;
}
