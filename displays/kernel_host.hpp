// SPDX-License-Identifier: MIT
// desktop.hpp's Kernel: a connection to WindfallAccelerator. The includer declares IOKit (amdgpu/malum_iokit.h).
#pragma once
#include "desktop.hpp"
#include "windfall_abi.h"

#include <cstdio>
#include <utility>

namespace windfall::displays {

class KernelHost final : public Kernel {
public:
    explicit KernelHost(io_connect_t connection) : connection_(connection) {}
    uint32_t scanout(uint64_t out[8], int display) override {
        const uint64_t in[2] = {WF_SCANOUT_VIEW, uint64_t(display)};
        uint32_t n = 8;
        return IOConnectCallScalarMethod(connection_, WF_SEL_SCANOUT, in, display < 0 ? 0 : 2, out, &n) == KERN_SUCCESS ? n : 0;
    }
    // The hidden buffer of a display with a picture in RAM
    HostMonitors::Answer target(uint32_t display, uint64_t out[5]) override {
        const uint64_t in[2] = {WF_SCANOUT_TARGET, display};
        uint32_t n = 5;
        kern_return_t error = IOConnectCallScalarMethod(connection_, WF_SEL_SCANOUT, in, 2, out, &n);
        if (error == KERN_SUCCESS && n != 5) error = kIOReturnUnsupported;
        if (error == kIOReturnUnsupported && !std::exchange(told_, true)) printf("the kernel gives no buffer for the host's port %u\n", display + 1), fflush(stdout);
        if (error == kIOReturnNotReady || error == kIOReturnUnsupported) return HostMonitors::Answer::NoMonitor;
        return error == KERN_SUCCESS ? HostMonitors::Answer::Yes : HostMonitors::Answer::Wait;
    }
    bool flip(uint32_t display, uint32_t index) override {
        const uint64_t in[3] = {WF_SCANOUT_FLIP, index, display};
        uint64_t out[5];
        uint32_t n = 5;
        return IOConnectCallScalarMethod(connection_, WF_SEL_SCANOUT, in, 3, out, &n) == KERN_SUCCESS;
    }
    void display(uint64_t what, uint64_t argument, const wf_display *monitor, uint64_t out[2]) override {
        const uint64_t in[2] = {what, argument};
        uint32_t n = 2;
        const kern_return_t error = IOConnectCallMethod(connection_, WF_SEL_DISPLAY, in, 2, monitor, monitor ? sizeof *monitor : 0, out, &n, nullptr, nullptr);
        if (error != KERN_SUCCESS) fail("the kernel's display doesn't answer (%u: 0x%x)", unsigned(what), unsigned(error));
    }

private:
    io_connect_t connection_;
    bool told_ = false;
};

} // namespace windfall::displays
