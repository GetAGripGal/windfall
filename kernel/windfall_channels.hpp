// SPDX-License-Identifier: MIT
#pragma once
// Which client has which of an Nvidia card's channels, and how much room its ring has. The first channel is everyone's, for
// SUBMIT; each of the others belongs to one client that PUSHes. No kernel calls: ci/kernel/turns_test.cpp runs it as it is.
#include "windfall_nvidia.h"

namespace windfall {

struct Channel {
    const void *client; // null: free, or what a client that is gone left on the card still runs
    uint32_t put;       // the ring's next entry
    uint32_t seq, base; // the last fence, and the one before this client's first
    uint32_t seen;      // the newest that has come
    uint16_t after[WF_NV_RING_ENTRIES]; // where the ring stood behind each fence that may be pending
};
struct Channels {
    Channel channel[WF_NV_MAX_CHANNELS];
    uint32_t count, stride;
};

inline Channel *channel_of(Channels &c, const void *client) {
    for (uint32_t i = 1; client && i < c.count; ++i)
        if (c.channel[i].client == client) return &c.channel[i];
    return nullptr;
}

// What the card's memory says about the fence, unless that can't be: after a program's read where nothing is mapped, other reads
// give 0xbad0ac.. for a moment too.
inline uint32_t channel_seen(Channel &c, uint32_t says) {
    if (says - c.seen <= c.seq - c.seen) c.seen = says;
    return c.seen;
}

// After the fence, entries that the card hasn't read yet and that may not be overwritten. One entry always stays free: a
// full ring would look empty.
inline bool channel_room(const Channel &c, uint32_t fence, uint32_t entries) {
    const uint32_t used = (c.put - c.after[fence % WF_NV_RING_ENTRIES]) % WF_NV_RING_ENTRIES;
    return entries < WF_NV_RING_ENTRIES - used;
}

} // namespace windfall
