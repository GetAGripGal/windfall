// SPDX-License-Identifier: MIT
#include "video_service.hpp"
#include "../video/client.hpp"

#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fcntl.h>
#include <poll.h>
#include <string_view>
#include <mutex>
#include <sys/mman.h>

namespace windfall::nvidia {
namespace {

namespace wire = windfall::video;

// What a stream shares with its program, which can write there at any time: read everything once
struct SharedMemory {
    uint8_t *at = nullptr;
    size_t bytes = 0;
    int file = -1;
    wire::Reply reply;

    SharedMemory(uint64_t picture, uint64_t bitstream) : bytes((picture + bitstream) * wire::kSlots) {
        static std::atomic<uint32_t> count{0};
        const std::string name = "/windfall.video." + std::to_string(getpid()) + "." + std::to_string(count++);
        shm_unlink(name.c_str());
        file = shm_open(name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
        shm_unlink(name.c_str());
        void *map = file < 0 || ftruncate(file, off_t(bytes)) ? MAP_FAILED : mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
        if (map == MAP_FAILED) {
            perror("Video: shared memory");
            return;
        }
        at = static_cast<uint8_t *>(map);
        for (uint32_t i = 0; i < wire::kSlots; ++i) reply.pictures[i] = i * picture, reply.bitstream[i] = wire::kSlots * picture + i * bitstream;
        reply.shared = wire::EVERYTHING;
    }
    ~SharedMemory() {
        if (at) munmap(at, bytes);
        if (file >= 0) close(file);
    }
    SharedMemory(const SharedMemory &) = delete;
};

uint64_t now_us() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000 + uint64_t(t.tv_nsec) / 1000;
}

int listen_at(const char *path) { // -1: errno says why
    sockaddr_un a;
    const int fd = wire::address_of(path, a) ? socket(AF_UNIX, SOCK_STREAM, 0) : (errno = ENAMETOOLONG, -1);
    if (fd < 0) return -1;
    unlink(path);
    if (!bind(fd, reinterpret_cast<const sockaddr *>(&a), sizeof a) && !chmod(path, 0666) && !::listen(fd, 16)) return fd;
    const int error = errno;
    close(fd);
    return errno = error, -1;
}
bool same_user(int fd) {
#ifdef __APPLE__
    uid_t user;
    gid_t group;
    return !getpeereid(fd, &user, &group) && user == geteuid();
#else
    return fd >= 0; // the simulator
#endif
}

} // namespace

VideoService::VideoService(VideoEngines &engines, const VideoMemory &memory, const char *path) : engines_(engines), memory_(memory) {
    if (!open_door(path)) fail("the video service at %s: %s", path, strerror(errno));
    thread_ = std::thread([this] { listen(); });
}
VideoService::~VideoService() {
    quit_ = true;
    thread_.join();
    for (Peer &p : peers_) {
        if (!p.done) shutdown(p.fd, SHUT_RDWR);
        p.thread.join(), close(p.fd);
    }
    for (const Door &d : doors_) unlink(d.path.c_str()), close(d.fd); // no thread is left that could open more
}

bool VideoService::open_door(const std::string &path) {
    const std::lock_guard lock(doorMutex_);
    for (const Door &d : doors_)
        if (d.path == path) {
            const int fd = wire::connect_to(path.c_str()); // still there?
            if (fd >= 0) return close(fd), true;
        }
    const int fd = doors_.size() < 32 ? listen_at(path.c_str()) : (errno = EMFILE, -1);
    if (fd >= 0) doors_.push_back({path, fd});
    return fd >= 0;
}

void VideoService::listen() {
    std::vector<pollfd> polled;
    while (!quit_) {
        polled.clear();
        {
            const std::lock_guard lock(doorMutex_);
            for (const Door &d : doors_) polled.push_back({d.fd, POLLIN, 0});
        }
        int fd = -1;
        if (poll(polled.data(), nfds_t(polled.size()), 200) > 0)
            for (const pollfd &p : polled)
                if (p.revents & POLLIN && (fd = accept(p.fd, nullptr, nullptr)) >= 0) break;
        peers_.remove_if([](Peer &peer) { return peer.done && (peer.thread.join(), close(peer.fd), true); });
        if (fd < 0) continue;
        if (peers_.size() >= 16) {
            close(fd);
            continue;
        }
#ifdef SO_NOSIGPIPE
        const int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        Peer &peer = peers_.emplace_back(fd);
        peer.thread = std::thread([this, &peer] {
            stream(peer.fd);
            shutdown(peer.fd, SHUT_RDWR); // now, for its program; the descriptor goes with the thread
            peer.done = true;
        });
    }
}

void VideoService::stream(int fd) {
    wire::Request q;
    if (!wire::receive_all(fd, &q, sizeof q) || q.version != wire::kVersion) return;
    char door[wire::kDoorBytes];
    if (q.what == wire::DOOR && same_user(fd) && wire::receive_all(fd, door, sizeof door)) { // `windfall-amdgpu video-door`
        door[sizeof door - 1] = 0;
        wire::Reply r;
        r.ok = std::string_view(door).ends_with(wire::kDoor) && open_door(door); // it replaces a file of that name, and no other
        wire::send_all(fd, &r, sizeof r);
    }
    if (q.what == wire::OPEN && vcn::usable(q.format)) encode(fd, q.format);
    if (q.what == wire::OPEN_DECODER && vcn::usable(q.coded)) decode(fd, q.coded);
    fflush(stdout);
}

void VideoService::encode(int fd, const vcn::Format &f) {
    EncodeSession session(engines_, memory_, streams_++, f);
    SharedMemory shared(session.layout().input, session.layout().bitstream);
    const bool ok = shared.at && session.open();
    const auto head = video::parameter_sets(f);
    wire::Reply r = shared.reply;
    r.ok = ok, r.parameters = uint32_t(head.size());
    if (!ok) printf("Video: no room for %ux%u\n", f.width, f.height), r = {};
    if (!wire::send_all(fd, &r, sizeof r) || !ok || !wire::send_file(fd, shared.file) || !wire::send_all(fd, head.data(), head.size())) return;
    printf("Video: %s, %ux%u at %.2f fps, %u kbit/s\n", f.hevc ? "HEVC" : "H.264", f.width, f.height, double(f.fpsNum) / f.fpsDen, f.bitrate / 1000);
    fflush(stdout);
    // This thread prepares pictures, a second one has them encoded and answers: a program that asks for the next one early keeps the
    // engine busy
    struct Job { uint32_t slot, key, input; };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Job> jobs;
    uint32_t inFlight = 0, pictures = 0, frames = 0;
    bool over = false, gone = false;
    uint64_t preparing = 0, busy = 0, bytes = 0;
    std::thread encoder([&] {
        for (;;) {
            Job j;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] { return over || !jobs.empty(); });
                if (jobs.empty()) return;
                j = jobs.front(), jobs.pop_front();
            }
            const uint64_t begin = now_us();
            bool key = false;
            wire::Reply a;
            a.bytes = session.encode_input(j.input, j.key, shared.at + shared.reply.bitstream[j.slot], key);
            a.ok = a.bytes != 0, a.key = key;
            if (!a.ok) printf("Video: %s\n", session.problem().c_str()), fflush(stdout);
            busy += now_us() - begin, frames += a.ok, bytes += a.bytes;
            const bool sent = wire::send_all(fd, &a, sizeof a);
            const std::lock_guard lock(mutex);
            --inFlight, gone |= !sent;
            changed.notify_all();
        }
    });
    for (wire::Request q; wire::receive_all(fd, &q, sizeof q) && q.version == wire::kVersion && q.what == wire::ENCODE && q.slot < wire::kSlots;) {
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return gone || inFlight < EncodeSession::kInputs; });
            if (gone) break;
            ++inFlight;
        }
        const uint32_t input = pictures++ % EncodeSession::kInputs;
        const uint64_t begin = now_us();
        session.prepare(input, shared.at + shared.reply.pictures[q.slot]);
        preparing += now_us() - begin;
        const std::lock_guard lock(mutex);
        jobs.push_back({q.slot, q.key, input});
        changed.notify_all();
    }
    {
        const std::lock_guard lock(mutex);
        over = true;
        if (gone) jobs.clear();
    }
    changed.notify_all();
    encoder.join();
    if (frames) printf("Video: %u frames, %.2f ms each to prepare, %.2f to encode, %.2f of them on the card, %llu KiB\n", frames, double(preparing) / 1e3 / frames, double(busy) / 1e3 / frames, double(session.card_us()) / 1e3 / frames, static_cast<unsigned long long>(bytes >> 10));
}

void VideoService::decode(int fd, const vcn::CodedFormat &f) {
    DecodeSession session(engines_, memory_, streams_++, f);
    SharedMemory shared(session.layout().output, session.layout().bitstream);
    const bool ok = shared.at && session.open();
    wire::Reply r = shared.reply;
    r.ok = ok;
    if (!ok) printf("Video: no room to decode %ux%u\n", f.width, f.height), r = {};
    if (!wire::send_all(fd, &r, sizeof r) || !ok || !wire::send_file(fd, shared.file)) return;
    printf("Video: decoding %s, %ux%u, %u bits, %u surfaces\n", f.hevc ? "HEVC" : "H.264", f.width, f.height, f.bits, f.slots);
    fflush(stdout);
    uint32_t frames = 0, damaged = 0;
    uint64_t busy = 0;
    const auto picture = std::make_unique<vcn::Picture>();
    for (wire::Request q; wire::receive_all(fd, &q, sizeof q) && q.version == wire::kVersion && q.what == wire::DECODE && q.slot < wire::kSlots &&
                          wire::receive_all(fd, picture.get(), sizeof *picture);) {
        const uint64_t begin = now_us();
        r = {};
        r.ok = session.decode(shared.at + shared.reply.bitstream[q.slot], *picture, shared.at + shared.reply.pictures[q.slot]);
        if (!session.problem().empty() && (!r.ok || !damaged++)) printf("Video: %s\n", session.problem().c_str()), fflush(stdout);
        busy += now_us() - begin, frames += r.ok;
        if (!wire::send_all(fd, &r, sizeof r)) break;
    }
    if (frames) printf("Video: %u frames, %.2f ms each to decode, %.2f of them on the card, %u damaged\n", frames, double(busy) / 1e3 / frames, double(session.card_us()) / 1e3 / frames, damaged);
}

} // namespace windfall::nvidia
