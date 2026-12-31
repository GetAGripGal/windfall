// SPDX-License-Identifier: MIT
/* Metal ray tracing in compute kernels: acceleration structures, the encoder that builds them, and intersection function tables.
 * Included by device.m. For Nvidia cards and RDNA4: the CPU builds what their ray tracing units read (rays.h, rays_amd.h), when the command buffer
 * comes to it, and compiler/air_rays_nv.cpp makes the kernels that ask the cores.
 *
 * A structure is a small buffer that never moves, the struct wf_rays_head, and its memory proper (the body), which each build makes
 * in the size it needs. Copies share the body. So a structure is compact as soon as it's built, whatever size the app was told. */
#pragma once
#include <objc/message.h>
#include "rays.h"

/* Properties of Metal's descriptors by name: the SDK that this is compiled with may not have them */
static NSUInteger rays_u(id o, const char *name, NSUInteger otherwise) {
    const SEL s = sel_registerName(name);
    return o && [o respondsToSelector:s] ? ((NSUInteger (*)(id, SEL))objc_msgSend)(o, s) : otherwise;
}
static BOOL rays_yes(id o, const char *name) {
    const SEL s = sel_registerName(name);
    return o && [o respondsToSelector:s] && ((BOOL (*)(id, SEL))objc_msgSend)(o, s);
}
static uint32_t rays_u32(id o, const char *name) {
    const SEL s = sel_registerName(name);
    return o && [o respondsToSelector:s] ? ((uint32_t (*)(id, SEL))objc_msgSend)(o, s) : 0;
}
static float rays_f(id o, const char *name, float otherwise) {
    const SEL s = sel_registerName(name);
    return o && [o respondsToSelector:s] ? ((float (*)(id, SEL))objc_msgSend)(o, s) : otherwise;
}
static id rays_o(id o, const char *name) {
    const SEL s = sel_registerName(name);
    return o && [o respondsToSelector:s] ? ((id (*)(id, SEL))objc_msgSend)(o, s) : nil;
}

/* WINDFALL_RAYTRACING=0: apps are told that the card has none; 1: that it has. Without it, RDNA4 and Blackwell have: it hasn't run
 * on an Ampere card yet, and a wrong question to Nvidia's cores can hang a card. */
static BOOL rays_supported(void) {
    static int on = -1;
    const char *e = getenv("WINDFALL_RAYTRACING");
    if (on < 0) on = e ? atoi(e) != 0 : gPol.blackwell || gPol.gfx12;
    return on && (gPol.nvidia || gPol.gfx12);
}

/* ---- acceleration structures ---- */
@class WindfallStructure;
/* all there are: an instance can name one by its gpuResourceID */
static struct { os_unfair_lock lock; WindfallStructure **all; uint32_t count, cap; } gStructures = {OS_UNFAIR_LOCK_INIT, NULL, 0, 0};
@interface WindfallStructure : WindfallBuffer { /* the buffer is its head */
@public
    NSUInteger _size;      /* what the app asked for */
    WindfallBuffer *_body; /* retained; nil until it's built. This and the rest: under gpuLock */
    NSArray *_below;       /* an instance structure's: the bodies of its primitive structures */
    struct wf_rays_head _head;
    struct wf_rays_shape _shape; /* a primitive structure's */
    uint64_t _packed;      /* bytes that it needs */
}
@end
@implementation WindfallStructure
- (void)dealloc {
    os_unfair_lock_lock(&gStructures.lock);
    for (uint32_t i = 0; i < gStructures.count; ++i)
        if (gStructures.all[i] == self) {
            gStructures.all[i] = gStructures.all[--gStructures.count];
            break;
        }
    os_unfair_lock_unlock(&gStructures.lock);
    [_body release];
    [_below release];
    [super dealloc];
}
- (BOOL)conformsToProtocol:(Protocol *)p {
    if (!strcmp(protocol_getName(p), "MTLAccelerationStructure")) return YES;
    if (!strcmp(protocol_getName(p), "MTLBuffer")) return NO;
    return [super conformsToProtocol:p];
}
- (NSUInteger)size { return _size; }
- (NSUInteger)allocatedSize { return _size; }
- (MTLResourceID)gpuResourceID {
    const uint64_t at = vram_mc(_offset);
    MTLResourceID r;
    memcpy(&r, &at, sizeof r);
    return r;
}
WF_FORWARDING("MTLAccelerationStructure", "MTLResource")
@end

static WindfallStructure *new_structure(id device, NSUInteger size) {
    WindfallStructure *a = (WindfallStructure *)new_buffer_of([WindfallStructure class], device, sizeof(struct wf_rays_head),
                                                              MTLResourceStorageModePrivate, 0);
    if (!a) return nil;
    a->_size = size;
    os_unfair_lock_lock(&gPol.gpuLock);
    host_ensure();
    private_write(a, 0, &a->_head, sizeof a->_head); /* zeros: rays through one that isn't built meet nothing */
    os_unfair_lock_unlock(&gPol.gpuLock);
    os_unfair_lock_lock(&gStructures.lock);
    if (gStructures.count == gStructures.cap)
        gStructures.all = realloc(gStructures.all, (gStructures.cap = 2 * gStructures.cap + 64) * sizeof *gStructures.all);
    gStructures.all[gStructures.count++] = a;
    os_unfair_lock_unlock(&gStructures.lock);
    return a;
}

enum { RaysPrimitive, RaysInstance, RaysCopy, RaysSize };
struct rays_source { WindfallBuffer *b; uint64_t at; }; /* b: retained */
struct WfRays {
    int kind;
    WindfallStructure *to, *from; /* retained */
    BOOL wide;                    /* RaysSize: 64 bits */
    uint32_t count;               /* geometries, or instances */
    struct wf_rays_geometry_in *geometry;
    struct {
        struct rays_source vertices, indices, transform, data, radii;
        struct rays_source *moves; /* of what moves, instead of vertices and radii: the vertices of each state, then the radii */
        uint32_t n_moves, n_points; /* n_points: a curve's control points, as the app counts them */
    } *sources;
    struct rays_source instances, matrices; /* matrices: of instances that move */
    uint32_t n_matrices, matrix_stride;
    uint32_t type, stride;
    NSArray *list; /* the structures that instances name by index */
    BOOL direct;   /* the CPU's copies are read without looking again (rays_ahead) */
    BOOL made;     /* `primitive` is ready: it only has to get to the card */
    struct wf_rays_primitive primitive;
};
static void free_rays(struct WfRays *r) {
    if (!r) return;
    if (r->made) free(r->primitive.bytes.p);
    for (uint32_t i = 0; r->sources && i < r->count; ++i) {
        [r->sources[i].vertices.b release];
        [r->sources[i].indices.b release];
        [r->sources[i].transform.b release];
        [r->sources[i].data.b release];
        [r->sources[i].radii.b release];
        for (uint32_t k = 0; k < r->sources[i].n_moves; ++k) [r->sources[i].moves[k].b release];
        free(r->sources[i].moves);
    }
    free(r->sources);
    free(r->geometry);
    [r->instances.b release];
    [r->matrices.b release];
    [r->list release];
    [r->to release];
    [r->from release];
    free(r);
}

/* Whether the CPU's copy of a buffer has all that was written to it. Holds gpuLock. */
static BOOL rays_on_host(WindfallBuffer *b) {
    if (!b->_host) return NO;
    const WindfallBuffer *root = b->_managed ? b : unread_root(b);
    if (root->_gpuEnd > root->_gpuStart) return NO;
    return b->_writtenGen != gPol.commitGen || b->_writtenEnd <= b->_writtenStart;
}
static void rays_each_source(struct WfRays *r, void (*f)(WindfallBuffer *)) {
    if (r->kind == RaysInstance) f(r->instances.b), f(r->matrices.b);
    for (uint32_t i = 0; r->sources && i < r->count; ++i) {
        f(r->sources[i].vertices.b);
        f(r->sources[i].indices.b);
        f(r->sources[i].transform.b);
        f(r->sources[i].data.b);
        f(r->sources[i].radii.b);
        for (uint32_t k = 0; k < r->sources[i].n_moves; ++k) f(r->sources[i].moves[k].b);
    }
}
static void rays_mark(WindfallBuffer *b) {
    if (b) b->_readGen = gPol.commitGen;
}
static void rays_prepare(WindfallBuffer *b) {
    if (b && !rays_on_host(b)) [b prepareForGPU];
}
/* n bytes for the CPU to read; *copy: to be freed. NULL if the buffer is shorter */
static const uint8_t *rays_read(struct rays_source s, uint64_t n, void **copy, BOOL direct) {
    if (!s.b || s.at > s.b->_length || n > s.b->_length - s.at) return NULL;
    if (direct || rays_on_host(s.b)) return s.b->_host + s.at;
    const uint64_t skip = s.at & 7, bytes = (skip + n + 7) & ~7ull;
    uint8_t *p = *copy = malloc(bytes);
    return p && stage_download(p, s.b->_offset + s.at - skip, bytes) ? p + skip : NULL;
}

/* A structure's new contents; the GPU is done with the old ones when this returns. Takes the body's reference. Holds gpuLock. */
static int rays_give(WindfallStructure *a, WindfallBuffer *body, NSArray *below, const struct wf_rays_head *head,
                     const struct wf_rays_shape *shape, uint64_t packed) {
    static const struct wf_rays_shape none;
    int ok = 1;
    if (a->_body) ok = batch_flush() && gpu_wait(gSubmitted);
    ok = ok && private_write(a, 0, head, sizeof *head);
    WindfallBuffer *old = a->_body;
    NSArray *oldBelow = a->_below;
    a->_body = body;
    a->_below = [below retain];
    a->_head = *head;
    a->_shape = shape ? *shape : none;
    a->_packed = packed;
    [old release];
    [oldBelow release];
    return ok;
}
/* The tree of a primitive structure, in the CPU's memory. Holds gpuLock, unless r->direct. */
static const char *rays_make(struct WfRays *r) {
    size_t moves = 0; /* and all geometries' copies before them */
    for (uint32_t i = 0; i < r->count; ++i) moves += r->sources[i].n_moves;
    void **copies = calloc(5 * (size_t)r->count + moves + 1, sizeof *copies);
    const uint8_t **states = calloc(moves + 1, sizeof *states);
    const size_t n_copies = 5 * (size_t)r->count + moves;
    size_t move = 0;
    const char *wrong = copies && states ? NULL : "out of memory";
    for (uint32_t i = 0; i < r->count && !wrong; ++i) {
        struct wf_rays_geometry_in *g = &r->geometry[i];
        if (!g->count) continue;
        int kind, components;
        uint32_t bytes = 24;
        if (!g->boxes && !rays_format(g->format, &kind, &components, &bytes)) wrong = "vertices in a format they can't have";
        if (!g->stride) g->stride = bytes;
        struct rays_source at = r->sources[i].vertices;
        uint32_t radius_bytes = 4;
        if (g->curves && (!rays_format(g->radius_format, &kind, &components, &radius_bytes) || components != 1)) {
            if (g->radius_format != 28) wrong = "radii in a format that isn't supported";
            radius_bytes = 4;
        }
        if (!g->radius_stride) g->radius_stride = radius_bytes;
        const uint32_t keys = g->states.count > 1 ? g->states.count : 1;
        g->vertex_count = UINT64_MAX;
        for (uint32_t k = 0; k < keys * (g->curves ? 2 : 1); ++k) { /* as many as are in all of the buffers */
            const struct rays_source from = keys > 1 ? r->sources[i].moves[k] : k ? r->sources[i].radii : at;
            const uint32_t size = k < keys ? bytes : radius_bytes, stride = k < keys ? g->stride : g->radius_stride;
            const uint64_t room = from.b && from.b->_length > from.at ? from.b->_length - from.at : 0;
            g->vertex_count = MIN(g->vertex_count, room >= size ? (room - size) / stride + 1 : (uint64_t)0);
        }
        if (g->points && g->vertex_count > r->sources[i].n_points) g->vertex_count = r->sources[i].n_points;
        const uint64_t used = g->boxes ? g->count : g->vertex_count;
        if (g->boxes ? g->vertex_count < g->count : !g->vertex_count) wrong = "a buffer that is too short";
        else if (keys == 1) {
            g->vertices = rays_read(at, (uint64_t)g->stride * (used - 1) + bytes, &copies[5 * i], r->direct);
            if (g->curves && !(g->radii = rays_read(r->sources[i].radii, (uint64_t)g->radius_stride * (used - 1) + radius_bytes, &copies[5 * i + 4], r->direct)))
                wrong = "radii that can't be read";
        } else {
            g->moves = states + move;
            for (uint32_t k = 0; k < r->sources[i].n_moves && !wrong; ++k, ++move)
                if (!(states[move] = rays_read(r->sources[i].moves[k], k < keys ? (uint64_t)g->stride * (used - 1) + bytes : (uint64_t)g->radius_stride * (used - 1) + radius_bytes,
                                               &copies[5 * (size_t)r->count + move], r->direct)))
                    wrong = "a state that can't be read";
            g->vertices = g->moves[0];
        }
        if (r->sources[i].indices.b && !wrong && !(g->indices = rays_read(r->sources[i].indices, (g->curves ? 1ull : 3ull) * g->count * (g->wide ? 4 : 2), &copies[5 * i + 1], r->direct)))
            wrong = "indices that can't be read";
        if (r->sources[i].transform.b && !wrong && !(g->transform = (const float *)(const void *)rays_read(r->sources[i].transform, 48, &copies[5 * i + 2], r->direct)))
            wrong = "a matrix that can't be read";
        if (r->sources[i].data.b && g->data_size && !wrong) {
            if (!g->data_stride) g->data_stride = g->data_size;
            if (!(g->data = rays_read(r->sources[i].data, (uint64_t)g->data_stride * (g->count - 1) + g->data_size, &copies[5 * i + 3], r->direct)))
                wrong = "primitives' data that can't be read";
        }
        if (!wrong && !g->vertices) wrong = "vertices that can't be read";
    }
    if (!wrong) wrong = wf_rays_primitive_make(&r->primitive, r->geometry, r->count);
    r->made = !wrong;
    for (size_t i = 0; copies && i < n_copies; ++i) free(copies[i]);
    free(copies);
    free(states);
    return wrong;
}
static const char *rays_build_geometries(struct WfRays *r) {
    const double t0 = now_s();
    const BOOL ahead = r->made;
    const char *wrong = ahead ? NULL : rays_make(r);
    if (wrong) return wrong;
    struct wf_rays_primitive p = r->primitive;
    r->made = NO; /* p has its memory now */
    /* behind the primitives: what a ray starts in when a kernel gets this structure itself */
    enum { kAlone = 1024 };
    const uint64_t own = wf_rays_room(&p.bytes, kAlone);
    WindfallBuffer *body = own == UINT64_MAX ? nil : new_buffer(r->to->_device, (NSUInteger)p.bytes.size, MTLResourceStorageModePrivate, 1);
    if (!body) {
        free(p.bytes.p);
        return "out of memory";
    }
    const uint64_t address = vram_mc(body->_offset);
    wf_rays_primitive_place(&p, address);
    struct wf_rays_shape shape = {.geometries = address + p.geometries, .count = p.count, .table_offset = p.table_offset, .flags = p.flags,
                                  .opaque = p.opaque, .box = p.box};
    for (int k = 0; k < 2; ++k) shape.roots[k] = p.roots[k] == UINT64_MAX ? 0 : address + p.roots[k];
    struct wf_rays_scene alone;
    const struct wf_rays_instance_in in = wf_rays_alone(&shape);
    wrong = wf_rays_scene_make(&alone, &in, 1);
    if (!wrong && alone.bytes.size > kAlone) wrong = "no room for its own instance";
    if (!wrong) {
        wf_rays_scene_place(&alone, address + own);
        shape.alone = alone.head.root;
        memcpy(p.bytes.p + own, alone.bytes.p, alone.bytes.size);
        const double t1 = now_s();
        if (!private_write(body, 0, p.bytes.p, (p.bytes.size + 7) & ~7ull) ||
            !rays_give(r->to, [body retain], nil, &alone.head, &shape, p.bytes.size))
            wrong = "the card does not answer";
        if (getenv("WINDFALL_RAYS_LOG")) {
            uint64_t n = 0;
            for (uint32_t i = 0; i < r->count; ++i) n += r->geometry[i].count;
            fprintf(stderr, "[WindfallMetal] acceleration structure: %llu primitives in %u geometries, %.1f MB, built %s%.1f ms, copied in %.1f ms\n",
                    (unsigned long long)n, r->count, (double)p.bytes.size * 1e-6, ahead ? "before its turn, finished in " : "in ", (t1 - t0) * 1e3, (now_s() - t1) * 1e3);
        }
        free(alone.bytes.p);
    }
    free(p.bytes.p);
    [body release];
    return wrong;
}
static WindfallStructure *structure_at(uint64_t address) {
    os_unfair_lock_lock(&gStructures.lock);
    WindfallStructure *a = nil;
    for (uint32_t i = 0; i < gStructures.count && !a; ++i)
        if (vram_mc(gStructures.all[i]->_offset) == address) a = gStructures.all[i];
    os_unfair_lock_unlock(&gStructures.lock);
    return a;
}
static const char *rays_build_instances(struct WfRays *r) {
    /* MTLAccelerationStructureInstanceDescriptorType: default, user ID, motion, indirect, indirect motion. The last two begin with a matrix
     * that the ones with motion have elsewhere. */
    static const uint32_t kBytes[] = {64, 68, 44, 72, 52};
    if (r->type > 4) return "instances of an unknown kind";
    const BOOL moves = r->type == 2 || r->type == 4, indirect = r->type > 2;
    const uint32_t matrix = moves ? 0 : 48;
    const uint32_t bytes = kBytes[r->type], stride = r->stride ? r->stride : bytes;
    void *copy = NULL;
    const uint8_t *at = r->count ? rays_read(r->instances, (uint64_t)stride * (r->count - 1) + bytes, &copy, NO) : NULL;
    struct wf_rays_instance_in *in = calloc((size_t)r->count + 1, sizeof *in);
    void *matrices_copy = NULL;
    float *matrices = NULL;
    if (moves && r->n_matrices) {
        const uint8_t *from = rays_read(r->matrices, (uint64_t)r->matrix_stride * (r->n_matrices - 1) + 48, &matrices_copy, NO);
        matrices = from ? malloc((size_t)r->n_matrices * 48) : NULL;
        for (uint32_t i = 0; matrices && i < r->n_matrices; ++i) memcpy(matrices + 12 * (size_t)i, from + (size_t)r->matrix_stride * i, 48);
        free(matrices_copy);
    }
    const char *wrong = !in ? "out of memory" : r->count && !at ? "instances that can't be read"
                        : moves && r->count && !matrices ? "matrices that can't be read" : NULL;
    NSMutableArray *below = [[NSMutableArray alloc] init];
    const NSUInteger n = [r->list count];
    WindfallStructure *last = nil;
    for (uint32_t i = 0; i < r->count && !wrong; ++i) {
        uint32_t w[13] = {0}; /* options, mask, table offset, then index and user ID, or user ID and structure; then the motion */
        if (matrix) memcpy(in[i].to_world, at + (size_t)stride * i, 48);
        memcpy(w, at + (size_t)stride * i + matrix, bytes - matrix);
        in[i].options = w[0], in[i].mask = w[1], in[i].table_offset = w[2];
        in[i].user_id = indirect ? w[3] : r->type ? w[4] : 0;
        if (moves) {
            const uint32_t *m = w + (indirect ? 6 : 5); /* first matrix, how many, the borders, start, end */
            if (!m[1] || m[0] >= r->n_matrices || m[1] > r->n_matrices - m[0]) continue;
            memcpy(in[i].to_world, matrices + 12 * (size_t)m[0], 48);
            in[i].moves = matrices + 12 * (size_t)m[0];
            in[i].states = (struct wf_rays_states){.count = m[1], .vanish = (m[2] ? WF_RAYS_VANISH_BEFORE : 0) | (m[3] ? WF_RAYS_VANISH_AFTER : 0)};
            memcpy(&in[i].states.start, &m[4], 4), memcpy(&in[i].states.end, &m[5], 4);
        }
        WindfallStructure *of = indirect ? structure_at((uint64_t)w[5] << 32 | w[4]) : w[3] < n ? [r->list objectAtIndex:w[3]] : nil;
        if (!of || (id)of == (id)[NSNull null] || !of->_body) continue;
        in[i].shape = &of->_shape;
        if (of != last && [below indexOfObjectIdenticalTo:of->_body] == NSNotFound) [below addObject:of->_body];
        last = of;
    }
    struct wf_rays_scene s;
    memset(&s, 0, sizeof s);
    const double t0 = now_s();
    if (!wrong) wrong = wf_rays_scene_make(&s, in, r->count);
    if (!wrong) {
        WindfallBuffer *body = new_buffer(r->to->_device, (NSUInteger)s.bytes.size, MTLResourceStorageModePrivate, 1);
        if (!body) wrong = "out of memory";
        else {
            wf_rays_scene_place(&s, vram_mc(body->_offset));
            if (!private_write(body, 0, s.bytes.p, (s.bytes.size + 7) & ~7ull) || !rays_give(r->to, [body retain], below, &s.head, NULL, s.bytes.size))
                wrong = "the card does not answer";
            [body release];
        }
        if (getenv("WINDFALL_RAYS_LOG"))
            fprintf(stderr, "[WindfallMetal] acceleration structure: %u instances, %.1f ms, masks %x %x %x %x %x %x %x %x, flags %x\n", r->count,
                    (now_s() - t0) * 1e3,
                   s.head.masks[0], s.head.masks[1], s.head.masks[2], s.head.masks[3], s.head.masks[4], s.head.masks[5], s.head.masks[6],
                   s.head.masks[7], s.head.flags);
        free(s.bytes.p);
    }
    [below release];
    free(matrices);
    free(in);
    free(copy);
    return wrong;
}

static BOOL rays_only(const WfOp *ops, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i)
        if (ops[i].kind != OpRays) return NO;
    return count != 0;
}
/* Trees that can be made before it's the command buffer's turn, without gpuLock: apps commit one command buffer for each of many
 * structures, Cycles from several threads, and so these are made at the same time. For a command buffer that builds structures and
 * nothing else, behind others like that at most (commit): nobody writes to what they are made from. */
static void rays_ahead(const WfOp *ops, uint32_t count) {
    wf_rays_amd = !gPol.nvidia; /* before any of a program's structures had its turn, too */
    for (uint32_t i = 0; i < count && ops[i].rays->kind != RaysSize; ++i) {
        struct WfRays *r = ops[i].rays;
        if (r->kind != RaysPrimitive) continue;
        os_unfair_lock_lock(&gPol.gpuLock);
        BOOL here = YES;
        for (uint32_t k = 0; k < r->count; ++k) {
            WindfallBuffer *const from[] = {r->sources[k].vertices.b, r->sources[k].indices.b, r->sources[k].transform.b, r->sources[k].data.b, r->sources[k].radii.b};
            for (int s = 0; s < 5; ++s) here = here && (!from[s] || rays_on_host(from[s]));
            for (uint32_t s = 0; s < r->sources[k].n_moves; ++s) here = here && (!r->sources[k].moves[s].b || rays_on_host(r->sources[k].moves[s].b));
        }
        os_unfair_lock_unlock(&gPol.gpuLock);
        if (!here) continue;
        r->direct = YES;
        rays_make(r); /* what is wrong shows when it's tried again in its turn */
        r->direct = NO;
    }
}

/* One operation of a command buffer: everything before it is done first. Holds gpuLock. */
static void rays_mark_op(const WfOp *op) {
    if (!op->rays->made) rays_each_source(op->rays, rays_mark);
    if (op->dst) op->dst->_readGen = gPol.commitGen;
}
static void rays_prepare_op(const WfOp *op) {
    if (!op->rays->made) rays_each_source(op->rays, rays_prepare);
    [op->dst prepareForGPU];
}
static int rays_record_op(const WfOp *op) {
    struct WfRays *r = op->rays;
    const char *wrong = NULL;
    wf_rays_amd = !gPol.nvidia;
    @autoreleasepool {
        if (r->kind == RaysPrimitive) wrong = rays_build_geometries(r);
        else if (r->kind == RaysInstance) wrong = rays_build_instances(r);
        else if (r->kind == RaysCopy) {
            WindfallStructure *f = r->from;
            if (f != r->to && !rays_give(r->to, [f->_body retain], f->_below, &f->_head, &f->_shape, f->_packed)) wrong = "the card does not answer";
        } else {
            const uint64_t size = MAX(r->from->_packed, (uint64_t)1), at = op->dstOffset & ~7ull;
            uint8_t word[16];
            const uint64_t n = (op->dstOffset & 7) + op->length > 8 ? 16 : 8;
            if (!batch_flush() || !gpu_wait(gSubmitted) || !private_read(op->dst, at, word, n)) wrong = "the card does not answer";
            memcpy(word + (op->dstOffset & 7), &size, op->length);
            if (!wrong && !private_write(op->dst, at, word, n)) wrong = "the card does not answer";
            [op->dst willWriteFrom:op->dstOffset to:op->dstOffset + op->length];
        }
    }
    if (wrong) fprintf(stderr, "WindfallMetal: acceleration structure: %s\n", wrong);
    return !wrong;
}

/* ---- the encoder ---- */
@interface WindfallRaysEncoder : NSObject {
@public
    WindfallCommandBuffer *_cb; /* not retained, as the others */
    NSString *_label;
}
@end
static struct rays_source rays_source(id desc, const char *buffer, const char *offset) {
    return (struct rays_source){[rays_o(desc, buffer) retain], rays_u(desc, offset, 0)};
}
/* the buffers of what moves: an array of MTLMotionKeyframeData, one for each state. NO if there are fewer */
static BOOL rays_states(struct rays_source *to, NSArray *list, uint32_t count) {
    if ([list count] < count) return NO;
    for (uint32_t i = 0; i < count; ++i) to[i] = rays_source([list objectAtIndex:i], "buffer", "offset");
    return YES;
}
@implementation WindfallRaysEncoder
- (void)dealloc {
    [_label release];
    [super dealloc];
}
- (BOOL)conformsToProtocol:(Protocol *)p {
    const char *n = protocol_getName(p);
    if (!strcmp(n, "MTLAccelerationStructureCommandEncoder") || !strcmp(n, "MTLCommandEncoder")) return YES;
    return [super conformsToProtocol:p];
}
- (id)device { return _cb->_queue->_device; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)label {
    [_label release];
    _label = [label copy];
}
- (void)refuse:(struct WfRays *)r why:(const char *)why {
    fprintf(stderr, "WindfallMetal: acceleration structure: %s\n", why);
    _cb->_encodeFailed = YES;
    free_rays(r);
}
- (void)buildAccelerationStructure:(id)a descriptor:(id)desc scratchBuffer:(id)scratch scratchBufferOffset:(NSUInteger)offset {
    (void)scratch;
    (void)offset;
    if (!a || !desc) return;
    struct WfRays *r = calloc(1, sizeof *r);
    r->to = [a retain];
    if ([desc respondsToSelector:sel_registerName("instanceDescriptorBuffer")]) {
        r->kind = RaysInstance;
        r->count = (uint32_t)rays_u(desc, "instanceCount", 0);
        r->type = (uint32_t)rays_u(desc, "instanceDescriptorType", 0);
        r->stride = (uint32_t)rays_u(desc, "instanceDescriptorStride", 0);
        r->instances = rays_source(desc, "instanceDescriptorBuffer", "instanceDescriptorBufferOffset");
        r->list = [rays_o(desc, "instancedAccelerationStructures") retain];
        if (rays_o(desc, "instanceCountBuffer")) return [self refuse:r why:"a number of instances in a buffer isn't supported"];
        if (rays_u(desc, "instanceTransformationMatrixLayout", 0)) return [self refuse:r why:"row-major matrices aren't supported"];
        if (r->type > 4) return [self refuse:r why:"instances of an unknown kind"];
        if (r->type == 2 || r->type == 4) {
            if (rays_u(desc, "motionTransformType", 0)) return [self refuse:r why:"motion in components isn't supported"];
            r->matrices = rays_source(desc, "motionTransformBuffer", "motionTransformBufferOffset");
            r->n_matrices = r->matrices.b ? (uint32_t)rays_u(desc, "motionTransformCount", 0) : 0;
            r->matrix_stride = (uint32_t)rays_u(desc, "motionTransformStride", 0);
            if (!r->matrix_stride) r->matrix_stride = 48;
        }
        [_cb addOp:(WfOp){.kind = OpRays, .rays = r}];
        return;
    }
    NSArray *list = rays_o(desc, "geometryDescriptors");
    struct wf_rays_states states = {.count = (uint32_t)rays_u(desc, "motionKeyframeCount", 0)};
    if (states.count > 1) {
        states.vanish = (rays_u32(desc, "motionStartBorderMode") ? WF_RAYS_VANISH_BEFORE : 0) | (rays_u32(desc, "motionEndBorderMode") ? WF_RAYS_VANISH_AFTER : 0);
        states.start = rays_f(desc, "motionStartTime", 0), states.end = rays_f(desc, "motionEndTime", 1);
    }
    r->kind = RaysPrimitive;
    r->count = (uint32_t)[list count];
    r->geometry = calloc((size_t)r->count + 1, sizeof *r->geometry);
    r->sources = calloc((size_t)r->count + 1, sizeof *r->sources);
    for (uint32_t i = 0; i < r->count; ++i) {
        id g = [list objectAtIndex:i];
        struct wf_rays_geometry_in *to = &r->geometry[i];
        /* what moves has other classes, with an array of buffers */
        const BOOL boxes = [g respondsToSelector:sel_registerName("boundingBoxBuffers")], curves = [g respondsToSelector:sel_registerName("controlPointBuffers")],
                   triangles = [g respondsToSelector:sel_registerName("vertexBuffers")], moves = boxes || curves || triangles;
        to->boxes = boxes || [g respondsToSelector:sel_registerName("boundingBoxBuffer")];
        to->curves = curves || [g respondsToSelector:sel_registerName("controlPointBuffer")];
        if (!to->boxes && !to->curves && !triangles && ![g respondsToSelector:sel_registerName("vertexBuffer")]) {
            fprintf(stderr, "WindfallMetal: %s\n", object_getClassName(g));
            return [self refuse:r why:"only triangles, boxes and curves are supported"];
        }
        to->opaque = rays_yes(g, "opaque");
        to->count = (uint32_t)rays_u(g, to->boxes ? "boundingBoxCount" : to->curves ? "segmentCount" : "triangleCount", 0);
        to->stride = (uint32_t)rays_u(g, to->boxes ? "boundingBoxStride" : to->curves ? "controlPointStride" : "vertexStride", 0);
        to->table_offset = (uint32_t)rays_u(g, "intersectionFunctionTableOffset", 0);
        to->data_stride = (uint32_t)rays_u(g, "primitiveDataStride", 0);
        to->data_size = (uint32_t)rays_u(g, "primitiveDataElementSize", 0);
        r->sources[i].data = rays_source(g, "primitiveDataBuffer", "primitiveDataBufferOffset");
        if (moves) {
            const uint32_t n = states.count ? states.count : 1;
            struct rays_source *all = r->sources[i].moves = calloc(2 * (size_t)n, sizeof *all);
            r->sources[i].n_moves = to->curves ? 2 * n : n;
            if (!rays_states(all, rays_o(g, boxes ? "boundingBoxBuffers" : curves ? "controlPointBuffers" : "vertexBuffers"), n) ||
                (curves && !rays_states(all + n, rays_o(g, "radiusBuffers"), n)))
                return [self refuse:r why:"fewer buffers than states"];
            if (n > 1) {
                to->states = states;
            } else { /* it stays where it is after all */
                r->sources[i].vertices = all[0], r->sources[i].radii = all[1];
                r->sources[i].n_moves = 0;
            }
        } else {
            r->sources[i].vertices = to->boxes ? rays_source(g, "boundingBoxBuffer", "boundingBoxBufferOffset")
                                     : to->curves ? rays_source(g, "controlPointBuffer", "controlPointBufferOffset") : rays_source(g, "vertexBuffer", "vertexBufferOffset");
            if (to->curves) r->sources[i].radii = rays_source(g, "radiusBuffer", "radiusBufferOffset");
        }
        if (to->boxes) continue;
        to->format = (uint32_t)rays_u(g, to->curves ? "controlPointFormat" : "vertexFormat", 30);
        to->wide = rays_u(g, "indexType", 0) == 1;
        r->sources[i].indices = rays_source(g, "indexBuffer", "indexBufferOffset");
        if (to->curves) { /* their ends are open, whatever curveEndCaps says */
            to->flat = rays_u(g, "curveType", 0) == 1;
            to->basis = (uint32_t)rays_u(g, "curveBasis", 0);
            to->points = (uint32_t)rays_u(g, "segmentControlPointCount", 0);
            to->radius_format = (uint32_t)rays_u(g, "radiusFormat", 28), to->radius_stride = (uint32_t)rays_u(g, "radiusStride", 0);
            r->sources[i].n_points = (uint32_t)rays_u(g, "controlPointCount", 0);
            if (to->points < 2 || to->points > 4 || to->basis > 3 || (to->basis == 2) != (to->points == 2) || (to->basis == 1 && to->points != 4))
                return [self refuse:r why:"curves with a number of control points that their basis can't have"];
            continue;
        }
        r->sources[i].transform = rays_source(g, "transformationMatrixBuffer", "transformationMatrixBufferOffset");
        if (r->sources[i].transform.b && rays_u(g, "transformationMatrixLayout", 0))
            return [self refuse:r why:"row-major matrices aren't supported"];
    }
    [_cb addOp:(WfOp){.kind = OpRays, .rays = r}];
}
/* built anew, which gives rays at least as good a tree */
- (void)refitAccelerationStructure:(id)a descriptor:(id)desc destination:(id)to scratchBuffer:(id)scratch scratchBufferOffset:(NSUInteger)offset {
    [self buildAccelerationStructure:to ? to : a descriptor:desc scratchBuffer:scratch scratchBufferOffset:offset];
}
- (void)refitAccelerationStructure:(id)a descriptor:(id)desc destination:(id)to scratchBuffer:(id)scratch scratchBufferOffset:(NSUInteger)offset
                           options:(NSUInteger)options {
    (void)options; /* vertices, and primitives' data: both are read again */
    [self buildAccelerationStructure:to ? to : a descriptor:desc scratchBuffer:scratch scratchBufferOffset:offset];
}
- (void)copyAccelerationStructure:(id)a toAccelerationStructure:(id)to {
    if (!a || !to) return;
    struct WfRays *r = calloc(1, sizeof *r);
    r->kind = RaysCopy, r->from = [a retain], r->to = [to retain];
    [_cb addOp:(WfOp){.kind = OpRays, .rays = r}];
}
- (void)copyAndCompactAccelerationStructure:(id)a toAccelerationStructure:(id)to { [self copyAccelerationStructure:a toAccelerationStructure:to]; }
- (void)writeCompactedAccelerationStructureSize:(id)a toBuffer:(id)buffer offset:(NSUInteger)offset sizeDataType:(NSUInteger)type {
    const NSUInteger bytes = type == 85 ? 8 : 4; /* MTLDataTypeULong, or UInt */
    WindfallBuffer *b = buffer;
    if (!a || !b || offset > b->_length || bytes > b->_length - offset) return;
    struct WfRays *r = calloc(1, sizeof *r);
    r->kind = RaysSize, r->from = [a retain];
    [_cb addOp:(WfOp){.kind = OpRays, .dst = [b retain], .dstOffset = offset, .length = bytes, .rays = r}];
}
- (void)writeCompactedAccelerationStructureSize:(id)a toBuffer:(id)buffer offset:(NSUInteger)offset {
    [self writeCompactedAccelerationStructureSize:a toBuffer:buffer offset:offset sizeDataType:33];
}
- (void)useResource:(id)r usage:(MTLResourceUsage)u { (void)r, (void)u; } /* builds name all that they read */
- (void)useResources:(const id __unsafe_unretained *)r count:(NSUInteger)n usage:(MTLResourceUsage)u { (void)r, (void)n, (void)u; }
- (void)useHeap:(id)h { (void)h; }
- (void)useHeaps:(const id __unsafe_unretained *)h count:(NSUInteger)n { (void)h, (void)n; }
- (void)updateFence:(id)fence { (void)fence; }
- (void)waitForFence:(id)fence { (void)fence; }
- (void)insertDebugSignpost:(NSString *)s { (void)s; }
- (void)pushDebugGroup:(NSString *)s { (void)s; }
- (void)popDebugGroup { }
- (void)endEncoding { _cb->_encoding = NO; }
WF_FORWARDING("MTLAccelerationStructureCommandEncoder", "MTLCommandEncoder")
@end
@implementation WindfallCommandBuffer (Rays)
- (id)accelerationStructureCommandEncoder {
    if (_status > MTLCommandBufferStatusEnqueued || _encoding) return nil;
    WindfallRaysEncoder *e = [[WindfallRaysEncoder alloc] init];
    e->_cb = self;
    _encoding = YES;
    return [e autorelease];
}
- (id)accelerationStructureCommandEncoderWithDescriptor:(id)desc { (void)desc; return [self accelerationStructureCommandEncoder]; }
@end

/* ---- intersection functions ---- */
/* which of the pipeline's linked functions, from 1 on: what a table holds for it */
@interface WindfallFunctionHandle : NSObject {
@public
    id _device;
    NSString *_name;
    uint32_t _number;
}
@end
@implementation WindfallFunctionHandle
- (void)dealloc {
    [_name release];
    [_device release];
    [super dealloc];
}
- (BOOL)conformsToProtocol:(Protocol *)p {
    if (!strcmp(protocol_getName(p), "MTLFunctionHandle")) return YES;
    return [super conformsToProtocol:p];
}
- (id)device { return _device; }
- (NSString *)name { return _name; }
- (NSUInteger)functionType { return 6; /* MTLFunctionTypeIntersection */ }
WF_FORWARDING("MTLFunctionHandle")
@end

/* A table is a private buffer. The CPU writes to it when a command buffer that uses it is committed, after the work before
 * that is done: Cycles sets the same table's buffers anew for each dispatch. */
@interface WindfallFunctionTable : WindfallBuffer {
@public
    WindfallBuffer *_buffers[WF_RAYS_TABLE_BUFFERS]; /* retained */
    uint64_t *_words;  /* what is to be in it */
    BOOL _changed;     /* since it was last written; this and _words: under _tableLock */
    os_unfair_lock _tableLock;
    uint64_t _tableGen; /* the commit that has seen to its buffers */
}
@end
@implementation WindfallFunctionTable
- (void)dealloc {
    for (uint32_t i = 0; i < WF_RAYS_TABLE_BUFFERS; ++i) [_buffers[i] release];
    free(_words);
    [super dealloc];
}
- (BOOL)conformsToProtocol:(Protocol *)p {
    if (!strcmp(protocol_getName(p), "MTLIntersectionFunctionTable")) return YES;
    if (!strcmp(protocol_getName(p), "MTLBuffer")) return NO;
    return [super conformsToProtocol:p];
}
- (MTLResourceID)gpuResourceID {
    const uint64_t at = vram_mc(_offset);
    MTLResourceID r;
    memcpy(&r, &at, sizeof r);
    return r;
}
- (void)setBuffer:(id)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
    if (index >= WF_RAYS_TABLE_BUFFERS) return;
    const uint64_t address = buffer ? vram_mc(((WindfallBuffer *)buffer)->_offset + offset) : 0;
    [buffer retain];
    os_unfair_lock_lock(&_tableLock);
    WindfallBuffer *old = _buffers[index];
    _buffers[index] = buffer;
    _changed |= _words[index] != address;
    _words[index] = address;
    os_unfair_lock_unlock(&_tableLock);
    [old release];
}
- (void)setBuffers:(const id __unsafe_unretained *)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
}
- (void)setFunction:(id)function atIndex:(NSUInteger)index {
    if (WF_RAYS_TABLE_ENTRIES + 4 * (index + 1) > _length) return;
    const uint32_t number = function ? ((WindfallFunctionHandle *)function)->_number : 0;
    os_unfair_lock_lock(&_tableLock);
    memcpy((uint8_t *)_words + WF_RAYS_TABLE_ENTRIES + 4 * index, &number, 4);
    _changed = YES;
    os_unfair_lock_unlock(&_tableLock);
}
- (void)setFunctions:(const id __unsafe_unretained *)functions withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setFunction:functions[i] atIndex:range.location + i];
}
/* Metal's own function for a triangle that is opaque: it counts, as without a function */
- (void)setOpaqueTriangleIntersectionFunctionWithSignature:(NSUInteger)signature atIndex:(NSUInteger)index {
    (void)signature;
    [self setFunction:nil atIndex:index];
}
- (void)setOpaqueTriangleIntersectionFunctionWithSignature:(NSUInteger)signature withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setOpaqueTriangleIntersectionFunctionWithSignature:signature atIndex:range.location + i];
}
- (void)prepareForGPU { /* holds gpuLock */
    if (_tableGen == gPol.commitGen) return;
    _tableGen = gPol.commitGen;
    WindfallBuffer *all[WF_RAYS_TABLE_BUFFERS];
    os_unfair_lock_lock(&_tableLock);
    for (uint32_t i = 0; i < WF_RAYS_TABLE_BUFFERS; ++i) all[i] = [_buffers[i] retain];
    if (_changed) {
        gpu_wait_idle(); /* a command buffer still running may read it */
        _changed = !private_write(self, 0, _words, (_length + 7) & ~7ull);
    }
    os_unfair_lock_unlock(&_tableLock);
    for (uint32_t i = 0; i < WF_RAYS_TABLE_BUFFERS; ++i) {
        if (!all[i]) continue;
        all[i]->_readGen = gPol.commitGen;
        [all[i] prepareForGPU];
        [all[i] release]; /* the table has it */
    }
}
WF_FORWARDING("MTLIntersectionFunctionTable", "MTLResource")
@end
@implementation WindfallComputePipeline (Rays)
- (id)functionHandleWithFunction:(id)function {
    NSString *name = [function respondsToSelector:@selector(name)] ? [function name] : nil;
    for (uint32_t i = 0; name && i < _linkedCount; ++i) {
        if (strcmp(_linked[i].name, [name UTF8String])) continue;
        WindfallFunctionHandle *h = [[WindfallFunctionHandle alloc] init];
        h->_device = [_device retain];
        h->_name = [name copy];
        h->_number = i + 1;
        return [h autorelease];
    }
    return nil;
}
- (id)newIntersectionFunctionTableWithDescriptor:(id)desc {
    const NSUInteger count = rays_u(desc, "functionCount", 0), bytes = WF_RAYS_TABLE_ENTRIES + 4 * (count ? count : 1);
    WindfallFunctionTable *t = (WindfallFunctionTable *)new_buffer_of([WindfallFunctionTable class], _device, bytes, MTLResourceStorageModePrivate, 0);
    if (!t) return nil;
    t->_tableLock = OS_UNFAIR_LOCK_INIT;
    t->_words = calloc(1, (bytes + 15) & ~(size_t)7);
    t->_changed = YES;
    return t;
}
@end

/* ---- what kernels get ---- */
@implementation WindfallComputeEncoder (Rays)
- (void)setAccelerationStructure:(id)a atBufferIndex:(NSUInteger)index { [self setBuffer:a offset:0 atIndex:index]; }
- (void)setIntersectionFunctionTable:(id)table atBufferIndex:(NSUInteger)index { [self setBuffer:table offset:0 atIndex:index]; }
- (void)setIntersectionFunctionTables:(const id __unsafe_unretained *)tables withBufferRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setIntersectionFunctionTable:tables[i] atBufferIndex:range.location + i];
}
@end
@implementation WindfallArgumentEncoder (Rays)
/* type: MTLDataTypeIntersectionFunctionTable, or one of the two acceleration structures */
- (void)setAddressOf:(id)r type:(uint32_t)type or:(uint32_t)other atIndex:(NSUInteger)index {
    const uint64_t address = r ? vram_mc(((WindfallBuffer *)r)->_offset) : 0;
    for (size_t i = 0; i < _count; ++i)
        if (index >= _arguments[i].index && index - _arguments[i].index < _arguments[i].count && _arguments[i].type == other) type = other;
    uint8_t *to = [self at:index type:type];
    if (to) memcpy(to, &address, sizeof address);
}
- (void)setAccelerationStructure:(id)a atIndex:(NSUInteger)index { [self setAddressOf:a type:118 or:117 atIndex:index]; }
- (void)setIntersectionFunctionTable:(id)table atIndex:(NSUInteger)index { [self setAddressOf:table type:116 or:116 atIndex:index]; }
- (void)setIntersectionFunctionTables:(const id __unsafe_unretained *)tables withRange:(NSRange)range {
    for (NSUInteger i = 0; i < range.length; ++i) [self setIntersectionFunctionTable:tables[i] atIndex:range.location + i];
}
@end
@implementation WindfallDevice (Rays)
- (MTLAccelerationStructureSizes)accelerationStructureSizesWithDescriptor:(id)desc {
    uint64_t primitives = 0, data = 0;
    NSArray *list = rays_o(desc, "geometryDescriptors");
    for (id g in list) {
        const uint64_t n = rays_u(g, "triangleCount", 0) + rays_u(g, "boundingBoxCount", 0) + rays_u(g, "segmentCount", 0);
        primitives += n;
        data += n * ((rays_u(g, "primitiveDataElementSize", 0) + 15) & ~15ull) + 32;
    }
    const uint64_t instances = list ? 0 : rays_u(desc, "instanceCount", rays_u(desc, "maxInstanceCount", 0));
    /* no scratch memory is used, but apps make a buffer of this size, and none can have 0 bytes */
    return (MTLAccelerationStructureSizes){(NSUInteger)(wf_rays_most(primitives, instances) + data), 256, 256};
}
- (id)newAccelerationStructureWithSize:(NSUInteger)size {
    return rays_supported() ? new_structure(self, size) : nil;
}
- (id)newAccelerationStructureWithDescriptor:(id)desc {
    return [self newAccelerationStructureWithSize:[self accelerationStructureSizesWithDescriptor:desc].accelerationStructureSize];
}
- (MTLSizeAndAlign)heapAccelerationStructureSizeAndAlignWithSize:(NSUInteger)size { return (MTLSizeAndAlign){size, 256}; }
- (MTLSizeAndAlign)heapAccelerationStructureSizeAndAlignWithDescriptor:(id)desc {
    return (MTLSizeAndAlign){[self accelerationStructureSizesWithDescriptor:desc].accelerationStructureSize, 256};
}
- (BOOL)supportsRaytracingFromRender { return NO; }
- (BOOL)supportsPrimitiveMotionBlur { return rays_supported(); }
@end
@implementation WindfallHeap (Rays) /* they get memory of their own */
- (id)newAccelerationStructureWithSize:(NSUInteger)size { return [_device newAccelerationStructureWithSize:size]; }
- (id)newAccelerationStructureWithSize:(NSUInteger)size offset:(NSUInteger)offset {
    (void)offset;
    return [_device newAccelerationStructureWithSize:size];
}
- (id)newAccelerationStructureWithDescriptor:(id)desc { return [_device newAccelerationStructureWithDescriptor:desc]; }
@end
