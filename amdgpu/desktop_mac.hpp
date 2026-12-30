// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>

namespace windfall_desktop {

struct Target {
    volatile uint32_t *fb; // scanout surface in the VRAM aperture
    uint32_t width, height, pitch;
    void (*flush)(void *cookie); // makes CPU writes visible to scanout (HDP flush)
    void *cookie;
    // Optional GPU path: copies the rectangles {x, y, w, h} of a BGRA frame into
    // the scanout surface and returns 1 when they have landed; 0 = failed (the
    // tool falls back to CPU stores for good).
    int (*copy_rects)(void *cookie, const uint8_t *base, size_t stride, const uint32_t (*rects)[4],
                      unsigned count) = nullptr;
    bool (*ready)(void *cookie) = nullptr; // copy_rects wouldn't wait for the monitor to take the picture before
    // Optional: shows the picture that copy_rects left waiting for the monitor; true: it still waits, call again in a moment
    bool (*present)(void *cookie) = nullptr;
    void (*gpu_stats)(void *cookie, double *gpuMs, uint64_t *submits) = nullptr;
    void (*home)(void *cookie) = nullptr; // shows fb again, if copy_rects shows frames elsewhere
    // Optional: one program's own frames, shown from VRAM in the desktop's place. Called often, on the frames' queue;
    // true while they are on the monitor; *shown counts them, *waiting: one can't get there while others flip. alone: no other display of the Mac's has this size.
    bool (*direct)(void *cookie, bool alone, uint64_t *shown, bool *waiting) = nullptr;
    // Optional: the pointer over such frames, which don't have macOS's in them. x, y: of the picture's corner. image: null if it
    // is the same as before, or kPointerSide x kPointerSide premultiplied BGRA pixels
    void (*pointer)(void *cookie, bool on, int32_t x, int32_t y, const uint32_t *image) = nullptr;
    static constexpr uint32_t kPointerSide = 128;
    const char *name = "Radeon RX 460 (PCIe1)"; // of the virtual display, and its product
    uint32_t vendor = 0x1002, product = 0x67ef;
    uint32_t serial = 0x0460; // of the virtual display: the same for the same monitor
    uint32_t hz = 60; // of the virtual display: macOS draws it this often
    double seconds = 0; // stop after this long (0: until Ctrl-C)
    bool only = false; // the Mac's other displays are off meanwhile
    bool capture_main = false; // diagnostic: show the main display's frames instead of the virtual display's
};

// Runs until Ctrl-C. Returns only on failure. fps: at most so many pictures a second, 0: all that macOS draws
int run(const Target &target, double fps, bool left);

} // namespace windfall_desktop
