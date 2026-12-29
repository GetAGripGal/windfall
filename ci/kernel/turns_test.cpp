// SPDX-License-Identifier: MIT
// Runs the kernel module's submissions (kernel/windfall_accel.cpp as every host builds it) against a simulated ring that
// takes time, with the thread that hands out turns, on a clock of its own. Shows who waits for whom, and checks what WAIT
// tells each client. It can't tell how long a real card's work takes. Usage: ci/kernel/turns_test.sh
#include "windfall_accel.hpp"
#include "windfall_nvidia.h"

#include <ucontext.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <vector>

namespace {
constexpr uint64_t kVramCpu = 0x100000000, kRegsCpu = 0x200000000, kFbMc = 0x8000000000, kVram = 64u << 20;
constexpr uint32_t kRptr = 0x100, kWptr = 0x102, kFlush = 0x110; // the simulated GFX12 card's registers
constexpr uint32_t kPoll = 0x120, kQueueWptr = 0x130, kSelect = 0x138;
constexpr uint32_t kQueuesAt = 24u << 20;
unsigned problems;
#define CHECK(cond, ...) \
    do { if (!(cond)) ++problems, printf("  WRONG (line %d): ", __LINE__), printf(__VA_ARGS__), printf("\n"); } while (0)

constexpr IOReturn kNoResources = IOReturn(0xe00002beu);
uint64_t clock_us;
std::vector<uint32_t> vram(kVram / 4), regs(4 << 20);
bool gfx8, nvidia, manyChannels;
constexpr uint64_t kNvVram = 1ull << 37, kHostPa = 0x90000000, kHostBytes = 16u << 20, kSoundCpu = 0x24080000, kHostTaken = 6u << 20; // the Nvidia card's
constexpr uint32_t kUserdAt = 0x190000, kDoorbell = 5u << 16 | 2, kChannels = 4, kStride = 0xb000, kNvFence = 0x8000 + 128; // in the ring's part

// ---- the card: runs what the ring says, in order; an indirect buffer takes the time its address was given
struct Step { uint64_t at; uint64_t ib; uint64_t fence; uint32_t value, rptr; };
std::deque<Step> steps;
std::map<uint64_t, uint32_t> cost;  // by IB address
std::vector<uint64_t> ran;          // IB addresses in the order they ended
uint64_t busyUntil, busy;
uint32_t parsed, ringDwords, ringAt;

void ring_written(uint32_t wptr) {
    uint64_t ib = 0;
    const auto dw = [&](uint32_t i) { return vram[ringAt / 4 + ((parsed + i) & (ringDwords - 1))]; };
    while (gfx8 ? parsed != wptr : parsed != regs[kWptr]) {
        const uint32_t head = dw(0), op = head >> 8 & 0xff, count = head >> 16 & 0x3fff;
        CHECK(head >> 30 == 3, "not a packet in the ring: 0x%08x", head);
        if (head >> 30 != 3) exit(1);
        const uint32_t n = op == 0x10 && count == 0x3fff ? 1 : count + 2;
        if (op == 0x3f) {
            ib = uint64_t(dw(2)) << 32 | dw(1);
            const uint64_t start = std::max(clock_us, busyUntil);
            CHECK(cost.count(ib), "an indirect buffer nobody submitted");
            busyUntil = start + cost[ib];
            busy += cost[ib];
        } else if (op == 0x49 || op == 0x47) {
            const uint32_t a = op == 0x49 ? 3 : 2;
            steps.push_back({busyUntil, ib, uint64_t(dw(a + 1) & 0xffff) << 32 | dw(a), dw(op == 0x49 ? 5 : 4), 0});
        }
        parsed += n;
        if (gfx8) parsed &= ringDwords - 1;
        if (!steps.empty()) steps.back().rptr = parsed;
    }
}
// ---- an Nvidia card's other channels: each runs its own entries in order, beside the first
struct SimChannel { std::deque<Step> steps; uint32_t parsed = 0; uint64_t busyUntil = 0; };
SimChannel channels[kChannels];
void channel_rung(uint32_t i) {
    SimChannel &c = channels[i];
    const uint32_t put = vram[(kUserdAt + i * kStride + WF_NV_GP_PUT) / 4], ring = ringAt + i * kStride;
    CHECK(put < WF_NV_RING_ENTRIES && put != c.parsed, "channel %u's ring goes on to %u", i, put);
    for (; c.parsed != put; c.parsed = (c.parsed + 1) % WF_NV_RING_ENTRIES) {
        const uint64_t e = uint64_t(vram[ring / 4 + c.parsed * 2 + 1]) << 32 | vram[ring / 4 + c.parsed * 2], at = e & 0xffffffffff;
        if (cost.count(at)) {
            c.busyUntil = std::max(clock_us, c.busyUntil) + cost[at];
            c.steps.push_back({c.busyUntil, at, 0, 0, 0});
            continue;
        }
        CHECK(at == kNvVram + ring + WF_NV_PUSH + c.parsed * WF_NV_PUSH_SLOT && e >> 42 == WF_NV_FENCE_DWORDS, "channel %u: a stray entry 0x%llx", i, (unsigned long long)e);
        const uint32_t *p = &vram[(at - kNvVram) / 4];
        c.steps.push_back({c.busyUntil, 0, uint64_t(p[2]) << 32 | p[1], p[3], 0});
        CHECK(c.steps.back().fence == kNvVram + ring + kNvFence, "channel %u: a fence in the wrong place", i);
    }
}
// The Nvidia card reads its ring up to where the channel's memory says, when the doorbell rings.
void doorbell(uint32_t v) {
    if (v > kDoorbell && v < kDoorbell + kChannels) return channel_rung(v - kDoorbell);
    CHECK(v == kDoorbell, "the doorbell got 0x%x", v);
    const uint32_t put = vram[(kUserdAt + WF_NV_GP_PUT) / 4];
    CHECK(put < WF_NV_RING_ENTRIES && !(put & 1), "the ring goes on to %u", put);
    while (parsed != put) {
        const auto entry = [&](uint32_t i) { return uint64_t(vram[ringAt / 4 + i * 2 + 1]) << 32 | vram[ringAt / 4 + i * 2]; };
        const uint64_t work = entry(parsed), after = entry(parsed + 1), ib = work & 0xffffffffff;
        const uint64_t at = (after & 0xffffffffff) - kNvVram;
        CHECK(work >> 42 == 64 && cost.count(ib), "commands nobody submitted: 0x%llx", (unsigned long long)work);
        CHECK(after >> 42 == WF_NV_FENCE_DWORDS && at >= ringAt + WF_NV_PUSH && at < ringAt + WF_NV_PUSH + WF_NV_RING_ENTRIES * WF_NV_PUSH_SLOT,
              "the fence's commands are 0x%llx", (unsigned long long)after);
        const uint32_t *p = &vram[at / 4];
        CHECK(p[0] == 0x20050017 && p[4] == 0 && p[5] == 0x100001, "not a fence");
        busyUntil = std::max(clock_us, busyUntil) + cost[ib];
        busy += cost[ib];
        parsed = (parsed + 2) % WF_NV_RING_ENTRIES;
        steps.push_back({busyUntil, ib, uint64_t(p[2]) << 32 | p[1], p[3], parsed});
    }
}
// ---- its compute queues: each runs its own buffers in order, beside the ring (what they cost the others is not simulated)
struct SimQueue { std::deque<Step> steps; uint64_t parsed = 0, busyUntil = 0; unsigned ran = 0; };
SimQueue queues[8];
unsigned queueCount, kick;
void queue_written(uint32_t i, uint64_t wptr) {
    SimQueue &q = queues[i];
    const uint32_t at = kQueuesAt + i * WF_QUEUE_BYTES;
    CHECK(i < queueCount && wptr > q.parsed && wptr - q.parsed <= WF_QUEUE_DWORDS && !(wptr & 7), "queue %u: a bad write pointer", i);
    uint64_t ib = 0;
    while (q.parsed < wptr) {
        const auto dw = [&](uint32_t k) { return vram[at / 4 + (q.parsed + k) % WF_QUEUE_DWORDS]; };
        const uint32_t head = dw(0), op = head >> 8 & 0xff, count = head >> 16 & 0x3fff;
        CHECK(head >> 30 == 3, "not a packet in queue %u: 0x%08x", i, head);
        if (head >> 30 != 3) exit(1);
        if (op == 0x3f) {
            ib = uint64_t(dw(2)) << 32 | dw(1);
            CHECK(dw(3) == (64u | 1u << 24 | 1u << 23), "a compute queue's buffer needs VMID 1 and the valid bit: 0x%08x", dw(3));
            q.busyUntil = std::max(clock_us, q.busyUntil) + cost.at(ib);
        } else if (op == 0x49) {
            q.steps.push_back({q.busyUntil, ib, uint64_t(dw(4)) << 32 | dw(3), dw(5), 0});
        }
        q.parsed += op == 0x10 && count == 0x3fff ? 1 : count + 2;
    }
}
void queues_until(uint64_t t) {
    for (SimQueue &q : queues)
        for (; !q.steps.empty() && q.steps.front().at <= t; q.steps.pop_front()) {
            const Step &s = q.steps.front();
            CHECK(s.fence == kFbMc + kQueuesAt + uint64_t(&q - queues) * WF_QUEUE_BYTES + WF_QUEUE_FENCE, "a fence in the wrong place");
            vram[(s.fence - kFbMc) / 4] = s.value;
            ran.push_back(s.ib), ++q.ran;
        }
}
void card_until(uint64_t t) {
    queues_until(t);
    for (SimChannel &c : channels)
        for (; !c.steps.empty() && c.steps.front().at <= t; c.steps.pop_front()) {
            const Step &s = c.steps.front();
            if (s.ib) ran.push_back(s.ib);
            else vram[(s.fence - kNvVram) / 4] = s.value;
        }
    while (!steps.empty() && steps.front().at <= t) {
        const Step s = steps.front();
        steps.pop_front();
        ran.push_back(s.ib);
        const uint64_t at = s.fence - (nvidia ? kNvVram : gfx8 ? kFbMc & 0xffffffffffff : kFbMc);
        CHECK(at < kVram, "a fence outside VRAM: 0x%llx", (unsigned long long)s.fence);
        if (at < kVram) vram[at / 4] = s.value;
        if (!nvidia) regs[gfx8 ? 0x21c0 : kRptr] = s.rptr;
    }
}

// ---- the kernel's thread, a coroutine that runs when it is woken or its time has come
ucontext_t mainContext, threadContext;
void (*threadBody)(void *);
void *threadArg;
uint64_t wakeAt = ~0ull;
bool inThread, woken;
uint32_t late = 60; // microseconds a sleep lasts longer than asked
void run_thread() {
    inThread = true;
    swapcontext(&mainContext, &threadContext);
    inThread = false;
}
void advance(uint64_t us) { // the clock, with everything that happens on the way
    const uint64_t end = clock_us + us;
    for (;;) {
        if (threadBody && !inThread && (woken || wakeAt <= clock_us)) {
            woken = false;
            run_thread();
            continue;
        }
        uint64_t next = end;
        if (threadBody && !inThread) next = std::min(next, wakeAt);
        if (!steps.empty()) next = std::min(next, std::max(steps.front().at, clock_us));
        for (const SimQueue &q : queues)
            if (!q.steps.empty()) next = std::min(next, std::max(q.steps.front().at, clock_us));
        clock_us = std::max(clock_us, next);
        card_until(clock_us);
        if (clock_us == end && (inThread || !threadBody || (wakeAt > end && !woken))) return;
    }
}

struct Region { uint64_t phys, bytes; };
std::map<const void *, Region> regions;
uint32_t &word(const void *r, uint64_t off) {
    const Region &m = regions.at(r);
    CHECK(off + 4 <= m.bytes, "an access outside its mapping: 0x%llx", (unsigned long long)off);
    const uint64_t p = m.phys + off;
    return p >= kRegsCpu ? regs[(p - kRegsCpu) / 4] : vram[(p - kVramCpu) / 4];
}
int locked;
uint64_t *svcTable;
bool asRoot;
} // namespace

// ---- the kernel calls windfall_accel.cpp makes
namespace wfci {
bool MmioRegion::map(uint64_t phys, uint64_t bytes) noexcept { return regions[this] = {phys, bytes}, true; }
bool MmioRegion::valid() const noexcept { return regions.count(this); }
uint32_t MmioRegion::rd32(uint64_t off) const noexcept { return word(this, off); }
void MmioRegion::wr32(uint64_t off, uint32_t v) const noexcept {
    word(this, off) = v;
    if (regions.at(this).phys != kRegsCpu) return;
    if (nvidia) {
        CHECK(off == WF_NV_DOORBELL, "a write to an Nvidia card's register 0x%llx", (unsigned long long)off);
        return doorbell(v);
    }
    if (off == (gfx8 ? 0x3045 : kWptr + 1) * 4) ring_written(v); // the high half comes last
    if (gfx8 || !kick) return;
    if (kick == WF_KICK_POLL && off == kPoll * 4) {
        const uint32_t i = uint32_t(__builtin_ctz(v)), w = (kQueuesAt + i * WF_QUEUE_BYTES + WF_QUEUE_WPTR) / 4;
        CHECK(v == 1u << i && i < 8, "a poll of 0x%x", v);
        queue_written(i, uint64_t(vram[w + 1]) << 32 | vram[w]);
    }
    if (kick == WF_KICK_REGISTER && off == (kQueueWptr + 1) * 4) {
        const uint32_t sel = regs[kSelect];
        CHECK((sel >> 2 & 3) == 1 && (sel & 3) < 2, "the write pointer of no compute queue: 0x%x", sel);
        queue_written((sel & 3) * 4 + (sel >> 8 & 3), uint64_t(v) << 32 | regs[kQueueWptr]);
    }
}
bool CustomMetaClass::init(const char *, const void *, uint32_t, MetaFactory) noexcept { return true; }
const OSMetaClass *CustomMetaClass::as_meta() const noexcept { return reinterpret_cast<const OSMetaClass *>(this); }
uint64_t *clone_vtable(const void *, unsigned slots) noexcept {
    return static_cast<uint64_t *>(calloc(slots + 1, 8)) + 1;
}
void install_vptr(void *object, uint64_t *table) noexcept { *static_cast<uint64_t **>(object) = table; }
void mem_zero(void *p, size_t n) noexcept { memset(p, 0, n); }
void klog(const char *, ...) noexcept {}
bool DmaRegion::alloc(size_t, size_t) noexcept { return false; }
} // namespace wfci
uint64_t mappedAt, mappedBytes; // by the last clientMemoryForType
extern "C" {
const uint64_t kpi_gMetaClass_IOGPU = 0, kpi_gMetaClass_IOAccelerator = 0, kpi_gMetaClass_IOUserClient = 0;
const uint64_t kpi_vtable_IOUserClient[1] = {}, kpi_vtable_IOGPU[1] = {}, kpi_vtable_IOAccelerator[1] = {};
void *kpi_IOMallocData(size_t n) { return malloc(n); }
void kpi_IOFreeData(void *p, size_t) { free(p); }
IOLock *kpi_IOLockAlloc() { return reinterpret_cast<IOLock *>(&locked); }
void kpi_IOLockLock(IOLock *) { CHECK(!locked, "locked twice"); locked = 1; }
void kpi_IOLockUnlock(IOLock *) { CHECK(locked, "unlocked twice"); locked = 0; }
void kpi_IODelay(uint32_t us) { CHECK(!locked, "waits with the lock held"); advance(us); }
void kpi_IOSleep(uint32_t ms) { CHECK(!locked, "sleeps with the lock held"); advance(ms * 1000 + 100); }
void *kpi_IOBufferMemoryDescriptor_getBytesNoCopy(IOBufferMemoryDescriptor *) { return nullptr; }
IOMemoryDescriptor *kpi_IOMemoryDescriptor_withPhysicalAddress(uint64_t at, uint64_t bytes, uint32_t) { return mappedAt = at, mappedBytes = bytes, nullptr; }
void kpi_OSObject_retain(const OSObject *) {}
void kpi_OSObject_release(const OSObject *) {}
OSObject *kpi_OSData_withBytes(const void *, unsigned) { return nullptr; }
int kpi_OSKextLoadKextWithIdentifier(const char *) { return 0; }
void *kpi_OSMetaClass_preModLoad(const char *) { return &locked; }
int kpi_OSMetaClass_postModLoad(void *) { return 0; }
void kpi_OSMetaClass_instanceConstructed(const OSMetaClass *) {}
void kpi_IOUserClient_ctor(void *, const OSMetaClass *) {}
void kpi_IOGPU_ctor(void *, const OSMetaClass *) {}
void kpi_IOAccelerator_ctor(void *, const OSMetaClass *) {}
IOReturn kpi_IOUserClient_clientHasPrivilege(void *, const char *) { return asRoot ? kIOReturnSuccess : kIOReturnError; }
bool kpi_IOUserClient_initWithTask4(void *, task_t, void *, uint32_t, OSDictionary *) { return true; }
bool kpi_IOService_init(void *, OSDictionary *) { return true; }
bool kpi_IOService_attach(void *, IOService *) { return true; }
bool kpi_IOService_start(void *s, IOService *) { svcTable = svcTable ? svcTable : *static_cast<uint64_t **>(s); return true; }
void kpi_IOService_registerService(void *, uint32_t) {}
bool kpi_IOService_terminate(IOService *, uint32_t) { return true; }
void kpi_IORegistryEntry_setName(void *, const char *, const void *) {}
void kpi_IORegistryEntry_setPropStr(void *, const char *, const char *) {}
void kpi_IORegistryEntry_setPropObj(void *, const char *, OSObject *) {}
void kpi_IORegistryEntry_setPropU64(void *, const char *, uint64_t, unsigned) {}
}
namespace windfall::host {
bool before_register() { return true; }
RegisterGuard::RegisterGuard() {}
RegisterGuard::~RegisterGuard() {}
void clean_inv(void *, size_t) {}
bool scanout_view(const void *, ScanoutView &) { return false; }
wfci::IOReturn scanout_target(const void *, uintptr_t, ScanoutView &) { return kIOReturnNotReady; }
bool scanout_flip(const void *, uintptr_t, uint32_t) { return false; }
void scanout_release(const void *, uintptr_t) {}
void display_modes(const void *, const wf_display &) {}
uint32_t display_wanted(uint32_t &, uint32_t &, uint32_t &) { return 0; }
void display_shown() {}
wfci::IOReturn vga_frame(uint64_t, uint64_t, uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, void *, uint64_t &) { return 0; }
bool mirror(uint64_t phys, uint32_t, uint32_t, uint32_t, void (*)(void *), void *) { return !phys; } // off works
uint64_t now_us() { return clock_us; }
void thread_main() { threadBody(threadArg); }
bool start_thread(void (*fn)(void *), void *ctx) {
    static std::vector<char> stack(256 << 10);
    getcontext(&threadContext);
    threadContext.uc_stack.ss_sp = stack.data();
    threadContext.uc_stack.ss_size = stack.size();
    threadBody = fn, threadArg = ctx;
    makecontext(&threadContext, thread_main, 0);
    run_thread();
    return true;
}
void polling_thread() {}
void sleep(wfci::IOLock *, void *, uint32_t us) {
    CHECK(locked && inThread, "sleeps without the lock");
    locked = 0;
    wakeAt = us ? clock_us + us + late : ~0ull;
    swapcontext(&threadContext, &mainContext);
    CHECK(!locked, "the thread woke while a client held the lock");
    locked = 1;
    wakeAt = ~0ull;
}
void wake(wfci::IOLock *, void *) { woken = true; }
} // namespace windfall::host

namespace {
struct Client {
    void *uc = nullptr;
    explicit Client(bool root = false) {
        asRoot = root;
        using New = IOReturn (*)(void *, task_t, void *, uint32_t, OSDictionary *, IOUserClient **);
        void *svc[2] = {svcTable, nullptr};
        IOUserClient *h = nullptr;
        reinterpret_cast<New>(svcTable[kpi::kSlotNewUserClient5])(svc, nullptr, nullptr, 0, nullptr, &h);
        uc = h;
    }
    IOReturn call(uint32_t sel, std::vector<uint64_t> in, uint64_t *out, uint32_t n, const std::vector<uint64_t> &structure = {}) {
        IOExternalMethodArguments args{};
        args.structureInput = structure.data(), args.structureInputSize = uint32_t(structure.size() * 8);
        args.scalarInput = in.data(), args.scalarInputCount = uint32_t(in.size());
        args.scalarOutput = out, args.scalarOutputCount = n;
        using Call = IOReturn (*)(void *, uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *, OSObject *, void *);
        const auto table = *static_cast<uint64_t **>(uc);
        return reinterpret_cast<Call>(table[kpi::kSlotUCExternalMethod])(uc, sel, &args, nullptr, nullptr, nullptr);
    }
    IOReturn map(uint32_t type) {
        IOOptionBits options = 0;
        IOMemoryDescriptor *memory = nullptr;
        using Map = IOReturn (*)(void *, uint32_t, IOOptionBits *, IOMemoryDescriptor **);
        return reinterpret_cast<Map>((*static_cast<uint64_t **>(uc))[kpi::kSlotUCClientMemoryForType])(uc, type, &options, &memory);
    }
    void close() {
        reinterpret_cast<IOReturn (*)(void *)>((*static_cast<uint64_t **>(uc))[kpi::kSlotUCClientClose])(uc);
    }
    std::vector<std::pair<uint32_t, uint64_t>> sent; // tickets and their buffers
    uint32_t submit(uint32_t us, uint64_t flags = 0, IOReturn *result = nullptr) { // 0: refused
        static uint64_t ib = 0x100000;
        ib += 0x100;
        cost[ib] = us;
        uint64_t seq = 0;
        const IOReturn r = call(WF_SEL_SUBMIT, {ib, 64, flags}, &seq, 1);
        if (result) *result = r;
        if (r) return 0;
        sent.push_back({uint32_t(seq), ib});
        return uint32_t(seq);
    }
    IOReturn push(unsigned entries, uint32_t us, uint32_t &seq) { // `us` each
        static uint64_t at = 0x40000000;
        std::vector<uint64_t> e;
        for (unsigned i = 0; i < entries; ++i) cost[at += 0x100] = us, e.push_back(wf_nv_entry(at, 16));
        uint64_t v = 0;
        const IOReturn r = call(WF_SEL_PUSH, {0}, &v, 1, e);
        if (r) return r;
        CHECK(v == sent.size() + 1, "PUSH %zu got the number %llu", sent.size() + 1, (unsigned long long)v);
        sent.push_back({seq = uint32_t(v), at});
        return r;
    }
    bool done(uint32_t ticket, uint64_t timeout = 0, uint64_t *last = nullptr) {
        uint64_t v = 0;
        const bool ok = !call(WF_SEL_WAIT, {ticket, timeout}, &v, 1);
        CHECK(ok == (int32_t(uint32_t(v) - ticket) >= 0), "WAIT for %u says %d but the last is %u", ticket, ok, uint32_t(v));
        if (last) *last = v;
        return ok;
    }
};
bool has_run(uint64_t ib) { return std::find(ran.begin(), ran.end(), ib) != ran.end(); }

void hand_off(Client &root, uint32_t dwords, uint32_t seq, unsigned computeQueues = 0, unsigned how = 0) {
    steps.clear();
    queueCount = computeQueues, kick = how;
    for (unsigned i = 0; i < 8; ++i) { // as windfall-amdgpu's tests leave them
        queues[i] = {};
        queues[i].parsed = 72;
        vram[(kQueuesAt + i * WF_QUEUE_BYTES + WF_QUEUE_WPTR) / 4] = 72, vram[(kQueuesAt + i * WF_QUEUE_BYTES + WF_QUEUE_WPTR) / 4 + 1] = 0;
        vram[(kQueuesAt + i * WF_QUEUE_BYTES + WF_QUEUE_FENCE) / 4] = 4;
    }
    ran.clear();
    busyUntil = busy = parsed = 0;
    ringAt = 1u << 20, ringDwords = dwords;
    std::fill(regs.begin(), regs.end(), 0);
    std::vector<uint64_t> in{ringAt, dwords, 0, 0x180000 + 128, seq, kFbMc, 32u << 20, 16u << 20};
    if (nvidia) {
        for (uint32_t i = 0; i < kChannels; ++i) { // the others as windfall-nvidia's own fences leave them
            channels[i] = {};
            channels[i].parsed = i ? 500 : 0;
            std::fill_n(vram.begin() + (kUserdAt + i * kStride) / 4, 128, 0);
            vram[(kUserdAt + i * kStride + WF_NV_GP_PUT) / 4] = channels[i].parsed;
            vram[(ringAt + i * kStride + kNvFence) / 4] = i ? seq : 0;
        }
        in = {ringAt, 2 * WF_NV_RING_ENTRIES, 0, ringAt + kNvFence, seq, kNvVram, 32u << 20, 16u << 20, WF_NV_CARD,
              kUserdAt, kDoorbell, kHostTaken, manyChannels ? WF_NV_CHANNELS(kChannels, kStride) : 0, kVram >> 20};
    } else if (!gfx8) in.insert(in.end(), {12, kRptr, kWptr, kFlush, 0, kVram >> 20});
    if (computeQueues)
        in.insert(in.end(), {kQueuesAt, how == WF_KICK_POLL ? WF_QUEUES(computeQueues, how, kPoll, 0)
                                                            : WF_QUEUES(computeQueues, how, kQueueWptr, kSelect)});
    uint64_t none = 0;
    CHECK(!root.call(WF_SEL_HANDOFF, in, &none, 0), "HANDOFF was refused");
}
void turns(Client &root, uint64_t mode) {
    uint64_t v[10];
    CHECK(!root.call(WF_SEL_TURNS, {mode}, v, 10), "TURNS was refused");
}

struct Result { double worst, mean, app; }; // the desktop's milliseconds from submission to the end; the app's share of the time
// A desktop that draws a frame of `parts` buffers, 1 ms together, 60 times a second, and `apps` that always have `ahead`
// buffers of `us` submitted.
Result desktop_and_apps(Client &root, unsigned apps, uint32_t us, unsigned ahead, unsigned parts = 1) {
    std::vector<Client> app;
    for (unsigned i = 0; i < apps; ++i) app.emplace_back();
    std::vector<std::deque<uint32_t>> out(apps);
    std::deque<std::pair<uint32_t, uint64_t>> frames;
    const uint64_t begin = clock_us, busy0 = busy;
    uint64_t next = begin + 5000;
    double worst = 0, sum = 0;
    unsigned n = 0;
    while (clock_us - begin < 2000000) {
        for (unsigned i = 0; i < apps; ++i) {
            while (!out[i].empty() && app[i].done(out[i].front())) out[i].pop_front();
            while (out[i].size() < ahead) {
                const uint32_t t = app[i].submit(us);
                CHECK(t, "an app's submission was refused");
                if (!t) break;
                out[i].push_back(t);
            }
        }
        if (clock_us >= next) {
            uint32_t t = 0;
            for (unsigned i = 0; i < parts; ++i) t = root.submit(1000 / parts, WF_SUBMIT_URGENT);
            frames.push_back({t, clock_us});
            next += 16667;
        }
        while (!frames.empty() && root.done(frames.front().first)) {
            const double ms = double(clock_us - frames.front().second) / 1000;
            worst = std::max(worst, ms), sum += ms, ++n;
            frames.pop_front();
        }
        advance(50);
    }
    const double total = double(clock_us - begin);
    const Result r{worst, n ? sum / n : 0, double(busy - busy0 - n * 1000) / total};
    for (Client &c : app) c.close();
    if (!frames.empty()) root.done(frames.back().first, 1000000);
    advance(200000);
    return r;
}

void who_waits(Client &root) {
    struct Case { const char *what; unsigned apps; uint32_t us; unsigned ahead, parts; double most, busy; } const cases[] = {
        {"one app, 10 ms buffers, 3 ahead", 1, 10000, 3, 1, 12.5, 0.90},
        {"one app, 30 ms buffers, 3 ahead", 1, 30000, 3, 1, 32.5, 0.90},
        {"three apps, 10 ms buffers, 3 ahead", 3, 10000, 3, 1, 12.5, 0.90},
        {"one app, 0.1 ms buffers, 60 ahead", 1, 100, 60, 1, 4.5, 0.90},
        {"three apps, 10 ms, a desktop of 20 parts", 3, 10000, 3, 20, 12.5, 0.90},
    };
    for (const Case &c : cases) {
        turns(root, WF_TURNS_OFF);
        const Result before = desktop_and_apps(root, c.apps, c.us, c.ahead, c.parts);
        turns(root, WF_TURNS_ON);
        const Result after = desktop_and_apps(root, c.apps, c.us, c.ahead, c.parts);
        printf("  %-42s frame done after %5.1f ms (worst %5.1f), was %5.1f (%5.1f); apps have %.0f%% of the card, had %.0f%%\n",
               c.what, after.mean, after.worst, before.mean, before.worst, after.app * 100, before.app * 100);
        CHECK(after.worst < c.most, "a frame took %.1f ms", after.worst);
        CHECK(after.app > c.busy, "the card stood still");
    }
}

void alone() { // nobody else: as fast as without turns
    for (const uint32_t us : {50u, 500u, 5000u}) {
        Client a;
        std::deque<uint32_t> out;
        const uint64_t begin = clock_us, before = busy;
        while (clock_us - begin < 1000000) {
            while (!out.empty() && a.done(out.front())) out.pop_front();
            while (out.size() < 100) out.push_back(a.submit(us));
            advance(1000); // it comes back rarely: the thread has to keep the card busy
        }
        const double share = double(busy - before - (steps.empty() ? 0 : busyUntil - clock_us)) / double(clock_us - begin);
        CHECK(share > 0.98, "alone with %u us buffers, the card worked %.1f%% of the time", us, share * 100);
        a.close();
        advance(200000);
    }
}

void fair_shares() {
    Client a, b;
    std::deque<uint32_t> x, y;
    std::map<uint64_t, int> whose;
    const size_t from = ran.size();
    for (const uint64_t begin = clock_us; clock_us - begin < 1000000; advance(100)) {
        while (!x.empty() && a.done(x.front())) x.pop_front();
        while (!y.empty() && b.done(y.front())) y.pop_front();
        while (x.size() < 12) x.push_back(a.submit(4000)), whose[a.sent.back().second] = 1; // greedy
        while (y.size() < 2) y.push_back(b.submit(4000)), whose[b.sent.back().second] = 2;
    }
    int n[3] = {};
    for (size_t i = from; i < ran.size(); ++i) ++n[whose[ran[i]]];
    CHECK(n[1] && n[2] > n[1] * 9 / 10, "an app with 12 buffers waiting got %d turns, one with 2 got %d", n[1], n[2]);
    a.close(), b.close();
    advance(200000);
}

// Clients at random: WAIT never says that something is done before it is, and says so once it is.
void random_clients(Client &root) {
    srand(1);
    for (unsigned round = 0; round < 20; ++round) {
        std::vector<Client> c(6);
        for (unsigned step = 0; step < 1500; ++step) {
            Client &u = c[unsigned(rand()) % c.size()];
            const unsigned what = unsigned(rand()) % 10;
            if (what < 5) {
                if (!u.submit(1u + unsigned(rand()) % 3000)) advance(1000);
            } else if (what < 6) {
                root.submit(200, WF_SUBMIT_URGENT);
            } else {
                advance(unsigned(rand()) % 1500);
            }
            if (u.sent.empty()) continue;
            const size_t k = unsigned(rand()) % u.sent.size();
            uint64_t last;
            const bool done = u.done(u.sent[k].first, 0, &last);
            CHECK(!done || has_run(u.sent[k].second), "ticket %u is done but its buffer has not run", u.sent[k].first);
            if (!done) advance(0);
            for (size_t i = u.sent.size() > 40 ? u.sent.size() - 40 : 0; i < u.sent.size(); ++i)
                if (int32_t(uint32_t(last) - u.sent[i].first) >= 0)
                    CHECK(has_run(u.sent[i].second), "the last is %u, but %u has not run", uint32_t(last), u.sent[i].first);
            if (what == 9) { // the same through somebody else
                uint64_t theirs;
                const bool too = root.done(u.sent[k].first, 0, &theirs);
                CHECK(!too || has_run(u.sent[k].second), "another client hears that %u is done", u.sent[k].first);
            }
        }
        for (Client &u : c) {
            CHECK(u.sent.empty() || u.done(u.sent.back().first, 60000000), "the last submission never ends");
            size_t at = 0;
            for (const uint64_t ib : ran)
                if (at < u.sent.size() && ib == u.sent[at].second) ++at;
            CHECK(at == u.sent.size(), "a client's buffers ran out of order (%zu of %zu)", at, u.sent.size());
            u.close();
        }
        ran.clear();
        root.sent.clear();
        advance(100000);
        uint64_t v = 0;
        CHECK(!root.done(uint32_t(root.submit(10) + 5)), "a ticket nobody has is done");
        (void)v;
        advance(1000);
    }
}

void closing(Client &root) {
    Client a, b;
    std::vector<uint32_t> t;
    for (int i = 0; i < 10; ++i) t.push_back(a.submit(5000));
    b.submit(100);
    a.close();
    const uint64_t begin = clock_us;
    CHECK(b.done(b.sent[0].second ? b.sent[0].first : 0, 1000000), "a client waits for one that has gone");
    CHECK(clock_us - begin < 26000, "work of a client that has gone still runs: %llu us", (unsigned long long)(clock_us - begin));
    CHECK(root.done(t.back(), 1000000), "the ticket of a client that has gone never ends");
    CHECK(!has_run(a.sent.back().second), "the last buffer of a client that has gone ran");
    b.close();
    advance(100000);
}

void limits(Client &root) {
    Client a;
    IOReturn r = 0;
    unsigned n = 0;
    while (n < 1000 && a.submit(20000, 0, &r)) ++n;
    CHECK(n > 128 && n < 200 && r == kIOReturnBusy, "a client could submit %u buffers, then 0x%x", n, unsigned(r));
    // Marked urgent, but not root: it waits like everyone
    Client b;
    const uint32_t mine = b.submit(100, WF_SUBMIT_URGENT);
    uint64_t v[10] = {};
    CHECK(!root.call(WF_SEL_TURNS, {0}, v, 10) && v[0] == 1 && v[1] > 100, "TURNS says %llu held", (unsigned long long)v[1]);
    CHECK(a.call(WF_SEL_TURNS, {WF_TURNS_OFF}, v, 10) == kIOReturnNotPrivileged, "anyone may turn the turns off");
    a.close();
    CHECK(b.done(mine, 1000000), "a small buffer never ran");
    root.call(WF_SEL_TURNS, {0}, v, 10);
    CHECK(!v[2] && v[6], "a client without rights was urgent (%llu urgent, %llu others)", (unsigned long long)v[2], (unsigned long long)v[6]);
    b.close();
    advance(1000000);
}
uint64_t allocate(Client &c, uint64_t bytes) { // ~0: no room
    uint64_t at = ~0ull;
    return c.call(WF_SEL_ALLOC, {bytes, 0}, &at, 1) ? ~0ull : at;
}

void compute_queues(Client &root) {
    uint64_t info[9] = {};
    root.call(WF_SEL_INFO, {}, info, 9);
    CHECK(info[8] & WF_CAP_QUEUES, "INFO has no compute queues");
    { // four-second buffers beside the desktop
        Client model;
        CHECK(model.submit(4000000, WF_SUBMIT_COMPUTE) && model.submit(4000000, WF_SUBMIT_COMPUTE), "a compute buffer was refused");
        root.submit(100, WF_SUBMIT_URGENT); // the desktop is in use: the app beside it gets the shared part of the ring
        const Result r = desktop_and_apps(root, 1, 5000, 3);
        printf("  %-42s frame done after %5.1f ms (worst %5.1f)\n", "one app, 5 ms, and 4 s compute buffers", r.mean, r.worst);
        CHECK(r.worst < 7.5, "a frame took %.1f ms beside a compute program", r.worst);
        CHECK(!model.done(model.sent[0].first), "a buffer of 4 s is done early");
        CHECK(model.done(model.sent[1].first, 9000000), "a compute buffer never ends");
        // Its queue is its own for good, with the flag or without
        const auto total = [] {
            unsigned n = 0;
            for (const SimQueue &q : queues) n += q.ran;
            return n;
        };
        const unsigned before = total();
        model.done(model.submit(100), 1000000);
        CHECK(total() == before + 1, "a compute client's later buffer went to the ring");
        model.close();
    }
    { // the host's second screen asks for a frame without being a client (this crashed the Astra)
        const uint32_t frame = root.submit(3000, WF_SUBMIT_URGENT);
        CHECK(!windfall::frame_done(threadArg, frame, 0), "a frame is done early");
        CHECK(windfall::frame_done(threadArg, frame, 1000000), "a frame is never done");
    }
    { // as many clients as queues: one each
        std::vector<Client> c(queueCount);
        const uint64_t begin = clock_us;
        for (Client &u : c) u.submit(50000, WF_SUBMIT_COMPUTE);
        for (Client &u : c) CHECK(u.done(u.sent[0].first, 1000000), "a compute buffer never ends");
        CHECK(clock_us - begin < 60000, "%u clients shared queues: %llu us", queueCount, (unsigned long long)(clock_us - begin));
        for (Client &u : c) u.close();
    }
    { // too much for one queue, and the ring's end
        Client u;
        IOReturn r = 0;
        unsigned n = 0;
        while (n < 1000 && u.submit(1000, WF_SUBMIT_COMPUTE, &r)) ++n;
        CHECK(n == 32 && r == kIOReturnBusy, "a compute client could submit %u, then 0x%x", n, unsigned(r));
        for (int i = 0; i < 200; ++i) {
            while (!u.submit(10, WF_SUBMIT_COMPUTE)) advance(500);
        }
        CHECK(u.done(u.sent.back().first, 1000000), "the ring's end stops a compute queue");
        u.close();
    }
    { // memory of a client that has gone, while its buffer still writes there
        Client u, v;
        const uint64_t mine = allocate(u, 12u << 20);
        CHECK(mine != ~0ull, "no memory");
        u.submit(300000, WF_SUBMIT_COMPUTE);
        const uint64_t ib = u.sent[0].second;
        u.close();
        CHECK(allocate(v, 12u << 20) == ~0ull, "memory that the card still writes to was given away");
        CHECK(!has_run(ib), "the test is too slow");
        advance(400000);
        CHECK(has_run(ib) && allocate(v, 12u << 20) == mine, "memory of a client that has gone is lost");
        v.close();
    }
    { // a buffer that never ends: the others go on, and new clients keep away from it
        Client stuck;
        stuck.submit(2000000000, WF_SUBMIT_COMPUTE);
        stuck.close();
        for (int i = 0; i < 20; ++i) {
            Client u;
            CHECK(u.done(u.submit(1000, WF_SUBMIT_COMPUTE), 10000), "a compute client got the queue that hangs");
            u.close();
        }
        CHECK(root.done(root.submit(1000, WF_SUBMIT_URGENT), 5000), "a compute queue that hangs stops the desktop");
    }
}

// Clients at random, some on the compute queues
void random_mix(Client &root) {
    for (unsigned round = 0; round < 10; ++round) {
        std::vector<Client> c(12);
        for (unsigned step = 0; step < 2000; ++step) {
            const size_t k = unsigned(rand()) % c.size();
            Client &u = c[k];
            if (rand() % 2) {
                if (!u.submit(1u + unsigned(rand()) % 3000, k % 2 ? WF_SUBMIT_COMPUTE : 0)) advance(1000);
            } else {
                advance(unsigned(rand()) % 1000);
            }
            if (u.sent.empty()) continue;
            const auto &[ticket, ib] = u.sent[unsigned(rand()) % u.sent.size()];
            uint64_t last;
            CHECK(!u.done(ticket, 0, &last) || has_run(ib), "ticket %u is done but its buffer has not run", ticket);
            for (size_t i = u.sent.size() > 40 ? u.sent.size() - 40 : 0; i < u.sent.size(); ++i)
                if (int32_t(uint32_t(last) - u.sent[i].first) >= 0)
                    CHECK(has_run(u.sent[i].second), "the last is %u, but %u has not run", uint32_t(last), u.sent[i].first);
            CHECK(!root.done(ticket) || has_run(ib), "another client hears that %u is done", ticket);
        }
        for (Client &u : c) {
            CHECK(u.sent.empty() || u.done(u.sent.back().first, 60000000), "the last submission never ends");
            size_t at = 0;
            for (const uint64_t ib : ran)
                if (at < u.sent.size() && ib == u.sent[at].second) ++at;
            CHECK(at == u.sent.size(), "a client's buffers ran out of order (%zu of %zu)", at, u.sent.size());
            u.close();
        }
        ran.clear();
        advance(100000);
    }
}

// PUSH: a channel for each client
void own_channels(Client &root) {
    uint64_t info[9] = {}, none = 0, at = 0;
    root.call(WF_SEL_INFO, {}, info, 9);
    CHECK(info[8] & WF_CAP_CHANNELS, "INFO doesn't say that there are channels");
    Client shared, c[kChannels - 1], late;
    uint32_t seq = 0, first = 0;
    // a long one in one channel, and in the shared one, delays nobody else
    const uint32_t slow = shared.submit(50000);
    CHECK(!c[0].push(3, 30000, first) && first == 1, "the first PUSH");
    CHECK(!c[1].push(1, 100, seq), "the second client's PUSH");
    CHECK(c[1].done(seq, 2000), "it waits for another client's");
    CHECK(!c[0].done(first) && !shared.done(slow), "the long ones are too fast");
    CHECK(!c[0].submit(1), "SUBMIT after PUSH");
    shared.sent.clear();
    CHECK(!shared.push(1, 1, seq), "PUSH after SUBMIT"); // the last channel
    CHECK(late.push(1, 1, seq) == kNoResources, "more clients than channels");
    // one that goes while the card still works for it: its memory and its channel wait for that
    CHECK(!c[0].call(WF_SEL_ALLOC, {16u << 20}, &at, 1), "all of the memory");
    c[0].close();
    CHECK(late.call(WF_SEL_ALLOC, {16u << 20}, &at, 1) == kIOReturnNoMemory, "memory that the card still writes was given away");
    CHECK(late.push(1, 1, seq) == kIOReturnBusy, "a channel with a client's work was given away");
    advance(100000);
    CHECK(!late.call(WF_SEL_ALLOC, {16u << 20}, &at, 1), "the memory never comes back");
    CHECK(!late.push(1, 1, seq) && seq == 1 && late.done(1, 1000), "the channel never comes back");
    // more than the ring holds, all in order
    c[1].sent.resize(1);
    unsigned busy = 0;
    ran.clear();
    for (int i = 0; i < 300; ++i) {
        IOReturn r;
        while ((r = c[1].push(1 + unsigned(rand()) % WF_PUSH_MAX, 5, seq)) == kIOReturnBusy) ++busy, advance(200);
        CHECK(!r, "PUSH %d: 0x%x", i, unsigned(r));
        if (i % 50 == 0) CHECK(c[1].done(seq - 1, 1000000), "PUSH %u never ends", seq - 1);
    }
    CHECK(busy, "the ring was never full");
    CHECK(c[1].done(seq, 1000000), "the last one never ends");
    CHECK(std::is_sorted(ran.begin(), ran.end()), "entries ran out of order");
    // what isn't commands
    for (const uint64_t e : {uint64_t(0x40000000), wf_nv_entry(0x40000001, 4), wf_nv_entry(1ull << 40, 4), wf_nv_entry(0, 4) | uint64_t(1) << 41})
        CHECK(late.call(WF_SEL_PUSH, {0}, &none, 1, {e}) == kIOReturnBadArgument, "the entry 0x%llx", (unsigned long long)e);
    CHECK(late.call(WF_SEL_PUSH, {0}, &none, 1) == kIOReturnBadArgument, "an empty PUSH");
    CHECK(late.call(WF_SEL_PUSH, {0}, &none, 1, std::vector<uint64_t>(WF_PUSH_MAX + 1, wf_nv_entry(0, 4))) == kIOReturnBadArgument, "a long PUSH");
    // a channel that the firmware took off the card: its client doesn't wait for ever, hears of it, and leaves its memory
    for (Client *u : {&shared, &c[1], &c[2], &late}) u->close();
    advance(100000);
    Client broken, next, other;
    CHECK(!broken.call(WF_SEL_ALLOC, {16u << 20}, &at, 1), "all of the memory again");
    CHECK(!broken.push(1, 100000000, first) && !other.push(1, 100, seq), "two clients again");
    uint32_t lost = 1; // its channel
    while (channels[lost].steps.empty()) ++lost;
    CHECK(!broken.done(first), "the endless one ended");
    uint32_t &flag = vram[(ringAt + lost * kStride + kNvFence + WF_NV_LOST) / 4], &fence = vram[(ringAt + lost * kStride + kNvFence) / 4];
    // for a moment the card's memory reads as something else
    const uint32_t before = fence;
    flag = fence = 0xbad0ac01;
    CHECK(!broken.done(first), "a fence that no one wrote");
    CHECK(!broken.push(1, 1, seq), "PUSH thinks the channel is lost");
    flag = 0, fence = before;
    flag = 1;
    CHECK(broken.done(first), "a client waits for a channel that is lost");
    CHECK(broken.push(1, 1, seq) == kIOReturnNotReady, "PUSH on a lost channel");
    CHECK(!other.push(1, 100, seq) && other.done(seq, 2000), "another channel was lost with it");
    broken.close();
    CHECK(!next.call(WF_SEL_ALLOC, {16u << 20}, &at, 1), "the memory of a lost channel never comes back");
    CHECK(!next.push(1, 100, seq) && next.done(seq, 2000), "the next client got the lost channel");
    channels[lost].steps.clear(), channels[lost].busyUntil = 0;
    flag = 0;
    for (Client *u : {&next, &other}) u->close();
    advance(100000);
    ran.clear();
}

// What is only so on an Nvidia card
void nvidia_only(Client &root) {
    uint64_t info[9] = {}, at = 0, none = 0;
    root.call(WF_SEL_INFO, {}, info, 9);
    CHECK((info[8] & (WF_CAP_NVIDIA | WF_CAP_GFX10 | WF_CAP_GFX12 | WF_CAP_QUEUES)) == WF_CAP_NVIDIA && info[3] == kNvVram && info[2] == kVram >> 20, "INFO");
    CHECK(!info[0], "clients for AMD's cards would use an Nvidia card");
    CHECK(!(info[8] & WF_CAP_NVIDIA_BLACKWELL), "a GA10x card is said to be a GB20x");
    Client a;
    CHECK(!a.call(WF_SEL_ALLOC, {1, WF_ALLOC_HOST}, &at, 1) && at == WF_HOST_OFFSET + kHostTaken, "windfall-nvidia's memory was given away: 0x%llx", (unsigned long long)at);
    CHECK(root.call(WF_SEL_MIRROR, {0, 640, 480, 2560}, &none, 0) == kIOReturnBadArgument, "a mirror on a card without display");
    windfall::flip(threadArg, 1); // the host still says these: no register may be written
    windfall::hw_cursor(threadArg, nullptr, 0, 0, 0, 0, 0);
    // What windfall-nvidia shows: the last framebuffer swapped in, and the pointer
    const uint64_t glyph = 48u << 20, pointed = uint32_t(-3) | uint64_t(70) << 32;
    uint64_t seen[3] = {9, 9, 9};
    const auto screen = [&](Client &c, uint64_t at) { return c.call(WF_SEL_SCREEN, {at}, seen, 3); };
    CHECK(screen(a, glyph) == kIOReturnNotPrivileged && screen(root, kVram) == kIOReturnBadArgument, "SCREEN for anyone, or anywhere");
    CHECK(!root.call(WF_SEL_MIRROR, {0, 0, 0, 0}, &none, 0), "the host's pointer was refused");
    CHECK(!screen(root, glyph) && !seen[0] && !seen[2], "a flip from before SCREEN");
    std::vector<uint32_t> px(40 * 20, 0x80402010);
    windfall::flip(threadArg, 2);
    windfall::flip(threadArg, 3); // there is none
    windfall::hw_cursor(threadArg, reinterpret_cast<const uint8_t *>(px.data()), 160, 32, 20, -3, 70);
    CHECK(!screen(root, glyph) && seen[0] == 3 && seen[1] == pointed && seen[2] == 1, "SCREEN says %u, 0x%llx, %u", unsigned(seen[0]), (unsigned long long)seen[1], unsigned(seen[2]));
    unsigned wrong = 0;
    for (uint32_t y = 0; y < WF_GLYPH_SIDE; ++y)
        for (uint32_t x = 0; x < WF_GLYPH_SIDE; ++x) wrong += vram[glyph / 4 + y * WF_GLYPH_SIDE + x] != (x < 32 && y < 20 ? 0x80402010u : 0);
    CHECK(!wrong, "%u pixels of the pointer are wrong", wrong);
    windfall::hw_cursor(threadArg, nullptr, 0, 0, 0, 0, 0);
    CHECK(!screen(root, glyph) && !seen[2] && seen[0] == 3, "the pointer is still there");
    CHECK(!screen(root, 0) && !seen[0], "SCREEN doesn't end");
    px.assign(px.size(), 1);
    windfall::hw_cursor(threadArg, reinterpret_cast<const uint8_t *>(px.data()), 160, 32, 20, 0, 0);
    CHECK(vram[glyph / 4] == 0x80402010, "the pointer's picture was written after the end");
    // windfall-nvidia stops while work is on the card
    const uint32_t t = a.submit(1000000);
    const std::vector<uint64_t> off{0, 0, 0, 0, 0, 0, 0, 0, WF_NV_CARD, 0, 0, 0, 0, 0};
    CHECK(!root.call(WF_SEL_HANDOFF, off, &none, 0), "the end was refused");
    CHECK(a.call(WF_SEL_WAIT, {t, 5000000}, &none, 1) == kIOReturnNotReady, "a client waits for a card that has stopped");
    CHECK(!a.submit(1), "work for a card that has stopped");
    a.close();
    // A Blackwell card is the same to the kernel, and clients are told
    std::vector<uint64_t> blackwell{ringAt, 2 * WF_NV_RING_ENTRIES, 0, ringAt + kNvFence, 0, kNvVram, 32u << 20, 16u << 20, WF_NV_CARD_BLACKWELL,
                                    kUserdAt, kDoorbell, kHostTaken, 0, kVram >> 20};
    CHECK(!root.call(WF_SEL_HANDOFF, blackwell, &none, 0), "a Blackwell card was refused");
    root.call(WF_SEL_INFO, {}, info, 9);
    CHECK((info[8] & (WF_CAP_NVIDIA | WF_CAP_NVIDIA_BLACKWELL)) == (WF_CAP_NVIDIA | WF_CAP_NVIDIA_BLACKWELL) && !info[0], "INFO of a Blackwell card");
    CHECK(!root.call(WF_SEL_HANDOFF, off, &none, 0), "the end was refused");
}
// The card's HD Audio function: its registers and the end of the host window, which nothing else gets, for root alone
void sound(Client &root) {
    uint64_t host[4] = {}, at = 0;
    Client user;
    CHECK(!root.call(WF_SEL_HOST, {}, host, 2) && host[0] == kHostPa && host[1] == kHostBytes && !host[2], "HOST for an older program");
    CHECK(!root.call(WF_SEL_HOST, {}, host, 4) && host[1] == kHostBytes && host[2] == kHostPa + kHostBytes && host[3] == windfall::kSoundBytes, "HOST");
    mappedAt = 0;
    CHECK(user.map(WF_MAP_SOUND) == kIOReturnNotPrivileged && user.map(WF_MAP_SOUND_MEMORY) == kIOReturnNotPrivileged && !mappedAt, "anyone gets the sound function");
    root.map(WF_MAP_SOUND);
    CHECK(mappedAt == kSoundCpu && mappedBytes == windfall::kSoundRegs, "its registers are at 0x%llx", (unsigned long long)mappedAt);
    root.map(WF_MAP_SOUND_MEMORY);
    CHECK(mappedAt == host[2] && mappedBytes == host[3], "its memory is at 0x%llx", (unsigned long long)mappedAt);
    root.map(WF_MAP_HOST_WINDOW);
    CHECK(mappedAt == kHostPa && mappedBytes == kHostBytes, "the host window reaches into it");
    CHECK(user.call(WF_SEL_ALLOC, {kHostBytes + 1, WF_ALLOC_HOST}, &at, 1) == kIOReturnNoMemory, "its memory was given away");
    CHECK(!user.call(WF_SEL_ALLOC, {kHostBytes, WF_ALLOC_HOST}, &at, 1), "the rest of the window");
    user.close();
}
} // namespace

int main() {
    windfall::Card card{};
    card.vramCpu = kVramCpu, card.vramBytes = kVram, card.regsCpu = kRegsCpu, card.regsBytes = 16u << 20;
    card.hostPa = kHostPa, card.hostBytes = kHostBytes + windfall::kSoundBytes, card.soundCpu = kSoundCpu;
    card.device = 0x7550;
    windfall::publish(card);
    if (!svcTable) return puts("the service was not published"), 1;
    Client root(true);
    for (const bool old : {false, true}) {
        gfx8 = old;
        for (const uint32_t seq : {7u, 0xfffffff0u}) { // the second wraps
            printf("%s, tickets from %u:\n", old ? "GFX8" : "GFX12", seq);
            hand_off(root, 16384, seq);
            limits(root);
            closing(root);
            random_clients(root);
            if (seq == 7) {
                sound(root);
                alone();
                fair_shares();
                who_waits(root);
            }
        }
    }
    gfx8 = false;
    for (const unsigned how : {WF_KICK_POLL, WF_KICK_REGISTER})
        for (const uint32_t seq : {7u, 0xfffffff0u}) {
            printf("GFX12 with compute queues, told %s, tickets from %u:\n", how == WF_KICK_POLL ? "to poll" : "by register", seq);
            hand_off(root, 16384, seq, 8, how);
            random_mix(root);
            compute_queues(root);
        }
    nvidia = true;
    for (const uint32_t seq : {7u, 0xfffffff0u}) {
        printf("Nvidia, tickets from %u:\n", seq);
        manyChannels = false; // the same offsets with one channel first: the kernel has to map more later
        hand_off(root, 0, seq);
        uint32_t none = 0;
        Client one;
        CHECK(one.push(1, 1, none) == kIOReturnBadArgument, "PUSH without channels");
        one.close();
        manyChannels = true;
        hand_off(root, 0, seq);
        own_channels(root);
        limits(root);
        closing(root);
        random_clients(root);
        if (seq == 7) {
            alone();
            fair_shares();
            who_waits(root);
        }
        nvidia_only(root);
    }
    { // more on the card than the ring holds: without turns, nothing is held back
        hand_off(root, 0, 7);
        turns(root, WF_TURNS_OFF);
        std::vector<Client> c(6);
        for (int i = 0; i < 600; ++i) CHECK(c[size_t(i) % 6].submit(20), "refused");
        for (Client &u : c) CHECK(u.done(u.sent.back().first, 1000000), "a full ring stops the card");
        for (Client &u : c) u.close();
        turns(root, WF_TURNS_ON);
    }
    nvidia = false;
    steps.clear();
    hand_off(root, 16384, 7); // without them, the flag means nothing
    Client plain;
    CHECK(plain.done(plain.submit(1000, WF_SUBMIT_COMPUTE), 100000), "a compute buffer on the ring never ends");
    CHECK(steps.empty() && ran.size() == 1, "it did not run on the ring");
    printf("%s\n", problems ? "FAILED" : "Clients take turns, and compute queues: passed");
    return problems != 0;
}
