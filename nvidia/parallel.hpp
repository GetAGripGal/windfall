// SPDX-License-Identifier: MIT
#pragma once
// Work on pictures by several CPU cores: a 4K one is 12 MB, which takes one core as long as the card needs to decode it
#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#endif

namespace windfall::nvidia {

// Calls work(first, end) for bands of lines that together are `lines`; each begins at a multiple of 16. Comes back when all are done
template <class F> void in_bands(uint32_t lines, const F &work) {
    constexpr uint32_t kMost = 8, kLeast = 128;
    const uint32_t bands = std::clamp(lines / kLeast, 1u, kMost), each = ((lines + bands - 1) / bands + 15) & ~15u;
    struct Job { const F &work; uint32_t lines, each; } job{work, lines, each};
    const auto band = [](void *of, size_t i) {
        const Job &j = *static_cast<const Job *>(of);
        const uint32_t first = std::min(uint32_t(i) * j.each, j.lines), end = std::min(first + j.each, j.lines);
        if (first < end) j.work(first, end);
    };
#if defined(__APPLE__)
    if (bands > 1) return dispatch_apply_f(bands, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), &job, band);
#endif
    for (uint32_t i = 0; i < bands; ++i) band(&job, i);
}

// Work that goes on beside the caller, piece by piece, until wait()
class Beside {
public:
    Beside() = default;
    Beside(const Beside &) = delete;
    ~Beside() { wait(); }
#if defined(__APPLE__)
    template <class F> void add(F work) {
        dispatch_group_async_f(group_, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), new F(std::move(work)), [](void *of) {
            const std::unique_ptr<F> f(static_cast<F *>(of));
            (*f)();
        });
    }
    void wait() { dispatch_group_wait(group_, DISPATCH_TIME_FOREVER); }

private:
    struct Group { // released in the end, with or without ARC
        dispatch_group_t it = dispatch_group_create();
#if !__has_feature(objc_arc)
        ~Group() { dispatch_release(it); }
#endif
        operator dispatch_group_t() const { return it; }
    } group_;
#else
    template <class F> void add(F work) { work(); }
    void wait() {}
#endif
};

} // namespace windfall::nvidia
