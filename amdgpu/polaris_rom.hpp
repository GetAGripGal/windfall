// SPDX-License-Identifier: MIT
#pragma once
// A Polaris card's VBIOS, read from its own ROM chip through the SMC's registers, as Linux does when no firmware has a
// copy (vi_read_bios_from_rom and vi_read_disabled_bios in amdgpu's vi.c, v6.18; offsets from smu_7_1_3_d.h and
// bif_5_0_d.h). It works before ASIC_Init. rd and wr take dword offsets.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace windfall {

template <class Read, class Write> std::vector<uint8_t> polaris_rom(Read rd, Write wr) {
    constexpr uint32_t kIndex = 0x1ac, kData = 0x1ad;                   // mmSMC_IND_INDEX_11, mmSMC_IND_DATA_11
    constexpr uint32_t kBusCntl = 0x1508, kRomDisabled = 0x2;           // mmBUS_CNTL, BIOS_ROM_DIS
    constexpr uint32_t kRomCntl = 0xc0600000, kSckOverwrite = 0x2;      // ixROM_CNTL
    constexpr uint32_t kRomIndex = 0xc0600010, kRomData = 0xc0600014;   // ixROM_INDEX, ixROM_DATA: counts on by itself
    const uint32_t bus = rd(kBusCntl);
    wr(kIndex, kRomCntl);
    const uint32_t rom = rd(kData);
    wr(kBusCntl, bus & ~kRomDisabled);
    wr(kIndex, kRomCntl);
    wr(kData, rom | kSckOverwrite);
    wr(kIndex, kRomIndex);
    wr(kData, 0);
    wr(kIndex, kRomData);
    std::vector<uint8_t> out;
    size_t bytes = 512; // until the header says how long the image is
    while (out.size() < bytes) {
        const uint32_t v = rd(kData);
        for (unsigned i = 0; i < 32; i += 8) out.push_back(uint8_t(v >> i));
        if (out.size() == 4) {
            if (out[0] != 0x55 || out[1] != 0xaa || !out[2]) break;
            bytes = size_t(out[2]) * 512;
        }
    }
    wr(kBusCntl, bus);
    wr(kIndex, kRomCntl);
    wr(kData, rom);
    uint8_t sum = 0;
    for (const uint8_t b : out) sum = uint8_t(sum + b);
    if (out.size() != bytes || sum) out.clear(); // not a ROM image, or not read right
    return out;
}

} // namespace windfall
