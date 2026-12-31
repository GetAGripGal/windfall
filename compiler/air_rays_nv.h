/* SPDX-License-Identifier: MIT
 * air_rays_nv: Metal's ray tracing calls in compute kernels, for Nvidia's ray tracing cores. */
#ifndef AIR_RAYS_NV_H
#define AIR_RAYS_NV_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
struct mf_air_linked_function;
struct LLVMOpaqueModule; /* what an LLVMModuleRef points to */

/* The question to the cores, which air2nir turns into nir_ttu_op_bundle_nv. Its arguments and results: see there */
#define MF_AIR_RAY_SESSION "air2nir.ray_session"

/* Replaces the module's calls of air.intersect with walks through the scene that ask the cores and call the intersection
 * functions among `linked`, which are numbered from 1 on. `air`: the bitcode that the module was read from. */
bool mf_air_rays(struct LLVMOpaqueModule *mod, const void *air, size_t air_size, const struct mf_air_linked_function *linked,
                 unsigned linked_count, char *err, size_t err_size);

/* The same for RDNA4's ray accelerators (air_rays_amd.h, metal/rays_amd.h). What it asks the card, for air2nir:
 *   ray_node(base and mask and longest t, origin, direction, node): what image_bvh8_intersect_ray gives, 16 words, as five vec4:
 *     0 to 3, 4 to 7, 8 and 9, the origin and the direction to go on with
 *   ray_stack(stack, last, words 0 to 3, 4 to 7): ds_bvh_stack_push8_pop1_rtn; the stack and the next node
 *   ray_stack_start(): this thread's empty stack in threadgroup memory */
#define MF_AIR_RAY_NODE "air2nir.ray_node"
#define MF_AIR_RAY_STACK "air2nir.ray_stack"
#define MF_AIR_RAY_STACK_START "air2nir.ray_stack_start"
#define MF_AIR_RAY_STACK_ENTRIES 16u
bool mf_air_rays_amd(struct LLVMOpaqueModule *mod, const void *air, size_t air_size, const struct mf_air_linked_function *linked,
                     unsigned linked_count, char *err, size_t err_size);
#ifdef __cplusplus
}
#endif
#endif
