/*
 * SPDX-License-Identifier: MIT
 * Metal acceleration structures and intersection function tables in the card's memory, for Nvidia's ray tracing cores.
 * metal/rays.h writes them, compiler/air_rays_nv.cpp makes kernels that read them. Little-endian; addresses are the GPU's.
 *
 * A structure's address is that of its wf_rays_head. The trees behind it are in the cores' own format (metal/rays.h).
 */
#ifndef WINDFALL_RAYS_NVIDIA_H
#define WINDFALL_RAYS_NVIDIA_H

#include <stdint.h>

/* The cores compare 8 bits of a ray's mask with an instance's, Metal has 32. So each different mask among the instances is one
 * of the 8 bits here. With more than 8 different ones, the last bit stands for all others, and the kernel has to look. */
#define WF_RAYS_MASKS 8u

enum { /* wf_rays_head.flags */
   WF_RAYS_ALL_OPAQUE = 1u,  /* nothing but opaque triangles: the cores can settle it alone */
   WF_RAYS_MIXED_MASKS = 2u, /* the last of `masks` stands for several */
   WF_RAYS_HAS_BOXES = 4u,   /* which the kernel has to look at, whatever the ray wants */
};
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
};

struct wf_rays_geometry {
   uint32_t first; /* its first primitive's number among all of the structure's */
   uint32_t table_offset;
   uint32_t flags; /* WF_RAYS_GEOMETRY_OPAQUE */
   uint32_t data_stride;
   uint64_t data;  /* of its primitives, `data_stride` bytes each */
   uint64_t pad;
};
#define WF_RAYS_GEOMETRY_OPAQUE 1u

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
