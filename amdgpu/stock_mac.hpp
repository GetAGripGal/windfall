// SPDX-License-Identifier: MIT
#pragma once
// A started card back to how it is after power-on, on a stock Mac (hosts/mac): before the Mac sleeps or restarts, and for the
// next start after one that failed. Its security processor starts once per reset, and only the right kind of reset ends it:
// Navi 32 and 48 have to do one themselves (mode 1), which loses their PCI configuration. For Navi 22 a reset of the bus is
// enough, and a Navi 48's link stayed down after both. Polaris has no such processor: its bus reset hasn't been tried yet.
#include "gfx10.hpp"

#include <cstdio>

namespace windfall::amdgpu {

struct StockMac {
    std::function<bool(uint64_t)> ask;                                  // WF_SEL_RESET with one of WF_RESET_*
    bool (*started)(const Bus &) = nullptr;                             // whether the PSP runs. None on Polaris
    bool (*wait_boot)(const Bus &) = nullptr;                           // with started
    int (*reset)(const Bus &, const std::function<bool()> &) = nullptr; // the card's own reset, where the bus's isn't enough
};

inline bool to_power_on(const Bus &bus, const StockMac &mac) {
    if (mac.reset) {
        if (!mac.ask(WF_RESET_STOP)) return printf("The driver could not stop the card's work\n"), false;
        return !mac.reset(bus, [&] { return mac.ask(WF_RESET_RESTORE); });
    }
    if (!mac.ask(WF_RESET_BUS)) return printf("The driver could not reset the card\n"), false;
    if (mac.started) {
        if (!mac.wait_boot(bus)) return printf("The card's own boot firmware did not finish after the reset\n"), false;
        if (mac.started(bus)) return printf("The PSP still runs after the reset\n"), false;
    } else if (const uint32_t mib = bus.rd(bus.cookie, 0x150a)) { // mmCONFIG_MEMSIZE
        return printf("CONFIG_MEMSIZE is still 0x%x after the reset\n", mib), false;
    }
    printf("The card is as after power-on\n");
    return true;
}

} // namespace windfall::amdgpu
