/* WINDFALL_COUNTERS=KERNEL:N,N,...: what the cores of an RDNA4 card do while the kernels run whose names contain KERNEL
 * (none: all of them). Needs WINDFALL_PROFILE=gpu, which runs one dispatch at a time. Up to 8 of the SQ_PERF_SEL_* and
 * SQC_PERF_SEL_* numbers of Linux's soc24_enum.h per run. The sums of kCountWgps of the card's core pairs are printed at the
 * exit; WINDFALL_COUNTERS_EACH=1 prints each core pair's too, WINDFALL_COUNTERS_EACH=regs only reads what kCountRegs hold, and
 * WINDFALL_COUNTERS_EACH=both writes each select to both of its registers. On a Navi 48 cycles, waves, threads and the caches'
 * counters work, and those of instructions stay 0. The packets are those of RADV's VK_KHR_performance_query
 * (radv_perfcounter.c, ac_perfcounter_gfx12.c).
 * On Polaris the numbers are those of gfx_8_0_enum.h, and each of the four shader engines counts for all its cores. */
#ifndef WF_COUNTERS_AMD_H
#define WF_COUNTERS_AMD_H
enum {
    kCounters = 8,
    kCountWgps = 8, /* the first two of each shader engine */
    kCountMax = 64, /* dispatches per submission */
    kCountBytes = kCounters * kCountWgps * 4,
    kCountDwords = 640,
    PM4_COPY_DATA = 0x40,
    PM4_SET_UCONFIG_REG = 0x79,
    COUNT_ALL = 0xe0000000u, /* GRBM_GFX_INDEX: write to every engine, array and instance */
};
static struct {
    int on;
    char kernel[96];
    uint32_t select[kCounters], n;
    uint32_t used, of[kCountMax]; /* the dispatches of this batch with counters */
    struct {
        const char *name;
        uint64_t runs, sum[kCounters], wgp[kCountWgps][kCounters];
    } sums[64];
    int sumCount;
    int each, regs, both;
} gCount = {-1};
/* whose waves are counted (FORCE_EN and a bit for each VMID), and which events the counters see */
static const uint32_t kCountRegs[] = {0x36788, 0x36768, 0x31120}; /* SQ_PERFCOUNTER_CTRL2, SQG_PERFCOUNTER_CTRL2, SPI_SQG_EVENT_CTL */
static void count_print(void) {
    if (gCount.regs) return;
    for (int i = 0; i < gCount.sumCount; ++i) {
        fprintf(stderr, "[WindfallMetal] COUNTERS %6llu x", (unsigned long long)gCount.sums[i].runs);
        for (uint32_t k = 0; k < gCount.n; ++k)
            fprintf(stderr, " 0x%x=%llu", gCount.select[k], (unsigned long long)gCount.sums[i].sum[k]);
        fprintf(stderr, "  %s\n", gCount.sums[i].name);
        for (uint32_t w = 0; gCount.each && w < kCountWgps; ++w) {
            fprintf(stderr, "[WindfallMetal] COUNTERS   engine %u core pair %u:", w / 2, w % 2);
            for (uint32_t k = 0; k < gCount.n; ++k) fprintf(stderr, " 0x%x=%llu", gCount.select[k], (unsigned long long)gCount.sums[i].wgp[w][k]);
            fputc('\n', stderr);
        }
    }
}
static int count_mode(void) {
    if (gCount.on < 0) {
        const char *e = getenv("WINDFALL_COUNTERS"), *at = e ? strrchr(e, ':') : NULL;
        gCount.on = at && ts_mode() && (gPol.gfx12 || !gPol.gfx10);
        if (gCount.on) {
            const char *how = getenv("WINDFALL_COUNTERS_EACH");
            gCount.each = how != NULL, gCount.regs = how && gPol.gfx12 && !strcmp(how, "regs"), gCount.both = how && !strcmp(how, "both");
            snprintf(gCount.kernel, sizeof gCount.kernel, "%.*s", (int)(at - e), e);
            for (char *next; gCount.n < kCounters && at && *at; at = *next ? next : NULL) {
                gCount.select[gCount.n++] = (uint32_t)strtoul(at + 1, &next, 0) & 0x1ff;
            }
            atexit(count_print);
        }
    }
    return gCount.on;
}
static uint64_t count_at(void) { return gSlotArena[gSlot] + kArenaBytes - kTsMax * 8u - kCountMax * kCountBytes; }
static void count_reg(uint32_t reg, uint32_t value) {
    /* RESET_FILTER_CAM: write it even if the CP thinks it's the same */
    ib_emit(pm4_type3(PM4_SET_UCONFIG_REG, 1) | (gPol.gfx12 ? 1u << 2 : 0));
    ib_emit((reg - 0x30000) >> 2);
    ib_emit(value);
}
static void count_event(uint32_t event) {
    ib_emit(pm4_type3(PM4_EVENT_WRITE, 0));
    ib_emit(event);
}
static int count_this(void) {
    return count_mode() && gCount.used < kCountMax && gTs.n + 1 < kTsMax && gTsNext && strstr(gTsNext, gCount.kernel);
}
static void count_copy(uint32_t from, uint32_t reg, uint64_t mc) {
    const uint32_t p[] = {pm4_type3(PM4_COPY_DATA, 4), from | (gPol.gfx12 ? 2u : 5u) << 8 | 1u << 20, reg >> 2, 0, (uint32_t)mc, (uint32_t)(mc >> 32)};
    for (int i = 0; i < 6; ++i) ib_emit(p[i]);
}
static void count_start8(void) {
    count_reg(0x30800, COUNT_ALL);
    count_reg(0x372fc, 1);    /* RLC_PERFMON_CLK_CNTL: the counters' clock stays on */
    count_reg(0x36020, 0);    /* CP_PERFMON_CNTL: off, all 0 */
    count_reg(0x36780, 0x7f); /* SQ_PERFCOUNTER_CTRL: every kind of shader */
    count_reg(0x36784, ~0u);  /* SQ_PERFCOUNTER_MASK: every core */
    for (uint32_t k = 0; k < gCount.n; ++k) count_reg(0x36700 + 4 * k, gCount.select[k] | 0xfu << 12 | 0xfu << 16 | 0xfu << 24); /* all banks, clients, SIMDs */
    count_reg(0x36020, 1);
    count_event(0x17); /* PERFCOUNTER_START */
    ib_sh_regs(0x2e0b, &(uint32_t){1}, 1); /* COMPUTE_PERFCOUNT_ENABLE */
}
static void count_stop8(void) { /* the low half of each engine's counters, then the upper one */
    count_reg(0x36020, 2 | 1u << 10);
    uint64_t mc = vram_mc(count_at() + (uint64_t)gCount.used * kCountBytes);
    for (uint32_t half = 0; half < 2; ++half) {
        for (uint32_t e = 0; e < 4; ++e) {
            count_reg(0x30800, e << 16 | 1u << 29 | 1u << 30); /* the engine, all its arrays and cores */
            for (uint32_t k = 0; k < kCounters; ++k, mc += 4)
                if (k < gCount.n) count_copy(4, 0x34700 + 8 * k + 4 * half, mc);
        }
    }
    count_reg(0x30800, COUNT_ALL);
    count_reg(0x36020, 0);
    count_reg(0x372fc, 0);
}
static void count_start(void) { /* the dispatches before have finished */
    count_event(7u | 4u << 8); /* CS_PARTIAL_FLUSH */
    if (!gPol.gfx12) {
        count_start8();
        return;
    }
    if (gCount.regs) {
        for (uint32_t i = 0; i < 3; ++i) count_copy(0, kCountRegs[i], vram_mc(count_at() + (uint64_t)gCount.used * kCountBytes) + 4 * i);
        return;
    }
    count_reg(0x30800, COUNT_ALL);
    count_reg(kCountRegs[0], 0x1ffff);
    count_reg(kCountRegs[1], 0x1ffff);
    count_reg(kCountRegs[2], 3);
    count_reg(0x36020, 0);    /* CP_PERFMON_CNTL: off, all 0 */
    count_reg(0x36780, 0x7f); /* SQ_PERFCOUNTER_CTRL: every kind of shader */
    count_reg(0x36760, 0x7f);
    for (uint32_t k = 0; k < gCount.n; ++k) { /* counter k is select 2k */
        count_reg(0x36700 + 8 * k, gCount.select[k]);
        if (gCount.both) count_reg(0x36704 + 8 * k, gCount.select[k]);
    }
    count_reg(0x36020, 1);
    count_event(0x17); /* PERFCOUNTER_START */
    ib_sh_regs(0x2e0b, &(uint32_t){1}, 1); /* COMPUTE_PERFCOUNT_ENABLE */
}
static void count_stop(void) {
    if (gCount.regs) {
        gCount.of[gCount.used++] = gTs.n - 1;
        return;
    }
    count_event(7u | 4u << 8);
    count_event(0x1b); /* PERFCOUNTER_SAMPLE */
    count_event(7u | 4u << 8);
    count_event(0x18); /* PERFCOUNTER_STOP */
    ib_sh_regs(0x2e0b, &(uint32_t){0}, 1);
    if (!gPol.gfx12) {
        count_stop8();
        gCount.of[gCount.used++] = gTs.n - 1;
        return;
    }
    count_reg(0x36020, 2 | 1u << 10); /* stop, and keep a sample */
    uint64_t mc = vram_mc(count_at() + (uint64_t)gCount.used * kCountBytes);
    for (uint32_t w = 0; w < kCountWgps; ++w) {
        count_reg(0x30800, (w / 2) << 16 | (w % 2) << 2); /* the engine, its first array, the core pair */
        for (uint32_t k = 0; k < kCounters; ++k, mc += 4) {
            if (k < gCount.n) count_copy(4, 0x34700 + 8 * k, mc);
        }
    }
    count_reg(0x30800, COUNT_ALL);
    count_reg(0x36020, 0);
    count_reg(kCountRegs[0], 0x1fffe); /* as a Navi 48 has them */
    count_reg(kCountRegs[1], 0x1fffe);
    count_reg(kCountRegs[2], 0);
    gCount.of[gCount.used++] = gTs.n - 1; /* after its time stamp */
}
static void count_done(void) { /* before the names of the batch's dispatches go */
    if (!count_mode() || !gCount.used) return;
    static uint32_t got[kCountMax][kCountWgps][kCounters];
    vram_read_any(got, count_at(), gCount.used * kCountBytes);
    for (uint32_t i = 0; i < gCount.used; ++i) {
        const char *name = gTs.name[gCount.of[i]];
        if (gCount.regs) {
            for (uint32_t k = 0; k < 3; ++k) fprintf(stderr, "[WindfallMetal] COUNTERS register 0x%x holds 0x%x\n", kCountRegs[k], got[i][0][k]);
            continue;
        }
        int s = 0;
        while (s < gCount.sumCount && strcmp(gCount.sums[s].name, name)) ++s;
        if (s == 64) continue;
        if (s == gCount.sumCount) gCount.sums[gCount.sumCount++].name = strdup(name);
        gCount.sums[s].runs++;
        if (!gPol.gfx12) {
            for (uint32_t e = 0; e < 4; ++e)
                for (uint32_t k = 0; k < gCount.n; ++k) gCount.sums[s].sum[k] += got[i][e][k] | (uint64_t)got[i][4 + e][k] << 32;
            continue;
        }
        for (uint32_t w = 0; w < kCountWgps; ++w)
            for (uint32_t k = 0; k < gCount.n; ++k) gCount.sums[s].sum[k] += got[i][w][k], gCount.sums[s].wgp[w][k] += got[i][w][k];
    }
    gCount.used = 0;
}
#endif
