/*
 * SPDX-License-Identifier: MIT
 * Metal acceleration structures and intersection function tables in the card's memory, for Nvidia's ray tracing cores and RDNA4's.
 * metal/rays.h writes them, compiler/air_rays_nv.cpp makes kernels that read them. Little-endian; addresses are the GPU's.
 *
 * A structure's address is that of its wf_rays_head. The trees behind it are in the cores' own format (metal/rays.h).
 */
#ifndef WINDFALL_RAYS_NVIDIA_H
#define WINDFALL_RAYS_NVIDIA_H

#include <stdint.h>
#ifdef __cplusplus
#define WF_RAYS_ASSERT static_assert
#else
#define WF_RAYS_ASSERT _Static_assert
#endif

/* The cores compare 8 bits of a ray's mask with an instance's, Metal has 32. So each different mask among the instances is one
 * of the 8 bits here. With more than 8 different ones, the last bit stands for all others, and the kernel has to look. */
#define WF_RAYS_MASKS 8u

enum { /* wf_rays_head.flags */
   WF_RAYS_ALL_OPAQUE = 1u,  /* nothing but opaque triangles: the cores can settle it alone */
   WF_RAYS_MIXED_MASKS = 2u, /* the last of `masks` stands for several */
   WF_RAYS_HAS_BOXES = 4u,   /* which the kernel has to look at, whatever the ray wants */
};
/* Things that move have `keys` states, evenly from `start` on, `scale` of them in a second. */
struct wf_rays_motion {
   uint64_t data;  /* an instance's: three rows of four for each state, to the world. A geometry's: see WF_RAYS_GEOMETRY_SHAPES */
   uint32_t keys;  /* 0: it doesn't move, and there is no data */
   uint32_t flags; /* WF_RAYS_VANISH_... */
   float start, scale;
   uint64_t root;  /* an instance's on Nvidia's cores: a structure of its own to ask next (wf_rays_head.root) */
};
#define WF_RAYS_VANISH_BEFORE 1u
#define WF_RAYS_VANISH_AFTER 2u

struct wf_rays_head {
   uint64_t root;     /* the node to start from, always one whose children are instances */
   uint64_t records;  /* a wf_rays_record for each instance; a primitive structure has one, for itself */
   uint32_t flags;
   uint32_t count;
   uint32_t pad[2];
   uint32_t masks[WF_RAYS_MASKS]; /* the different ones; 0 when there are fewer */
};

enum { /* wf_rays_record.flags */
   WF_RAYS_NO_CULL = 1u, /* the first four are MTLAccelerationStructureInstanceOptions */
   WF_RAYS_FRONT_CCW = 2u,
   WF_RAYS_OPAQUE = 4u,
   WF_RAYS_NON_OPAQUE = 8u,
   WF_RAYS_MOVING = 16u, /* to_object and to_world aren't set: `motion` */
};
struct wf_rays_record {
   uint32_t user_id;
   uint32_t table_offset; /* the instance's and, if there is only one geometry, the geometry's */
   uint32_t mask;
   uint32_t flags;
   uint64_t geometries;   /* wf_rays_geometry, `geometry_count` of them */
   uint32_t geometry_count;
   uint32_t geometry_flags; /* of the first */
   float to_object[12];   /* three rows of four */
   float to_world[12];
   struct wf_rays_motion motion;
};

struct wf_rays_geometry {
   uint32_t first; /* its first primitive's number among all of the structure's */
   uint32_t table_offset;
   uint32_t flags; /* WF_RAYS_GEOMETRY_OPAQUE */
   uint32_t data_stride;
   uint64_t data;  /* of its primitives, `data_stride` bytes each */
   uint64_t pad;
   struct wf_rays_motion motion;
};
#define WF_RAYS_GEOMETRY_OPAQUE 1u
/* In the tree there is only a box for each of the primitives, and the kernel looks at what is in it (compiler/ray_shapes.c). motion.data has
 * four times four floats for each state of each primitive: a triangle's corners, or a curve's place and radius as c0 + c1 u + c2 u^2 + c3 u^3. */
#define WF_RAYS_GEOMETRY_SHAPES 2u
#define WF_RAYS_GEOMETRY_CURVES 4u   /* not triangles */
#define WF_RAYS_GEOMETRY_FLAT 8u     /* they always face the ray */
#define WF_RAYS_GEOMETRY_STRAIGHT 16u /* c2 and c3 are 0 */

/* what ray_shapes.c answers */
#define WF_RAYS_HIT_TRIANGLE 1u
#define WF_RAYS_HIT_CURVE 3u /* as in Metal's intersection_type */
#define WF_RAYS_HIT_FRONT 4u

/* kernels read them in sixteens of bytes */
WF_RAYS_ASSERT(!(sizeof(struct wf_rays_record) % 16) && !(sizeof(struct wf_rays_geometry) % 16), "sizes");

/* What a list of boxes has for each */
struct wf_rays_box {
   uint32_t prim; /* among all of the structure's */
   uint32_t pad;
};

/* An intersection function table: the buffers its functions get, then for each entry the number of the function in the
 * pipeline's MTLLinkedFunctions, from 1 on. 0 is none, and what is hit then counts. */
#define WF_RAYS_TABLE_BUFFERS 31u
#define WF_RAYS_TABLE_ENTRIES 256u /* the entries' offset in bytes */

#endif
