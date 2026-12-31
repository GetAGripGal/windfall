/* WINDFALL_COUNTERS=KERNEL:N,N,...: what the cores of an RDNA4 card do while the kernels run whose names contain KERNEL
 * (none: all of them). Needs WINDFALL_PROFILE=gpu, which runs one dispatch at a time. Up to 8 of the SQ_PERF_SEL_* and
 * SQC_PERF_SEL_* numbers of Linux's soc24_enum.h per run. The sums of kCountWgps of the card's core pairs are printed at the
 * exit. The packets are those of RADV's VK_KHR_performance_query (radv_perfcounter.c, ac_perfcounter_gfx12.c). */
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
        uint64_t runs, sum[kCounters];
    } sums[64];
    int sumCount;
} gCount = {-1};
static void count_print(void) {
    for (int i = 0; i < gCount.sumCount; ++i) {
        fprintf(stderr, "[WindfallMetal] COUNTERS %6llu x", (unsigned long long)gCount.sums[i].runs);
        for (uint32_t k = 0; k < gCount.n; ++k)
            fprintf(stderr, " 0x%x=%llu", gCount.select[k], (unsigned long long)gCount.sums[i].sum[k]);
        fprintf(stderr, "  %s\n", gCount.sums[i].name);
    }
}
static int count_mode(void) {
    if (gCount.on < 0) {
        const char *e = getenv("WINDFALL_COUNTERS"), *at = e ? strrchr(e, ':') : NULL;
        gCount.on = at && ts_mode() && gPol.gfx12;
        if (gCount.on) {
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
    ib_emit(pm4_type3(PM4_SET_UCONFIG_REG, 1) | 1u << 2); /* RESET_FILTER_CAM: write it even if the CP thinks it's the same */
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
static void count_start(void) { /* the dispatches before have finished */
    count_event(7u | 4u << 8); /* CS_PARTIAL_FLUSH */
    count_reg(0x30800, COUNT_ALL);
    count_reg(0x36020, 0);    /* CP_PERFMON_CNTL: off, all 0 */
    count_reg(0x36780, 0x7f); /* SQ_PERFCOUNTER_CTRL: every kind of shader */
    count_reg(0x36760, 0x7f);
    for (uint32_t k = 0; k < gCount.n; ++k) count_reg(0x36700 + 8 * k, gCount.select[k]); /* counter k is select 2k */
    count_reg(0x36020, 1);
    count_event(0x17); /* PERFCOUNTER_START */
    ib_sh_regs(0x2e0b, &(uint32_t){1}, 1); /* COMPUTE_PERFCOUNT_ENABLE */
}
static void count_stop(void) {
    count_event(7u | 4u << 8);
    count_event(0x1b); /* PERFCOUNTER_SAMPLE */
    count_event(7u | 4u << 8);
    count_event(0x18); /* PERFCOUNTER_STOP */
    ib_sh_regs(0x2e0b, &(uint32_t){0}, 1);
    count_reg(0x36020, 2 | 1u << 10); /* stop, and keep a sample */
    uint64_t mc = vram_mc(count_at() + (uint64_t)gCount.used * kCountBytes);
    for (uint32_t w = 0; w < kCountWgps; ++w) {
        count_reg(0x30800, (w / 2) << 16 | (w % 2) << 2); /* the engine, its first array, the core pair */
        for (uint32_t k = 0; k < kCounters; ++k, mc += 4) {
            const uint32_t reg = (0x34700 + 8 * k) >> 2;
            if (k >= gCount.n) continue;
            const uint32_t p[] = {pm4_type3(PM4_COPY_DATA, 4), 4u | 2u << 8 | 1u << 20, reg, 0, (uint32_t)mc, (uint32_t)(mc >> 32)};
            for (int i = 0; i < 6; ++i) ib_emit(p[i]);
        }
    }
    count_reg(0x30800, COUNT_ALL);
    count_reg(0x36020, 0);
    gCount.of[gCount.used++] = gTs.n - 1; /* after its time stamp */
}
static void count_done(void) { /* before the names of the batch's dispatches go */
    if (!count_mode() || !gCount.used) return;
    static uint32_t got[kCountMax][kCountWgps][kCounters];
    vram_read_any(got, count_at(), gCount.used * kCountBytes);
    for (uint32_t i = 0; i < gCount.used; ++i) {
        const char *name = gTs.name[gCount.of[i]];
        int s = 0;
        while (s < gCount.sumCount && strcmp(gCount.sums[s].name, name)) ++s;
        if (s == 64) continue;
        if (s == gCount.sumCount) gCount.sums[gCount.sumCount++].name = strdup(name);
        gCount.sums[s].runs++;
        for (uint32_t w = 0; w < kCountWgps; ++w)
            for (uint32_t k = 0; k < gCount.n; ++k) gCount.sums[s].sum[k] += got[i][w][k];
    }
    gCount.used = 0;
}
#endif
