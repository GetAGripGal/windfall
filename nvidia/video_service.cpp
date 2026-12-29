// SPDX-License-Identifier: MIT
#include "video_service.hpp"
#include "../video/client.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <poll.h>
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

} // namespace

VideoService::VideoService(VideoEngines &engines, const VideoMemory &memory, const char *path) : engines_(engines), memory_(memory), path_(path) {
    sockaddr_un a;
    listener_ = wire::address_of(path, a) ? socket(AF_UNIX, SOCK_STREAM, 0) : -1;
    unlink(path);
    if (listener_ < 0 || bind(listener_, reinterpret_cast<const sockaddr *>(&a), sizeof a) || chmod(path, 0666) || ::listen(listener_, 16)) {
        const std::string error = strerror(errno);
        if (listener_ >= 0) close(listener_);
        fail("the video service at %s: %s", path, error.c_str());
    }
    thread_ = std::thread([this] { listen(); });
}
VideoService::~VideoService() {
    quit_ = true;
    thread_.join();
    unlink(path_.c_str()), close(listener_);
    for (Peer &p : peers_) {
        if (!p.done) shutdown(p.fd, SHUT_RDWR);
        p.thread.join(), close(p.fd);
    }
}

void VideoService::listen() {
    while (!quit_) {
        pollfd p{listener_, POLLIN, 0};
        const int fd = poll(&p, 1, 200) > 0 ? accept(listener_, nullptr, nullptr) : -1;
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
    uint32_t frames = 0;
    uint64_t busy = 0, bytes = 0;
    for (wire::Request q; wire::receive_all(fd, &q, sizeof q) && q.version == wire::kVersion && q.what == wire::ENCODE && q.slot < wire::kSlots;) {
        const uint64_t begin = now_us();
        bool key = false;
        r = {};
        r.bytes = session.encode(shared.at + shared.reply.pictures[q.slot], q.key, shared.at + shared.reply.bitstream[q.slot], key);
        r.ok = r.bytes != 0, r.key = key;
        if (!r.ok) printf("Video: %s\n", session.problem().c_str()), fflush(stdout);
        busy += now_us() - begin, frames += r.ok, bytes += r.bytes;
        if (!wire::send_all(fd, &r, sizeof r)) break;
    }
    if (frames) printf("Video: %u frames, %.2f ms each to encode, %.2f of them on the card, %llu KiB\n", frames, double(busy) / 1e3 / frames, double(session.card_us()) / 1e3 / frames, static_cast<unsigned long long>(bytes >> 10));
}

void VideoService::decode(int fd, const vcn::CodedFormat &f) {
    DecodeSession session(engines_, memory_, streams_++, f);
    SharedMemory shared(session.layout().output, session.layout().bitstream);
    const bool ok = f.bits == 8 && shared.at && session.open(); // 10 bits: the references are read as 8-bit samples
    wire::Reply r = shared.reply;
    r.ok = ok;
    if (f.bits != 8) printf("Video: 10 bits aren't decoded right on this card yet\n"), r = {};
    else if (!ok) printf("Video: no room to decode %ux%u\n", f.width, f.height), r = {};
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
