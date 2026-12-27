// SPDX-License-Identifier: MIT
// Metal kernels on a shared channel, without macOS: this plays the kernel's part (kernel/windfall_accel.cpp, emit_nvidia) and
// a client's (metal/device.m), with the same launches (amdgpu/paco_nvidia.h), and the CPU checks every result.
#pragma once
#include "compute.hpp"

namespace windfall::nvidia {

// host: memory of at least 1 MiB from before share(). Throws Error if a result is wrong.
void test_metal_kernels(Bus &bus, Compute &compute, const Compute::Handoff &handoff, const Compute::Buffer &host);

} // namespace windfall::nvidia
