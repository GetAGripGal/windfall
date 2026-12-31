// SPDX-License-Identifier: MIT
#include "shared_test.hpp"
#include "../amdgpu/paco_nvidia.h"
#include "shaders/metal_kernels.hpp"
#include "shaders/metal_kernels_blackwell.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace windfall::nvidia {
namespace {

constexpr uint32_t kCanary = 0xdeadbeef;
// The card's own version of the kernels and of what describes a texture. The texture's layout is the same for both.
struct File { const uint32_t *words; size_t bytes; };
struct Made {
    File positions, fill, copy, plane, readWrite, sample;
    const uint32_t (*headers)[8];
    uint32_t addressWord; // of a header, where a texture's address starts
};
template <size_t N> constexpr File file(const uint32_t (&words)[N]) { return {words, sizeof words}; }
#define MADE(from, addressWord) {file(from::kPositions), file(from::kFill), file(from::kCopy), file(from::kPlane), file(from::kReadWrite), file(from::kSample), from::kTextureHeaders, addressWord}
constexpr Made kAmpere = MADE(metal, 1), kBlackwell = MADE(metal_blackwell, 0);
constexpr bool same_texture() {
    bool same = std::size(metal::kTexturePlanes) == std::size(metal_blackwell::kTexturePlanes) && std::size(metal::kTextureHeaders) == std::size(metal_blackwell::kTextureHeaders) &&
                metal::kTextureBytes == metal_blackwell::kTextureBytes && metal::kTextureWidth == metal_blackwell::kTextureWidth && metal::kTextureHeight == metal_blackwell::kTextureHeight;
    for (size_t i = 0; same && i < std::size(metal::kTexturePlanes); i++) {
        const auto &a = metal::kTexturePlanes[i];
        const auto &b = metal_blackwell::kTexturePlanes[i];
        same = a.offset == b.offset && a.rowBytes == b.rowBytes && a.yLog2 == b.yLog2 && a.blockLog2 == b.blockLog2;
    }
    for (int i = 0; i < 8; i++) same = same && metal::kSamplerHeaders[0][i] == metal_blackwell::kSamplerHeaders[0][i] && metal::kSamplerHeaders[1][i] == metal_blackwell::kSamplerHeaders[1][i];
    return same;
}
static_assert(same_texture());

struct Kernel {
    paco_header h;
    uint64_t address;
};
struct Binding { uint64_t address, size; };

class Client {
public:
    Client(Bus &bus, Compute &compute, const Compute::Handoff &in) : made(compute.generation() == Generation::Blackwell ? kBlackwell : kAmpere), bus_(bus), compute_(compute), in_(in), put_(in[2]), next_(in[6]) {}

    const Made &made;
    uint64_t alloc(uint64_t size) { // an offset in VRAM
        const uint64_t at = next_;
        next_ += (size + 0xffff) & ~0xffffull;
        if (next_ > in_[6] + in_[7]) fail("the test needs more VRAM than the CPU can see");
        return at;
    }
    void sync(const Compute::Buffer &host) { bus_.sync(host.host.cpu, host.size); }
    uint64_t address(uint64_t vram) const { return in_[5] + vram; }
    uint64_t last_vram() const { return (in_[13] - 16) << 20; } // the end of what clients get
    void write(uint64_t vram, const void *data, size_t size) {
        for (size_t i = 0; i < size; i += 4) {
            uint32_t v;
            memcpy(&v, static_cast<const uint8_t *>(data) + i, 4);
            bus_.bar1_wr32(vram + i, v);
        }
    }
    std::vector<uint32_t> read(uint64_t vram, size_t words) {
        std::vector<uint32_t> v(words);
        for (size_t i = 0; i < words; i++) v[i] = bus_.bar1_rd32(vram + i * 4);
        return v;
    }
    Kernel load(const File &file) {
        Kernel k;
        memcpy(&k.h, file.words, sizeof k.h);
        if (k.h.magic != PACO_MAGIC || k.h.version != PACO_VERSION || sizeof k.h + k.h.code_dw * 4 > file.bytes || k.h.scratch_bytes_per_wave) fail("a damaged kernel");
        const uint64_t at = alloc(k.h.code_dw * 4 + 4096);
        write(at, reinterpret_cast<const uint8_t *>(file.words) + sizeof k.h, k.h.code_dw * 4);
        k.address = address(at);
        return k;
    }

    // --- a client's commands
    void dispatch(const Kernel &k, const std::vector<Binding> &buffers, paco_nv_grid g) {
        std::vector<uint32_t> table;
        for (const Binding &b : buffers) table.insert(table.end(), {uint32_t(b.address), uint32_t(b.address >> 32), uint32_t(b.size), 0});
        dispatch_table(k, table, g);
    }
    void dispatch_table(const Kernel &k, const std::vector<uint32_t> &table, paco_nv_grid g) {
        std::copy(k.h.local, k.h.local + 3, g.local);
        const uint32_t tableBytes = uint32_t(table.size() * 4), size = paco_nv_block_bytes(k.h.gfx, tableBytes);
        const bool first = commands_.empty();
        uint32_t barrier[WF_NV_BARRIER_DWORDS], tables[WF_NV_TABLES_DWORDS];
        commands_.insert(commands_.end(), barrier, barrier + wf_nv_barrier(barrier, first));
        if (first && headers_) commands_.insert(commands_.end(), tables, tables + wf_nv_tables(tables, headers_, headerCount_, samplers_, samplerCount_));
        for (uint64_t i = 0; i < paco_nv_launches(&g); i++) {
            std::vector<uint32_t> block(size / 4);
            const uint64_t at = piece(size);
            paco_nv_block(block.data(), address(at), i, &k.h, k.address, &g, table.data(), tableBytes);
            write(at, block.data(), size);
            uint32_t launch[WF_NV_LAUNCH_DWORDS];
            commands_.insert(commands_.end(), launch, launch + wf_nv_launch(k.h.gfx, launch, address(at)));
        }
    }
    void texture_tables(uint64_t headers, uint32_t headerCount, uint64_t samplers, uint32_t samplerCount) { // from the next submission on
        headers_ = headers, headerCount_ = headerCount, samplers_ = samplers, samplerCount_ = samplerCount;
    }
    Binding bytes(const void *data, size_t size) {
        const uint64_t at = piece(uint32_t(size));
        write(at, data, size);
        return {address(at), size};
    }
    void submit() {
        const uint64_t at = piece(uint32_t(commands_.size() * 4));
        write(at, commands_.data(), commands_.size() * 4);
        ring(address(at), uint32_t(commands_.size()));
        commands_.clear();
    }

    // --- the kernel's part
    void wait() { wait(value_); }
    void wait(uint32_t value) {
        for (const uint64_t end = bus_.now_us() + 5000000; int32_t(bus_.bar1_rd32(in_[3] + kFence) - value) < 0;) {
            compute_.watch(0);
            if (bus_.now_us() > end) fail("no fence %u after 5 s (at %u)", value, bus_.bar1_rd32(in_[3] + kFence));
            bus_.delay_us(10);
        }
        bus_.barrier();
    }

private:
    static constexpr uint32_t kFence = 64;
    void ring(uint64_t commands, uint32_t words) {
        if ((value_ + 1 - bus_.bar1_rd32(in_[3] + kFence)) * 2 >= WF_NV_RING_ENTRIES) wait(value_ - 100);
        const auto entry = [&](uint64_t v) {
            write(in_[0] + put_ * 8, &v, 8);
            put_ = (put_ + 1) % WF_NV_RING_ENTRIES;
        };
        entry(wf_nv_entry(commands, words));
        const uint64_t slot = in_[0] + WF_NV_PUSH + put_ * WF_NV_PUSH_SLOT;
        uint32_t fence[WF_NV_FENCE_DWORDS];
        wf_nv_fence(fence, address(in_[3] + kFence), ++value_);
        write(slot, fence, sizeof fence);
        entry(wf_nv_entry(address(slot), WF_NV_FENCE_DWORDS));
        bus_.barrier();
        bus_.bar1_rd32(slot);
        bus_.bar1_wr32(in_[9] + WF_NV_GP_PUT, uint32_t(put_));
        bus_.barrier();
        bus_.bar1_rd32(in_[9] + WF_NV_GP_PUT);
        bus_.wr32(WF_NV_DOORBELL, uint32_t(in_[10]));
    }
    uint64_t piece(uint32_t size) { // of memory that is used anew once everything before is done
        size = (size + 255) & ~255u;
        if (!arena_) arena_ = alloc(kArena);
        if (used_ + size > kArena) {
            if (!commands_.empty()) fail("too much in one submission");
            wait();
            used_ = 0;
        }
        used_ += size;
        return arena_ + used_ - size;
    }

    static constexpr uint32_t kArena = 1 << 20;
    Bus &bus_;
    Compute &compute_;
    const Compute::Handoff in_;
    uint64_t put_, next_, arena_ = 0;
    uint64_t headers_ = 0, samplers_ = 0;
    uint32_t headerCount_ = 0, samplerCount_ = 0, used_ = 0, value_ = 0;
    std::vector<uint32_t> commands_;
};

uint32_t pack(uint32_t x, uint32_t y, uint32_t z) { return x | y << 12 | z << 22; }

// Every thread knows where it is, also in the partial threadgroups at the edges, and they share their threadgroup's memory.
void positions(Client &c, const Kernel &k, uint32_t nx, uint32_t ny, uint32_t nz) {
    const uint32_t n[] = {nx, ny, nz}, *l = k.h.local;
    paco_nv_grid g{};
    for (int i = 0; i < 3; i++) g.groups[i] = (n[i] + l[i] - 1) / l[i], g.partial[i] = n[i] % l[i];
    const size_t words = size_t(nx) * ny * nz * 8;
    const uint64_t out = c.alloc((words + 8) * 4);
    c.write(out, std::vector<uint32_t>(words + 8, kCanary).data(), (words + 8) * 4);
    c.dispatch(k, {{c.address(out), words * 4}}, g);
    c.submit();
    c.wait();
    const auto got = c.read(out, words + 8);
    for (uint32_t z = 0, i = 0; z < nz; z++)
        for (uint32_t y = 0; y < ny; y++)
            for (uint32_t x = 0; x < nx; x++, i += 8) {
                const uint32_t p[] = {x, y, z};
                uint32_t group[3], size[3], in[3];
                for (int d = 0; d < 3; d++) group[d] = p[d] / l[d], in[d] = p[d] % l[d], size[d] = std::min(l[d], n[d] - group[d] * l[d]);
                const uint32_t threads = size[0] * size[1] * size[2], index = (in[2] * size[1] + in[1]) * size[0] + in[0];
                const uint32_t want[8] = {pack(x, y, z), pack(group[0], group[1], group[2]), pack(group[0] * l[0], group[1] * l[1], group[2] * l[2]),
                                          pack(g.groups[0], g.groups[1], g.groups[2]), std::min(32u, threads - index / 32 * 32), kCanary, kCanary, kCanary};
                for (int j = 0; j < 8; j++)
                    if (got[i + j] != want[j]) fail("a grid of %ux%ux%u: thread %u,%u,%u has 0x%x in word %d, want 0x%x", nx, ny, nz, x, y, z, got[i + j], j, want[j]);
            }
    for (size_t j = words; j < words + 8; j++)
        if (got[j] != kCanary) fail("a grid of %ux%ux%u: something wrote behind its results", nx, ny, nz);
}

// As metal/device.m's batch_fill and batch_copy_rows
void fill(Client &c, const Kernel &k, uint64_t to, uint64_t end, uint32_t length, uint8_t value) {
    const uint32_t params[4] = {uint32_t(to & 3), length, value * 0x01010101u, 0};
    const uint32_t threads = (uint32_t(to & 3) + length + 3) / 4;
    const Binding b = c.bytes(params, sizeof params);
    c.dispatch(k, {{to & ~3ull, end - (to & ~3ull)}, b}, {{(threads + k.h.local[0] - 1) / k.h.local[0], 1, 1}, {}, {}, 0});
}
void copy(Client &c, const Kernel &k, uint64_t to, uint64_t toEnd, uint32_t toPitch, uint64_t from, uint64_t fromEnd, uint32_t fromPitch, uint32_t length, uint32_t rows) {
    const uint32_t lead = rows > 1 && toPitch & 3 ? 3 : uint32_t(to & 3), threads = (lead + length + 3) / 4;
    const uint32_t params[8] = {uint32_t(to & 3), uint32_t(from & 3), length, rows, toPitch, fromPitch, threads, 0};
    const Binding b = c.bytes(params, sizeof params);
    c.dispatch(k, {{to & ~3ull, toEnd - (to & ~3ull)}, {from & ~3ull, fromEnd - (from & ~3ull)}, b},
               {{(threads + k.h.local[0] - 1) / k.h.local[0], rows, 1}, {}, {}, 0});
}
void compare(const char *what, const void *got, const std::vector<uint8_t> &want) {
    const auto *g = static_cast<const uint8_t *>(got);
    for (size_t i = 0; i < want.size(); i++)
        if (g[i] != want[i]) fail("%s: byte 0x%zx is 0x%02x, want 0x%02x", what, i, g[i], want[i]);
}

// As metal/device.m's copies between a tiled plane and rows: params as aco/paco_compile.h's struct paco_plane_copy
struct Side { uint64_t address, end; uint32_t x, y, tiling, pitch; };
Side rows_at(uint64_t address, uint64_t end, uint32_t pitch) { return {address & ~3ull, end, uint32_t(address & 3), 0, 0, pitch}; }
Side plane_at(uint64_t texture, const metal::Plane &p, uint32_t x, uint32_t y) {
    return {texture + p.offset, texture + metal::kTextureBytes, x, y, 1u << 16 | p.blockLog2 << 8 | p.yLog2, p.rowBytes};
}
void copy_plane(Client &c, const Kernel &k, const Side &to, const Side &from, uint32_t length, uint32_t rows) {
    const uint32_t threads = (3 + length + 3) / 4;
    const uint32_t params[12] = {length, rows, threads, 0, to.x, to.y, to.tiling, to.pitch, from.x, from.y, from.tiling, from.pitch};
    const Binding b = c.bytes(params, sizeof params);
    c.dispatch(k, {{to.address, to.end - to.address}, {from.address, from.end - from.address}, b}, {{(threads + k.h.local[0] - 1) / k.h.local[0], rows, 1}, {}, {}, 0});
}
// Where a byte of a plane is (aco/paco_texture.h, paco_plane_offset)
uint32_t plane_offset(const metal::Plane &p, uint32_t x, uint32_t y) {
    return p.offset + (y >> (3 + p.yLog2)) * p.rowBytes + ((x >> 6) << p.blockLog2) + ((y >> 3 & ((1u << p.yLog2) - 1)) << 9) +
           ((x & 32) << 3 | (x & 16) << 2 | (y & 4) << 5 | (y & 3) << 4 | (x & 15));
}

constexpr uint32_t kWidth = metal::kTextureWidth, kHeight = metal::kTextureHeight, kRow = kWidth * 4, kPitch = kRow + 12;
struct Textures {
    std::array<uint64_t, 2> texture; // their addresses
    std::array<uint32_t, 2> first;   // the places of their headers
};
Textures make_textures(Client &c) { // and the tables for them, from the client's next submission on
    constexpr uint32_t kHeaders = std::size(metal::kTextureHeaders);
    // Metal places textures at any multiple of 4096 bytes, however large their blocks are.
    const uint64_t odd = c.address(c.alloc(metal::kTextureBytes + 4096) + 4096);
    const Textures t{{odd, c.address(c.alloc(metal::kTextureBytes))}, {1, 1 + kHeaders}};
    // Place 0 of the headers is the empty one, and that of the samplers the one for unfiltered reads.
    const uint64_t headers = c.alloc(4096), samplers = c.alloc(4096);
    uint32_t h[1 + 2 * kHeaders][8] = {};
    for (int n = 0; n < 2; n++)
        for (uint32_t i = 0; i < kHeaders; i++) {
            uint32_t *to = h[t.first[n] + i];
            memcpy(to, c.made.headers[i], 32);
            uint64_t at;
            memcpy(&at, to + c.made.addressWord, 8);
            at += t.texture[n];
            memcpy(to + c.made.addressWord, &at, 8);
        }
    c.write(headers, h, sizeof h);
    c.write(samplers, metal::kSamplerHeaders, sizeof metal::kSamplerHeaders);
    c.texture_tables(c.address(headers), std::size(h), c.address(samplers), std::size(metal::kSamplerHeaders));
    return t;
}
void texture_entry(std::vector<uint32_t> &table, uint32_t place) {
    table.insert(table.end(), metal::kTextureEntry, metal::kTextureEntry + 8);
    table[table.size() - 8] += place;
}
const paco_nv_grid kTexelGrid{{(kWidth + 7) / 8, (kHeight + 7) / 8, 1}, {kWidth % 8, kHeight % 8, 0}, {}, 0};

// Rows of texels go into a tiled texture, through the card's texture units into a second one, and back.
void textures(Client &c, const Kernel &plane, const Kernel &readWrite, const Kernel &sample, const Compute::Buffer &host) {
    const auto [texture, first] = make_textures(c);
    std::vector<uint8_t> texels(kPitch * kHeight), want(kPitch * kHeight, 0x11);
    for (size_t i = 0; i < texels.size(); i++) texels[i] = uint8_t(i * 13 ^ i >> 7);
    const uint64_t raw = c.alloc(kPitch * kHeight + 4), end = c.address(raw) + kPitch * kHeight + 4;
    c.write(raw, texels.data(), texels.size());
    memset(host.host.cpu, 0x11, host.size);
    c.sync(host);
    copy_plane(c, plane, plane_at(texture[0], metal::kTexturePlanes[0], 0, 0), rows_at(c.address(raw), end, kPitch), kRow, kHeight);
    std::vector<uint32_t> table;
    texture_entry(table, first[0]), texture_entry(table, first[1]);
    c.dispatch_table(readWrite, table, kTexelGrid);
    copy_plane(c, plane, rows_at(host.address, host.address + host.size, kPitch), plane_at(texture[1], metal::kTexturePlanes[0], 0, 0), kRow, kHeight);
    c.submit();
    c.wait();
    c.sync(host);
    for (uint32_t y = 0; y < kHeight; y++) std::copy_n(texels.begin() + y * kPitch, kRow, want.begin() + y * kPitch);
    const auto tiled = c.read(texture[0] - c.address(0), metal::kTextureBytes / 4);
    for (uint32_t y = 0; y < kHeight; y++)
        for (uint32_t x = 0; x < kRow; x++) {
            const uint8_t got = reinterpret_cast<const uint8_t *>(tiled.data())[plane_offset(metal::kTexturePlanes[0], x, y)];
            if (got != texels[y * kPitch + x]) fail("a texture's byte %u of row %u is 0x%02x, want 0x%02x", x, y, got, texels[y * kPitch + x]);
        }
    compare("texels read from one texture and written to another", host.host.cpu, want);

    // Sampled at the corner of every texel: the average of the four around it, those at the edge repeated
    const float scale[2] = {1.0f / kWidth, 1.0f / kHeight};
    const Binding k = c.bytes(scale, sizeof scale);
    table = {uint32_t(k.address), uint32_t(k.address >> 32), uint32_t(k.size), 0, 0, 0, 0, 0};
    texture_entry(table, first[0]), texture_entry(table, first[1]);
    table.insert(table.end(), {1u << 20, 0, 0, 0});
    c.dispatch_table(sample, table, kTexelGrid);
    copy_plane(c, plane, rows_at(host.address, host.address + host.size, kPitch), plane_at(texture[1], metal::kTexturePlanes[0], 0, 0), kRow, kHeight);
    c.submit();
    c.wait();
    c.sync(host);
    for (uint32_t y = 0; y < kHeight; y++)
        for (uint32_t x = 0; x < kRow; x++) {
            const uint32_t left = x < 4 ? x : x - 4, up = y ? y - 1 : 0;
            const int sum = texels[y * kPitch + x] + texels[y * kPitch + left] + texels[up * kPitch + x] + texels[up * kPitch + left], got = host.host.cpu[y * kPitch + x];
            if (std::abs(got * 4 - sum) > 8) fail("a sampled texel's byte %u of row %u is %d, want %d/4", x, y, got, sum);
        }

    // A part of a smaller level: what is around it stays. Then from tiled to tiled, and out at an odd place.
    const metal::Plane &small = metal::kTexturePlanes[1];
    const uint32_t kPart = 37 * 4, kPartRows = 21;
    copy_plane(c, plane, plane_at(texture[0], small, 0, 0), rows_at(c.address(raw), end, kPitch), kRow / 2, kHeight / 2);
    copy_plane(c, plane, plane_at(texture[0], small, 5 * 4, 9), rows_at(c.address(raw) + 1, end, 600), kPart, kPartRows);
    copy_plane(c, plane, plane_at(texture[1], metal::kTexturePlanes[2], 3 * 4, 1), plane_at(texture[0], small, 4 * 4, 8), 40 * 4, 15);
    memset(host.host.cpu, 0x11, host.size);
    c.sync(host);
    copy_plane(c, plane, rows_at(host.address, host.address + host.size, kPitch), plane_at(texture[0], small, 0, 0), kRow / 2, kHeight / 2);
    copy_plane(c, plane, rows_at(host.address + (128 << 10) + 3, host.address + host.size, 161), plane_at(texture[1], metal::kTexturePlanes[2], 3 * 4, 1), 40 * 4, 15);
    c.submit();
    c.wait();
    c.sync(host);
    std::vector<uint8_t> part(128 << 10, 0x11), odd(8192, 0x11);
    for (uint32_t y = 0; y < kHeight / 2; y++) std::copy_n(texels.begin() + y * kPitch, kRow / 2, part.begin() + y * kPitch);
    for (uint32_t y = 0; y < kPartRows; y++) std::copy_n(texels.begin() + 1 + y * 600, kPart, part.begin() + (9 + y) * kPitch + 5 * 4);
    for (uint32_t y = 0; y < 15; y++) std::copy_n(part.begin() + (8 + y) * kPitch + 4 * 4, 40 * 4, odd.begin() + 3 + y * 161);
    compare("a texture's second level", host.host.cpu, part);
    compare("texels from one texture to another", host.host.cpu + (128 << 10), odd);
}

} // namespace

void test_metal_kernels(Bus &bus, Compute &compute, const Compute::Handoff &handoff, const Compute::Buffer &host) {
    Client c(bus, compute, handoff);
    const Kernel positionsKernel = c.load(c.made.positions), fillKernel = c.load(c.made.fill), copyKernel = c.load(c.made.copy);
    positions(c, positionsKernel, 8, 5, 3);    // one threadgroup
    positions(c, positionsKernel, 1, 1, 1);    // a part of one
    positions(c, positionsKernel, 32, 25, 9);  // whole ones
    positions(c, positionsKernel, 37, 23, 10); // partial ones in every direction: eight launches
    positions(c, positionsKernel, 4001, 1, 1);

    constexpr uint32_t kSize = 256 << 10;
    if (host.size < 2 * kSize || host.vram) fail("the test's host memory is too small");
    const uint64_t vram = c.alloc(kSize), far = c.last_vram() - kSize; // the CPU can't see the second
    std::vector<uint8_t> want(kSize), data(kSize);
    for (uint32_t i = 0; i < kSize; i++) data[i] = uint8_t(i * 7 ^ i >> 8);
    c.write(vram, data.data(), kSize);
    // Bytes at odd places, one operation after the other in one submission: each must see what the one before wrote.
    want = data;
    fill(c, fillKernel, c.address(vram) + 4097, c.address(vram) + kSize, 100003, 0xa7);
    std::fill_n(want.begin() + 4097, 100003, uint8_t(0xa7));
    copy(c, copyKernel, c.address(far), c.address(far) + kSize, 0, c.address(vram), c.address(vram) + kSize, 0, kSize, 1);
    copy(c, copyKernel, c.address(vram) + 150001, c.address(vram) + kSize, 0, c.address(far) + 4090, c.address(far) + kSize, 0, 50000, 1);
    std::vector<uint8_t> part(want.begin() + 4090, want.begin() + 4090 + 50000);
    std::copy(part.begin(), part.end(), want.begin() + 150001);
    // Rows of 101 bytes, from 256 apart to 103 apart, into host memory
    memset(host.host.cpu, 0x11, 2 * kSize);
    c.sync(host);
    copy(c, copyKernel, host.address, host.address + kSize, 0, c.address(vram), c.address(vram) + kSize, 0, kSize, 1);
    copy(c, copyKernel, host.address + kSize + 5, host.address + 2 * kSize, 103, c.address(vram) + 2, c.address(vram) + kSize, 256, 101, 900);
    c.submit();
    c.wait();
    c.sync(host);
    compare("a copy into host memory", host.host.cpu, want);
    std::vector<uint8_t> rows(kSize, 0x11);
    for (uint32_t r = 0; r < 900; r++) std::copy_n(want.begin() + 2 + r * 256, 101, rows.begin() + 5 + r * 103);
    compare("rows copied into host memory", host.host.cpu + kSize, rows);
    compare("a fill and a copy in VRAM", c.read(vram, kSize / 4).data(), want);

    // More submissions than the ring holds, each adding to the one before: they must run in order.
    memset(host.host.cpu, 0, 4096);
    c.sync(host);
    const uint64_t start = c.address(vram);
    fill(c, fillKernel, start, start + kSize, 4096, 0);
    fill(c, fillKernel, start, start + kSize, 1, 0x5a);
    c.submit();
    for (uint32_t i = 0; i < 700; i++) { // the byte wanders through memory
        copy(c, copyKernel, start + i + 1, start + kSize, 0, start + i, start + kSize, 0, 1, 1);
        c.submit();
    }
    c.wait();
    std::vector<uint8_t> trail(4096, 0);
    std::fill_n(trail.begin(), 701, uint8_t(0x5a));
    compare("700 submissions", c.read(vram, 1024).data(), trail);

    textures(c, c.load(c.made.plane), c.load(c.made.readWrite), c.load(c.made.sample), host);
}

void test_two_channels(Bus &bus, Compute &compute, const std::array<Compute::Handoff, 2> &handoffs, const Compute::Buffer &host) {
    constexpr uint32_t kSize = 64 << 10, kRounds = 300;
    if (host.size < 2 * kSize || host.vram) fail("the test's host memory is too small");
    struct Side {
        Client c;
        Kernel fill, copy, plane, readWrite;
        uint64_t memory;
        std::vector<uint8_t> texels;
        Textures t;
    };
    std::vector<Side> sides;
    for (uint32_t i = 0; i < 2; i++) { // each gets half of the VRAM that the CPU sees
        Compute::Handoff h = handoffs[i];
        h[7] /= 2, h[6] += i * h[7];
        Client c(bus, compute, h);
        const Kernel fillKernel = c.load(c.made.fill), copyKernel = c.load(c.made.copy), plane = c.load(c.made.plane), readWrite = c.load(c.made.readWrite);
        const uint64_t memory = c.alloc(kSize);
        sides.push_back({std::move(c), fillKernel, copyKernel, plane, readWrite, memory, std::vector<uint8_t>(kPitch * kHeight), {}});
    }

    // Both rings fill up side by side and wrap; nobody waits for the other.
    for (Side &s : sides) {
        const uint64_t at = s.c.address(s.memory);
        fill(s.c, s.fill, at, at + kSize, 4096, 0);
        fill(s.c, s.fill, at, at + kSize, 1, &s == &sides[0] ? 0x5a : 0xc3);
        s.c.submit();
    }
    for (uint32_t i = 0; i < kRounds; i++)
        for (Side &s : sides) {
            const uint64_t at = s.c.address(s.memory);
            copy(s.c, s.copy, at + i + 1, at + kSize, 0, at + i, at + kSize, 0, 1, 1);
            s.c.submit();
        }
    for (Side &s : sides) {
        s.c.wait();
        std::vector<uint8_t> trail(4096, 0);
        std::fill_n(trail.begin(), kRounds + 1, uint8_t(&s == &sides[0] ? 0x5a : 0xc3));
        compare(&s == &sides[0] ? "the first channel's submissions" : "the second channel's submissions", s.c.read(s.memory, 1024).data(), trail);
    }

    // Each sets its tables once. They must still be there after the other channel has set and used its own.
    for (Side &s : sides) {
        const uint8_t key = &s == &sides[0] ? 0x35 : 0xca;
        for (size_t i = 0; i < s.texels.size(); i++) s.texels[i] = uint8_t(i * 13 ^ i >> 7) ^ key;
        s.t = make_textures(s.c);
        const uint64_t raw = s.c.alloc(s.texels.size() + 4);
        s.c.write(raw, s.texels.data(), s.texels.size());
        copy_plane(s.c, s.plane, plane_at(s.t.texture[0], metal::kTexturePlanes[0], 0, 0),
                   rows_at(s.c.address(raw), s.c.address(raw) + s.texels.size() + 4, kPitch), kRow, kHeight);
        s.c.submit();
        s.c.texture_tables(0, 0, 0, 0);
    }
    for (int round = 0; round < 3; round++) {
        memset(host.host.cpu, 0x11, host.size);
        sides[0].c.sync(host);
        for (Side &s : sides) {
            std::vector<uint32_t> table;
            texture_entry(table, s.t.first[0]), texture_entry(table, s.t.first[1]);
            s.c.dispatch_table(s.readWrite, table, kTexelGrid);
            const uint64_t to = host.address + (&s - sides.data()) * (host.size / 2);
            copy_plane(s.c, s.plane, rows_at(to, to + host.size / 2, kPitch), plane_at(s.t.texture[1], metal::kTexturePlanes[0], 0, 0), kRow, kHeight);
            s.c.submit();
        }
        for (Side &s : sides) {
            s.c.wait();
            s.c.sync(host);
            std::vector<uint8_t> want(kPitch * kHeight, 0x11);
            for (uint32_t y = 0; y < kHeight; y++) std::copy_n(s.texels.begin() + y * kPitch, kRow, want.begin() + y * kPitch);
            compare(&s == &sides[0] ? "the first channel's texture" : "the second channel's texture", host.host.cpu + (&s - sides.data()) * (host.size / 2), want);
        }
    }
}

} // namespace windfall::nvidia
