// SPDX-License-Identifier: MIT
// Frames of one program that fills the monitor, straight from VRAM (include/rx_scanout.h, the RV_RXD paths; the other side is
// renderer/metal/rwa/malum_direct.h): an app's, or macOS's whole desktop if the card draws it. For any card: `DirectScreen` is
// all that differs. The virtual display's own frames are back when the program ends, or an app shows nothing for a second.
#pragma once
#include "rx_scanout.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <functional>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace windfall_desktop {

struct DirectScreen {
    uint32_t width = 0, height = 0, pitch = 0; // pitch in bytes
    uint64_t lent = 0;                         // RV_RXD_LENT: the only memory it can show, 0 for any
    std::function<bool()> latched;             // no flip is under way
    std::function<void(uint32_t index, uint64_t mc)> flip; // at the next vertical blank; mc: as the program gave it
    std::function<void()> home;                // back to the virtual display's own frames, the next of which must be whole
};

class DirectFrames {
public:
    uint64_t shown = 0; // so far
    // After step(): the virtual display's frames are on, and one of a program's waits. Whoever flips to the former must let the next
    // flip be the program's: else one of theirs is under way at every step, and the program never gets the monitor
    bool waiting = false;
    // macOS draws many a picture of the desktop in two steps, up to 6 ms apart (measured), and both come here as frames: the first
    // lacks parts of windows. If the renderer says which frames are finished pictures, others are shown only when no such one has
    // come for `atMost`. If not, a frame is shown when none has followed for `settles`, or after `atMost`. Seconds
    double settles = 0.008, atMost = 0.04;
    // `ticks`: mach_absolute_time(), or what a test has. True while a program's frames are on the monitor
    // alone: no other display has this one's size
    bool step(const DirectScreen &s, uint64_t ticks, bool alone = true, const char *path = RV_RXD_PATH, const char *ackPath = RV_RXD_ACK_PATH) {
        waiting = false;
        timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        const double now = double(ts.tv_sec) + double(ts.tv_nsec) / 1e9;
        if (!ack_) {
            if (!(ack_ = static_cast<RvRxsAck *>(map(ackPath, true)))) return false;
            memset(ack_, 0, sizeof *ack_);
            ack_->reserved[0] = s.width | uint64_t(s.height) << 32;
            ack_->reserved[1] = s.lent;
            ack_->version = RV_RXS_VERSION, ack_->magic = RV_RXS_ACK_MAGIC;
        }
        say(ack_->promises, !alone);
        __atomic_store_n(&ack_->beat, ticks, __ATOMIC_RELEASE);
        if (!on_ && now - opened_ >= 0.5) reopen(path, now); // another program may have made a new file
        if (!f_) return false;
        const bool latched = s.latched();
        if (!live(s, now)) {
            if (on_) {
                s.home();
                on_ = false;
            } else if (gen_ && latched) { // nothing of the program's is on screen any more
                gen_ = taken_ = pending_ = 0;
                say(ack_->pending, 0), say(ack_->taken, 0), say(ack_->generation, 0);
            }
            return false;
        }
        const uint64_t g0 = __atomic_load_n(&f_->generation, __ATOMIC_ACQUIRE);
        waiting = !on_ && head_ > (g0 == gen_ ? taken_ : 0);
        if (g0 != gen_) {
            taken_ = pending_ = 0;
            say(ack_->pending, 0), say(ack_->taken, 0), say(ack_->generation, g0);
            gen_ = g0;
            return on_;
        }
        if (pending_ && latched) {
            taken_ = pending_, pending_ = 0, ++shown;
            say(ack_->taken, taken_), say(ack_->pending, 0);
        }
        if (pending_ || !latched || head_ <= taken_) return on_;
        uint64_t next = head_;
        if (f_->reserved[0] == 1 && now - waits_ < atMost) {
            const uint64_t whole = __atomic_load_n(&f_->reserved[1], __ATOMIC_ACQUIRE);
            if (whole > taken_) next = whole;
            else if (whole || now - newest_ < settles) return on_;
        }
        const RvRxsFrame &r = f_->ring[next % RV_RXS_RING];
        const uint32_t index = __atomic_load_n(&r.index, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&r.seq, __ATOMIC_ACQUIRE) != next || index >= RV_RXS_BUFFERS || (s.lent && index >= RV_RXD_LENT_COUNT(s.lent))) return on_;
        say(ack_->pending, next);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (__atomic_load_n(&f_->owner[index], __ATOMIC_SEQ_CST) != next) { // it is being written again
            say(ack_->pending, 0);
            return on_;
        }
        s.flip(index, f_->mc[index]);
        if (next != head_) waits_ = now; // for the picture that the newest frame is a part of
        pending_ = next;
        waiting = false;
        return on_ = true;
    }

private:
    static void *map(const char *path, bool write) {
        const int fd = ::open(path, write ? O_RDWR | O_CREAT | O_NOFOLLOW : O_RDONLY | O_NOFOLLOW, 0644);
        struct stat st{};
        void *p = MAP_FAILED;
        if (fd >= 0 && (!write || !ftruncate(fd, RV_RXS_FILE_BYTES)) && !fstat(fd, &st) && st.st_size >= RV_RXS_FILE_BYTES)
            p = mmap(nullptr, RV_RXS_FILE_BYTES, write ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
        if (fd >= 0) ::close(fd);
        return p == MAP_FAILED ? nullptr : p;
    }
    static void say(uint64_t &field, uint64_t v) { __atomic_store_n(&field, v, __ATOMIC_SEQ_CST); }
    void reopen(const char *path, double now) {
        const bool first = opened_ < 0;
        opened_ = now;
        struct stat st{};
        if (stat(path, &st) || (f_ && st.st_ino == inode_)) return;
        const auto *f = static_cast<const RvRxsFile *>(map(path, false));
        if (!f) return;
        if (f_) munmap(const_cast<RvRxsFile *>(f_), RV_RXS_FILE_BYTES);
        f_ = f, inode_ = st.st_ino, newest_ = -1;
        head_ = first ? f->head : 0; // an earlier program's
    }
    bool live(const DirectScreen &s, double now) {
        if (f_->magic != RV_RXS_MAGIC || f_->version != RV_RXS_VERSION || !__atomic_load_n(&f_->active, __ATOMIC_ACQUIRE)) return false;
        if (f_->width != s.width || f_->height != s.height || f_->pitch != s.pitch || f_->format) return false;
        const uint64_t h = __atomic_load_n(&f_->head, __ATOMIC_ACQUIRE);
        if (h != head_) {
            if (head_ <= taken_ || head_ == pending_ || h < head_) waits_ = now; // the first that no flip is for
            head_ = h, newest_ = now;
        }
        const bool stays = f_->reserved[0] == 1 && h;
        if (stays && ack_->promises) return false;
        // The desktop's renderer is another user's: EPERM says that it is there
        return (stays || (newest_ >= 0 && now - newest_ < 1)) && f_->pid > 0 && (!kill(f_->pid, 0) || errno == EPERM);
    }

    const RvRxsFile *f_ = nullptr;
    RvRxsAck *ack_ = nullptr;
    ino_t inode_ = 0;
    uint64_t gen_ = 0, taken_ = 0, pending_ = 0, head_ = 0;
    double newest_ = -1, waits_ = -1, opened_ = -1; // when the last frame came, and the first that no flip is for; when the file was looked for
    bool on_ = false;
};

} // namespace windfall_desktop
