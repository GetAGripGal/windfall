// SPDX-License-Identifier: MIT
// Polaris's video blocks: UVD 6.3 decodes H.264 and HEVC and encodes HEVC, VCE 3.4 encodes H.264. Part of gfx8.cpp.
// They reach VRAM only: without a page table, and the graphics ring's DMA brings pictures and streams there and back.
// The sequences follow Linux 6.18's uvd_v6_0.c, vce_v3_0.c, amdgpu_uvd.c, amdgpu_vce.c and polaris10_smumgr.c (MIT, Copyright
// Advanced Micro Devices, Inc.), registers uvd_6_0_d.h, vce_3_0_d.h and their _sh_mask.h files.
namespace {

enum : uint32_t {
    mmUVD_SUVD_CGC_GATE = 0x3be4,
    mmUVD_SUVD_CGC_CTRL = 0x3be6,
    mmUVD_GPCOM_VCPU_CMD = 0x3bc3,
    mmUVD_GPCOM_VCPU_DATA0 = 0x3bc4,
    mmUVD_GPCOM_VCPU_DATA1 = 0x3bc5,
    mmUVD_UDEC_ADDR_CONFIG = 0x3bd3,
    mmUVD_UDEC_DB_ADDR_CONFIG = 0x3bd4,
    mmUVD_UDEC_DBW_ADDR_CONFIG = 0x3bd5,
    mmUVD_NO_OP = 0x3bff,
    mmUVD_RB_BASE_LO2 = 0x3c21, // then BASE_HI2, SIZE2, RPTR2, WPTR2, and the same of the first ring
    mmUVD_RB_BASE_LO = 0x3c26,
    mmUVD_LMI_VCPU_CACHE_64BIT_BAR_HIGH = 0x3c5e,
    mmUVD_LMI_VCPU_CACHE_64BIT_BAR_LOW = 0x3c5f,
    mmUVD_LMI_RBC_IB_64BIT_BAR_HIGH = 0x3c66,
    mmUVD_LMI_RBC_IB_64BIT_BAR_LOW = 0x3c67,
    mmUVD_LMI_RBC_RB_64BIT_BAR_HIGH = 0x3c68,
    mmUVD_LMI_RBC_RB_64BIT_BAR_LOW = 0x3c69,
    mmUVD_SEMA_CNTL = 0x3d00,
    mmUVD_CTX_INDEX = 0x3d28, // then CTX_DATA
    mmUVD_CGC_GATE = 0x3d2a,
    mmUVD_CGC_CTRL = 0x3d2c,
    mmUVD_GP_SCRATCH4 = 0x3d38,
    mmUVD_LMI_CTRL2 = 0x3d3d,
    mmUVD_MASTINT_EN = 0x3d40,
    mmUVD_LMI_CTRL = 0x3d66,
    mmUVD_LMI_STATUS = 0x3d67,
    mmUVD_LMI_SWAP_CNTL = 0x3d6d,
    mmUVD_MP_SWAP_CNTL = 0x3d6f,
    mmUVD_MPC_SET_MUXA0 = 0x3d79, // then MUXA1, MUXB0, MUXB1, MUX, ALU
    mmUVD_VCPU_CACHE_OFFSET0 = 0x3d82, // then SIZE0, OFFSET1, SIZE1, OFFSET2, SIZE2
    mmUVD_VCPU_CNTL = 0x3d98,
    mmUVD_SOFT_RESET = 0x3da0,
    mmUVD_LMI_RBC_IB_VMID = 0x3da1,
    mmUVD_RBC_IB_SIZE = 0x3da2,
    mmUVD_RBC_RB_RPTR = 0x3da4,
    mmUVD_RBC_RB_WPTR = 0x3da5,
    mmUVD_RBC_RB_WPTR_CNTL = 0x3da6,
    mmUVD_RBC_RB_CNTL = 0x3da9,
    mmUVD_RBC_RB_RPTR_ADDR = 0x3daa,
    mmUVD_STATUS = 0x3daf,
    mmUVD_SEMA_TIMEOUT_STATUS = 0x3db0, // then WAIT_INCOMPLETE, WAIT_FAULT and SIGNAL_INCOMPLETE_TIMEOUT_CNTL
    mmUVD_CONTEXT_ID = 0x3dbd,
    mmUVD_POWER_STATUS = 0x38c4,

    mmVCE_STATUS = 0x8001,
    mmVCE_VCPU_CNTL = 0x8005,
    mmVCE_VCPU_CACHE_OFFSET0 = 0x8009, // as UVD's
    mmVCE_SOFT_RESET = 0x8048,
    mmVCE_RB_BASE_LO2 = 0x805b, // then BASE_HI, SIZE, RPTR and WPTR of each ring
    mmVCE_RB_BASE_LO = 0x8060,
    mmVCE_RB_BASE_LO3 = 0x80d4,
    mmVCE_RB_ARB_CTRL = 0x809f,
    mmVCE_CLOCK_GATING_A = 0x80be,
    mmVCE_CLOCK_GATING_B = 0x80bf,
    mmVCE_UENC_CLOCK_GATING = 0x81ef,
    mmVCE_UENC_REG_CLOCK_GATING = 0x81f0,
    mmVCE_UENC_CLOCK_GATING_2 = 0x8210,
    mmVCE_UENC_DMA_DCLK_CTRL = 0x8390,
    mmVCE_SYS_INT_EN = 0x8540, // then SYS_INT_STATUS
    mmVCE_LMI_CTRL2 = 0x859d,
    mmVCE_LMI_CTRL = 0x85a6,
    mmVCE_LMI_STATUS = 0x85a7,
    mmVCE_LMI_VM_CTRL = 0x85a8,
    mmVCE_LMI_SWAP_CNTL = 0x85ad, // then SWAP_CNTL1
    mmVCE_LMI_CACHE_CTRL = 0x85bd,
    mmVCE_LMI_VCPU_CACHE_40BIT_BAR0 = 0x8616, // then BAR1, BAR2
};
constexpr uint32_t UVD_STALL_ARB_UMC = 1u << 8, UVD_VCPU_SOFT_RESET = 1u << 3, UVD_VCPU_CLK_EN = 1u << 9, SOFT_RESET_UVD = 1u << 18, SOFT_RESET_VCE0 = 1u << 24;
constexpr uint32_t LMI_WRITES_CLEAN = 1u << 1 | 1u << 3 | 1u << 5; // WRITE_CLEAN, VCPU_LMI_WRITE_CLEAN, UMC_WRITE_CLEAN
constexpr uint32_t VCE_ALL_PIPE = 0x07; // GRBM_GFX_INDEX for VCE's registers

// The desktop's pictures begin at 16 MiB, and nothing else uses what is before them
constexpr uint64_t kVideoMemory = 12u << 20, kVideoBytes = 4u << 20;
constexpr uint32_t kUvdHandles = 40, kUvdHeapBytes = 256u << 10, kUvdStackBytes = (200u << 10) + kUvdHandles * (50u << 10);
constexpr uint64_t kVceMemory = 0x2d0000;
constexpr uint32_t kVceFirmwareBytes = 384u << 10, kVceStackBytes = 64u << 10, kVceDataBytes = (16u << 10) * 16 + (52u << 10);
constexpr uint64_t kVideoRings = 0x390000, kVideoFences = 0x398000, kVideoIb = 0x3a0000;
constexpr uint32_t kVideoRingDwords = 1024, kVideoIbBytes = 64u << 10;
static_assert(kVceMemory + 256 + kVceFirmwareBytes + kVceStackBytes + kVceDataBytes <= kVideoRings);

class PolarisVideo final : public VideoBlock {
public:
    explicit PolarisVideo(const Bus &bus) : g_{bus} {}
    ~PolarisVideo() override {
        const CardLock lock;
        stop();
    }

    bool start(const char *fwDir) {
        const CardLock lock;
        if (!init_layout(g_) || g_.bus.vramSize < kVideoMemory + kVideoBytes) return false;
        g_.area = kVideoMemory;
        Firmware uvd, vce;
        const char *chip = firmware_chip(g_.bus.deviceId, g_.bus.revision);
        if (!load_firmware(fwDir, chip, "uvd", uvd) || !load_firmware(fwDir, chip, "vce", vce)) return false;
        const uint32_t image = (uvd.dwords * 4 + 8 + 4095) & ~4095u;
        if (image + kUvdHeapBytes + kUvdStackBytes > kVceMemory || vce.dwords * 4 > kVceFirmwareBytes) return printf("  video firmware too large\n"), false;
        stop(); // a process that was killed left them running
        for (uint64_t at = 0; at < kVideoBytes; at += 4) *g_.cpu(at) = 0;
        vram_copy(g_, 0, uvd.ucode, uvd.dwords * 4);
        vram_copy(g_, kVceMemory, vce.ucode, vce.dwords * 4);
        g_.publish();
        clocks(true);
        started_ = true;
        for (Engine &e : engines_) e.wptr = 0;
        bool ok = start_uvd(image) && start_vce();
        // Each answers with its first fence
        for (const VideoWork w : {VideoWork::Decode, VideoWork::EncodeHevc, VideoWork::EncodeH264}) ok = ok && run({}, w);
        printf("The video blocks %s\n", ok ? "run" : "DO NOT START");
        return ok;
    }

    bool run(const std::vector<uint32_t> &ib, VideoWork what) override {
        if (stuck_ || ib.size() * 4 > kVideoIbBytes) return false;
        const uint32_t n = uint32_t(what);
        const uint64_t commands = kVideoIb + n * kVideoIbBytes, done = kVideoFences + n * 256;
        for (size_t i = 0; i < ib.size(); ++i) *g_.cpu(commands + 4 * i) = ib[i];
        const uint32_t fence = ++engines_[n].fence;
        const uint64_t from = g_.mc(commands), to = g_.mc(done);
        std::vector<uint32_t> p;
        if (what == VideoWork::Decode) { // type 0 packets: a register and its value
            if (!ib.empty())
                p = {mmUVD_LMI_RBC_IB_VMID, 0, mmUVD_LMI_RBC_IB_64BIT_BAR_LOW, uint32_t(from), mmUVD_LMI_RBC_IB_64BIT_BAR_HIGH, uint32_t(from >> 32),
                     mmUVD_RBC_IB_SIZE, uint32_t(ib.size())};
            p.insert(p.end(), {mmUVD_CONTEXT_ID, fence, mmUVD_GPCOM_VCPU_DATA0, uint32_t(to), mmUVD_GPCOM_VCPU_DATA1, uint32_t(to >> 32) & 0xff,
                               mmUVD_GPCOM_VCPU_CMD, 0, mmUVD_GPCOM_VCPU_DATA0, 0, mmUVD_GPCOM_VCPU_DATA1, 0, mmUVD_GPCOM_VCPU_CMD, 2});
            while (p.size() % 16) p.insert(p.end(), {mmUVD_NO_OP, 0});
        } else {
            if (what == VideoWork::EncodeHevc && !ib.empty()) p = {0x102, 0, uint32_t(from), uint32_t(from >> 32), uint32_t(ib.size())}; // HEVC_ENC_CMD_IB_VM
            else if (!ib.empty()) p = {0x102, 0, uint32_t(from), uint32_t(from >> 32), uint32_t(ib.size())}; // VCE_CMD_IB_VM
            // FENCE, END. No TRAP: VCE waits until somebody acknowledges the interrupt.
            p.insert(p.end(), {3, uint32_t(to), uint32_t(to >> 32), fence});
            if (g_videoTrial & 32) p.push_back(4);
            p.push_back(1);
            p.resize((p.size() + 63) & ~size_t(63)); // 0 is NO_OP
        }
        uint32_t &wptr = engines_[n].wptr;
        for (const uint32_t v : p) *g_.cpu(ring(what) + wptr * 4) = v, wptr = (wptr + 1) % kVideoRingDwords;
        g_.publish();
        if (what == VideoWork::Decode) g_.wr(mmUVD_RBC_RB_WPTR, wptr);
        else if (what == VideoWork::EncodeHevc) g_.wr(mmUVD_RB_BASE_LO + 4, wptr);
        else vce([&] { g_.wr(mmVCE_RB_BASE_LO + 4, wptr); });
        uint32_t got = 0;
        if (poll([&] { return g_.invalidate(), *g_.cpu(done); }, fence, got, 2000000)) return settle(what), true;
        stuck_ = true;
        printf("The %s stopped at fence %u, not %u\n", what == VideoWork::Decode ? "video decoder" : what == VideoWork::EncodeHevc ? "HEVC encoder" : "H.264 encoder", got, fence);
        report();
        return false;
    }
    uint64_t address(uint64_t offset) const override { return g_.fbStart + offset; }
    uint32_t interface() const override { return 0; }
    uint32_t generation() const override { return 3; }
    uint64_t share(const std::vector<HostMemory> &) override { return 0; }

private:
    struct Engine {
        uint32_t wptr = 0, fence = 0;
        uint32_t runs = 0, waited = 0, late = 0; // TEMPORARY, with longest
        uint64_t longest = 0;
    };
    static constexpr uint64_t ring(VideoWork what) { return kVideoRings + uint32_t(what) * kVideoRingDwords * 4; }
    // VCE's registers answer to one of its pipes. Short: the index is everybody's.
    template <class F> void vce(F &&f) const {
        g_.wr(mmGRBM_GFX_INDEX, VCE_ALL_PIPE);
        f();
        g_.wr(mmGRBM_GFX_INDEX, GRBM_GFX_INDEX_BROADCAST);
    }
    void encoder_ring(uint32_t regs, uint64_t at) const {
        g_.wr(regs + 3, 0), g_.wr(regs + 4, 0);
        g_.wr(regs, uint32_t(g_.mc(at))), g_.wr(regs + 1, uint32_t(g_.mc(at) >> 32)), g_.wr(regs + 2, kVideoRingDwords);
    }

    // The fence can overtake the last bytes of a picture: until the block has written everything
    void settle(VideoWork what) {
        if (what == VideoWork::EncodeH264 && g_videoTrial & 32) {
            uint32_t got = 0;
            for (int i = 0; i < 1000 && !(got & 8); ++i) vce([&] { got = g_.rd(mmVCE_SYS_INT_EN + 1); });
            vce([&] { g_.wr(mmVCE_SYS_INT_EN + 1, 8); });
            printf("  trap 0x%x\n", got);
        }
        if (g_videoTrial & 512) sleep_us(3000);
        if (g_videoTrial & 16) return;
        const uint64_t from = now_us();
        uint32_t status = 0, first = 0, n = 0;
        do {
            if (what == VideoWork::EncodeH264) vce([&] { status = g_.rd(mmVCE_LMI_STATUS); });
            else status = g_.rd(mmUVD_LMI_STATUS);
            if (!n++) first = status;
        } while ((status & LMI_WRITES_CLEAN) != LMI_WRITES_CLEAN && now_us() - from < 5000);
        Engine &e = engines_[uint32_t(what)];
        const uint64_t took = now_us() - from;
        const bool late = (status & LMI_WRITES_CLEAN) != LMI_WRITES_CLEAN;
        e.waited += n > 1, e.late += late, e.longest = std::max(e.longest, took), ++e.runs;
        if (e.runs <= 3 || (late && e.late <= 3)) printf("  settle %u: status 0x%x, then 0x%x after %llu us\n", uint32_t(what), first, status, static_cast<unsigned long long>(took));
        if (e.runs % 60 == 0) printf("  settle %u: %u runs, %u waited, %u late, longest %llu us\n", uint32_t(what), e.runs, e.waited, e.late, static_cast<unsigned long long>(e.longest)), fflush(stdout);
    }

    // The SMC raises the blocks' clocks and voltage. The levels it may use: the highest, as Linux has it.
    void clocks(bool on) const {
        if (!dpm_running(g_.bus)) {
            if (on) printf("  no power management: the video blocks keep the clocks they start with\n");
            return;
        }
        constexpr uint32_t kDpmTable = 52, kLevelCounts = 212, kBootLevels = 1576; // smu74.h, smu74_discrete.h: UVD's byte, then VCE's
        const uint32_t table = smc_rd(g_, kSmcFirmwareHeader + kDpmTable), counts = smc_rd(g_, table + kLevelCounts);
        struct { uint32_t shift; uint16_t mask, enable, disable; } blocks[] = {{24, 0x12d, 0x154, 0x155}, {16, 0x12e, 0x15a, 0x15b}}; // PPSMC_MSG_*DPM_*
        for (const auto &b : blocks) {
            const uint32_t levels = counts >> b.shift & 0xff;
            if (!levels || levels > 8) continue;
            if (!on) {
                smc_msg(g_, b.disable, 0, false);
                continue;
            }
            smc_mask(g_, table + kBootLevels, 0xffu << b.shift, (levels - 1) << b.shift);
            smc_msg(g_, b.mask, 1u << (levels - 1));
            smc_msg(g_, b.enable, 0, false);
        }
    }

    // The gates open and closed by software only: else the memory interface can stop with writes left (uvd_v6_0_set_clockgating_state)
    void uvd_clocks_on() const {
        printf("  UVD: gates 0x%x 0x%x, control 0x%x 0x%x\n", g_.rd(mmUVD_CGC_GATE), g_.rd(mmUVD_SUVD_CGC_GATE), g_.rd(mmUVD_CGC_CTRL), g_.rd(mmUVD_SUVD_CGC_CTRL)); // TEMPORARY
        g_.mask(mmUVD_SUVD_CGC_GATE, 0, 0x1fff);
        g_.wr(mmUVD_CGC_GATE, 0);
        if (g_videoTrial & 256) return;
        g_.mask(mmUVD_CGC_CTRL, 0xfffff802 /* all *_MODE */ | 0x7fc, 1 | 1u << 2 | 4u << 6); // DYN_CLOCK_MODE, CLK_GATE_DLY_TIMER, CLK_OFF_DELAY
        g_.mask(mmUVD_SUVD_CGC_CTRL, 0x1f, 0);
        constexpr uint32_t kCgcMemCtrl = 0xc0;
        g_.wr(mmUVD_CTX_INDEX, kCgcMemCtrl);
        const uint32_t v = g_.rd(mmUVD_CTX_INDEX + 1);
        g_.wr(mmUVD_CTX_INDEX, kCgcMemCtrl), g_.wr(mmUVD_CTX_INDEX + 1, v | 0xfff);
    }

    bool start_uvd(uint32_t image) const {
        const uint64_t at = g_.mc(0);
        g_.wr(mmUVD_CGC_GATE, 0);
        g_.mask(mmUVD_SUVD_CGC_GATE, 0, 0x1fff);
        g_.mask(mmUVD_POWER_STATUS, 1u << 2, 0);
        g_.wr(mmUVD_LMI_VCPU_CACHE_64BIT_BAR_LOW, uint32_t(at));
        g_.wr(mmUVD_LMI_VCPU_CACHE_64BIT_BAR_HIGH, uint32_t(at >> 32));
        uint32_t offset = 256, reg = mmUVD_VCPU_CACHE_OFFSET0; // behind the file's own header
        for (const uint32_t bytes : {image - 256, kUvdHeapBytes, kUvdStackBytes}) g_.wr(reg++, offset >> 3), g_.wr(reg++, bytes), offset += bytes;
        const uint32_t tiles = g_.rd(mmGB_ADDR_CONFIG);
        for (const uint32_t r : {mmUVD_UDEC_ADDR_CONFIG, mmUVD_UDEC_DB_ADDR_CONFIG, mmUVD_UDEC_DBW_ADDR_CONFIG}) g_.wr(r, tiles);
        g_.wr(mmUVD_GP_SCRATCH4, kUvdHandles);

        g_.mask(mmUVD_MASTINT_EN, 1u << 1, 0);
        g_.mask(mmUVD_LMI_CTRL2, 0, UVD_STALL_ARB_UMC);
        sleep_us(1000);
        g_.wr(mmUVD_SOFT_RESET, 0x20ef); // RBC, LBSI, LMI, VCPU, CSM, CXW, TAP, LMI_UMC
        sleep_us(5000);
        g_.mask(mmSRBM_SOFT_RESET, SOFT_RESET_UVD, 0);
        sleep_us(5000);
        g_.wr(mmUVD_LMI_CTRL, 0x40 | 1u << 8 | 1u << 9 | 1u << 13 | 1u << 20 | 1u << 21); // the timers, coherency, REQ_MODE
        g_.wr(mmUVD_LMI_SWAP_CNTL, 0), g_.wr(mmUVD_MP_SWAP_CNTL, 0);
        reg = mmUVD_MPC_SET_MUXA0;
        for (const uint32_t v : {0x40c2040u, 0u, 0x40c2040u, 0u, 0x88u, 0u}) g_.wr(reg++, v);
        g_.wr(mmUVD_SOFT_RESET, UVD_VCPU_SOFT_RESET);
        sleep_us(5000);
        g_.wr(mmUVD_VCPU_CNTL, UVD_VCPU_CLK_EN);
        g_.mask(mmUVD_LMI_CTRL2, UVD_STALL_ARB_UMC, 0);
        g_.wr(mmUVD_SOFT_RESET, 0);
        sleep_us(10000);
        bool ok = false;
        for (int i = 0; i < 3 && !ok; ++i) {
            uint32_t got;
            ok = poll([&] { return g_.rd(mmUVD_STATUS) >> 1 & 1; }, 1, got, 1000000);
            if (ok) break;
            g_.mask(mmUVD_SOFT_RESET, 0, UVD_VCPU_SOFT_RESET), sleep_us(10000);
            g_.mask(mmUVD_SOFT_RESET, UVD_VCPU_SOFT_RESET, 0), sleep_us(10000);
        }
        if (!ok) return printf("  UVD's firmware does not start\n"), report(), false;
        g_.mask(mmUVD_MASTINT_EN, 0, 1u << 1 | 1u << 2);
        g_.mask(mmUVD_STATUS, 2u << 1, 0);

        uvd_clocks_on();
        const uint64_t decode = g_.mc(ring(VideoWork::Decode));
        constexpr uint32_t kNoFetch = 1u << 16;
        const uint32_t control = 12 /* log2 of the bytes */ | 1u << 8 | 1u << 24 | 1u << 28; // RB_BLKSZ, RB_NO_UPDATE, RB_RPTR_WR_EN
        static_assert(kVideoRingDwords * 4 == 1u << 12);
        g_.wr(mmUVD_RBC_RB_CNTL, control | kNoFetch);
        g_.wr(mmUVD_RBC_RB_WPTR_CNTL, 0);
        g_.wr(mmUVD_RBC_RB_RPTR_ADDR, uint32_t(decode >> 32) >> 2);
        g_.wr(mmUVD_LMI_RBC_RB_64BIT_BAR_LOW, uint32_t(decode));
        g_.wr(mmUVD_LMI_RBC_RB_64BIT_BAR_HIGH, uint32_t(decode >> 32));
        g_.wr(mmUVD_RBC_RB_RPTR, 0), g_.wr(mmUVD_RBC_RB_WPTR, 0);
        g_.wr(mmUVD_RBC_RB_CNTL, control);
        encoder_ring(mmUVD_RB_BASE_LO, ring(VideoWork::EncodeHevc));
        encoder_ring(mmUVD_RB_BASE_LO2, kVideoRings + 3 * kVideoRingDwords * 4); // unused
        for (uint32_t i = 1; i < 4; ++i) g_.wr(mmUVD_SEMA_TIMEOUT_STATUS + i, 0xfffff);
        g_.wr(mmUVD_SEMA_TIMEOUT_STATUS, 8), g_.wr(mmUVD_SEMA_CNTL, 3);
        return true;
    }

    // All its clocks on, or the first picture never ends (vce_v3_0_set_clockgating_state). After the start, which sets some of them.
    void vce_clocks_on() const {
        vce([&] {
            g_.mask(mmVCE_CLOCK_GATING_A, 0xff, 4u << 4); // the delays for on and off
            g_.mask(mmVCE_UENC_CLOCK_GATING, 0xff, 4u << 4);
            g_.mask(mmVCE_RB_ARB_CTRL, 0, 1u << 16); // VCE_CGTT_OVERRIDE while they change
            g_.mask(mmVCE_CLOCK_GATING_B, 0xef0000, 0x1ff);
            g_.mask(mmVCE_UENC_CLOCK_GATING, 0xffc00000, 0x3ff000);
            g_.mask(mmVCE_UENC_CLOCK_GATING_2, 1u << 16, 2);
            g_.mask(mmVCE_UENC_REG_CLOCK_GATING, 0, 0x37f);
            g_.mask(mmVCE_UENC_DMA_DCLK_CTRL, 0, 0xf);
            if (!(g_videoTrial & 64)) g_.mask(mmVCE_RB_ARB_CTRL, 1u << 16, 0);
        });
    }

    bool start_vce() const {
        const uint64_t at = g_.mc(kVceMemory);
        vce([&] {
            encoder_ring(mmVCE_RB_BASE_LO, ring(VideoWork::EncodeH264));
            encoder_ring(mmVCE_RB_BASE_LO2, kVideoRings + 4 * kVideoRingDwords * 4); // unused
            encoder_ring(mmVCE_RB_BASE_LO3, kVideoRings + 5 * kVideoRingDwords * 4);
            g_.mask(mmVCE_CLOCK_GATING_A, 1u << 16, 0);
            g_.mask(mmVCE_UENC_CLOCK_GATING, 0xff9ff000, 0x1ff000);
            g_.mask(mmVCE_UENC_REG_CLOCK_GATING, 0x3f, 0x3f);
            g_.wr(mmVCE_CLOCK_GATING_B, 0x1ff);
            g_.wr(mmVCE_LMI_CTRL, 0x398000);
            g_.mask(mmVCE_LMI_CACHE_CTRL, 1, 0);
            g_.wr(mmVCE_LMI_SWAP_CNTL, 0), g_.wr(mmVCE_LMI_SWAP_CNTL + 1, 0);
            g_.wr(mmVCE_LMI_VM_CTRL, 0);
            g_.mask(mmVCE_VCPU_CNTL, 0, 1u << 20);
            for (uint32_t i = 0; i < 3; ++i) g_.wr(mmVCE_LMI_VCPU_CACHE_40BIT_BAR0 + i, uint32_t(at >> 8));
            uint32_t offset = 256, reg = mmVCE_VCPU_CACHE_OFFSET0;
            for (const uint32_t bytes : {kVceFirmwareBytes, kVceStackBytes, kVceDataBytes}) g_.wr(reg++, offset), g_.wr(reg++, bytes), offset += bytes;
            g_.mask(mmVCE_LMI_CTRL2, 1u << 8, 0);
            g_.mask(mmVCE_SYS_INT_EN, 1u << 3, g_videoTrial & 32 ? 1u << 3 : 0); // TRAP_INTERRUPT_EN
            g_.wr(mmVCE_SYS_INT_EN + 1, 1u << 3);
            g_.mask(mmVCE_STATUS, 0, 1);
            g_.mask(mmVCE_VCPU_CNTL, 0x200001, 1);
            g_.mask(mmVCE_SOFT_RESET, 1, 0);
        });
        sleep_us(100000);
        bool ok = false;
        for (int i = 0; i < 3 && !ok; ++i) {
            const uint64_t end = now_us() + 1000000;
            do {
                vce([&] { ok = g_.rd(mmVCE_STATUS) & 2; });
                if (!ok) sleep_us(10000);
            } while (!ok && now_us() < end);
            if (ok) break;
            vce([&] { g_.mask(mmVCE_SOFT_RESET, 0, 1); }), sleep_us(10000);
            vce([&] { g_.mask(mmVCE_SOFT_RESET, 1, 0); }), sleep_us(10000);
        }
        vce([&] { g_.mask(mmVCE_STATUS, 1, 0); });
        if (!ok) return printf("  VCE's firmware does not start\n"), report(), false;
        vce_clocks_on();
        report();
        return true;
    }

    void stop() {
        const bool decoder = g_.rd(mmUVD_VCPU_CNTL) & UVD_VCPU_CLK_EN;
        bool encoder = false;
        vce([&] { encoder = g_.rd(mmVCE_VCPU_CNTL) & 1; });
        if (decoder) {
            g_.wr(mmUVD_RBC_RB_CNTL, 0x11010101);
            g_.mask(mmUVD_LMI_CTRL2, 0, UVD_STALL_ARB_UMC);
            sleep_us(1000);
            g_.wr(mmUVD_SOFT_RESET, UVD_VCPU_SOFT_RESET);
            sleep_us(5000);
            g_.wr(mmUVD_VCPU_CNTL, 0);
            g_.mask(mmUVD_LMI_CTRL2, UVD_STALL_ARB_UMC, 0);
            g_.wr(mmUVD_STATUS, 0);
        }
        if (encoder)
            vce([&] {
                g_.mask(mmVCE_VCPU_CNTL, 0x200001, 0);
                g_.mask(mmVCE_SOFT_RESET, 0, 1);
                g_.wr(mmVCE_STATUS, 0);
            });
        if (encoder && (stuck_ || !started_)) { // it may have stopped in the middle of a picture
            g_.mask(mmSRBM_SOFT_RESET, 0, SOFT_RESET_VCE0), (void)g_.rd(mmSRBM_SOFT_RESET), sleep_us(50);
            g_.mask(mmSRBM_SOFT_RESET, SOFT_RESET_VCE0, 0), (void)g_.rd(mmSRBM_SOFT_RESET), sleep_us(50);
        }
        if (started_) clocks(false);
        started_ = false;
    }

    void report() const { // for a block that does not answer
        printf("  UVD: status 0x%x, processor 0x%x, reset 0x%x, decode ring 0x%x of 0x%x, encode ring 0x%x of 0x%x\n", g_.rd(mmUVD_STATUS), g_.rd(mmUVD_VCPU_CNTL),
               g_.rd(mmUVD_SOFT_RESET), g_.rd(mmUVD_RBC_RB_RPTR), g_.rd(mmUVD_RBC_RB_WPTR), g_.rd(mmUVD_RB_BASE_LO + 3), g_.rd(mmUVD_RB_BASE_LO + 4));
        uint32_t v[5] = {};
        vce([&] { v[0] = g_.rd(mmVCE_STATUS), v[1] = g_.rd(mmVCE_VCPU_CNTL), v[2] = g_.rd(mmVCE_SOFT_RESET), v[3] = g_.rd(mmVCE_RB_BASE_LO + 3), v[4] = g_.rd(mmVCE_RB_BASE_LO + 4); });
        printf("  VCE: status 0x%x, processor 0x%x, reset 0x%x, ring 0x%x of 0x%x\n", v[0], v[1], v[2], v[3], v[4]);
        // TEMPORARY: its gates, its clock's divider (CG_ECLK_CNTL, STATUS; and UVD's), faults of the memory's page tables
        uint32_t c[8] = {}, k = 0;
        vce([&] { for (const uint32_t at : {mmVCE_CLOCK_GATING_A, mmVCE_CLOCK_GATING_B, mmVCE_UENC_CLOCK_GATING, mmVCE_UENC_REG_CLOCK_GATING, mmVCE_UENC_CLOCK_GATING_2, mmVCE_UENC_DMA_DCLK_CTRL, mmVCE_RB_ARB_CTRL, mmVCE_LMI_STATUS}) c[k++] = g_.rd(at); });
        uint32_t trap[2] = {};
        vce([&] { trap[0] = g_.rd(mmVCE_SYS_INT_EN), trap[1] = g_.rd(mmVCE_SYS_INT_EN + 1); });
        printf("  VCE: interrupts 0x%x, 0x%x\n", trap[0], trap[1]);
        printf("  VCE: gates 0x%x 0x%x 0x%x 0x%x 0x%x 0x%x, arbiter 0x%x, memory 0x%x\n", c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
        printf("  eclk 0x%x 0x%x, dclk 0x%x 0x%x, vclk 0x%x 0x%x; faults 0x%x 0x%x at 0x%x 0x%x, client 0x%x 0x%x\n", smc_rd(g_, 0xc05000ac), smc_rd(g_, 0xc05000b0), smc_rd(g_, 0xc050009c), smc_rd(g_, 0xc05000a0),
               smc_rd(g_, 0xc05000a4), smc_rd(g_, 0xc05000a8), g_.rd(0x536), g_.rd(0x537), g_.rd(0x53e), g_.rd(0x53f), g_.rd(0x538), g_.rd(0x539)), fflush(stdout);
    }

    Gpu g_;
    Engine engines_[3];
    bool started_ = false, stuck_ = false;
};

} // namespace

std::unique_ptr<VideoBlock> gfx8_video(const Bus &bus, const char *fwDir) {
    static Bus own; // Gpu keeps a reference
    own = bus;
    auto block = std::make_unique<PolarisVideo>(own);
    if (!block->start(fwDir)) return nullptr;
    return block;
}
