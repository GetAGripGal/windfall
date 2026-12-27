/* SPDX-License-Identifier: MIT */
#ifndef NVKMD_WINDFALL_H
#define NVKMD_WINDFALL_H

#include "nvkmd/nvkmd.h"

/* The card that Windfall's kernel module has, if it is one of Nvidia's */
VkResult nvkmd_windfall_try_create_pdev(struct vk_object_base *log_obj, enum nvk_debug debug_flags, struct nvkmd_pdev **out);

#endif
