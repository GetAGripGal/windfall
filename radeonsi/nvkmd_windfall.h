/* SPDX-License-Identifier: MIT */
#ifndef NVKMD_WINDFALL_H
#define NVKMD_WINDFALL_H

#include "nvkmd/nvkmd.h"

/* The card that Windfall's kernel module has, if it is one of Nvidia's */
VkResult nvkmd_windfall_try_create_pdev(struct vk_object_base *log_obj, enum nvk_debug debug_flags, struct nvkmd_pdev **out);

/* The next linear image is shown on a display: its texels go to this offset in VRAM, where windfall-nvidia set `size` bytes
 * aside, and not to the memory it is bound to. Or a name from ac_windfall_vga_alloc << 20. 0 calls that off. Whether the
 * last image asked for went there */
bool nvkmd_windfall_place_next_image(uint64_t offset, uint64_t size);
/* nvk_image_plane_bind: the address for such an image, or 0 */
uint64_t nvkmd_windfall_placed(uint64_t size);

/* Frames for a second screen, as in ac_windfall_drm.c */
unsigned ac_windfall_vga_alloc(uint64_t bytes);
int ac_windfall_vga_show(unsigned name, unsigned w, unsigned h, unsigned pitch, unsigned *held);
unsigned ac_windfall_frame_alloc(uint64_t bytes, uint64_t *mc);
void ac_windfall_frame_free(unsigned name);
unsigned ac_windfall_frame_guest(uint64_t mc, uint64_t bytes);

#endif
