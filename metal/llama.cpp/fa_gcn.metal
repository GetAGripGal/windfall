// SPDX-License-Identifier: MIT
// ggml's flash attention with F16 keys and values for GCN's 64-lane waves, in place of the simdgroup_matrix kernel Apple's
// GPUs want: one head's 32 queries, 64 keys at a time, for 128 threads. Neither bias, softcap, sinks nor a padded cache.
// As in mul_mm_gcn.metal, tiles of both factors go to threadgroup memory as 32-bit floats and each thread keeps its own
// sums: thread t has the 4 queries from 4*(t/16) on, of the 4 keys (or DK/16 columns) that t%16 picks.
#include "common.h"

#ifdef GGML_METAL_MUL_MM_GCN

constant bool FC_fa_gcn_has_mask [[function_constant(FC_FLASH_ATTN_EXT + 0)]];
static_assert(OP_FLASH_ATTN_EXT_NCPSG == 64, "the pass over the mask's blocks counts in 64 keys");

// Written out where it matters: Metal's compiler leaves such loops rolled whatever the pragma says
#define FA_4(X) X(0) X(1) X(2) X(3)
#define FA_16(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15)

// The sum or maximum over the 16 threads that share queries
static inline float4 gcn_sum16(float4 x) {
    x = quad_sum(x);
    x += simd_shuffle_xor(x, ushort(4));
    return x + simd_shuffle_xor(x, ushort(8));
}
static inline float4 gcn_max16(float4 x) {
    x = quad_max(x);
    x = max(x, simd_shuffle_xor(x, ushort(4)));
    return max(x, simd_shuffle_xor(x, ushort(8)));
}

template<short DK> // head size of keys and values, 64 or 128
kernel void kernel_flash_attn_ext_gcn(
        constant ggml_metal_kargs_flash_attn_ext & args,
        device const char * q,
        device const char * k,
        device const char * v,
        device const char * mask,
        device const char * sinks,
        device const char * pad,
        device const char * blk,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]]) {
    constexpr short DC = DK/64; // float4s of a row of values per thread
    // first queries (16 values of 32) and keys (16 of 64), later the probabilities (64 keys of 32) and values (16 keys)
    threadgroup float tg[64*32 + 16*DK];
    threadgroup float * sq = tg, * sk = tg + 16*32, * sp = tg, * sv = tg + 64*32;

    const int t = tiitg, t16 = t%16, tq = t/16*4, tk = t16*4;
    const int iq1 = tgpig.x*32, iq2 = tgpig.y, iq3 = tgpig.z;

    q += iq2*args.nb02 + iq3*args.nb03;
    const uint64_t ikv2 = iq2/(args.ne02/args.ne_12_2), ikv3 = iq3/(args.ne03/args.ne_12_3);
    k += ikv2*args.nb12 + ikv3*args.nb13;
    v += ikv2*args.nb22 + ikv3*args.nb23;
    mask += (iq2%args.ne32)*args.nb32 + (iq3%args.ne33)*args.nb33;
    blk += (((iq3%args.ne33)*args.ne32 + (iq2%args.ne32))*((args.ne01 + 31)/32) + iq1/32)*((args.ne11 + 63)/64);

    // what this thread copies: 4 values of a query, 8 of a key, DK/8 of a row of values
    const int lq = t%32, pq = t/32*4, lk = t%64, pk = t/64*8, lv = t16, pv = t/16*(DK/8);
    device const float4 * qt = (device const float4 *) (q + min(iq1 + lq, args.ne01 - 1)*args.nb01 + pq*4);

    float4 o[4*DC]; // sums of values, up to the factor 1/S; o[c]: this thread's 4 queries of column c
#define FA_COLS(X) FA_4(X) if (DC > 1) { X(4) X(5) X(6) X(7) }
#define FA_O0(c) o[c] = 0.0f;
    FA_COLS(FA_O0)
    float4 S = 0.0f, M = -FLT_MAX/2;

    for (int ic = 0; ic < args.ne11; ic += 64) {
        const char blk_cur = FC_fa_gcn_has_mask ? blk[ic/64] : char(2); // 0: all masked, 2: nothing masked
        if (blk_cur == 0) {
            continue;
        }

        // s = Q*K^T; s[i]: this thread's 4 queries for key tk + i
        float4 s[4];
#define FA_S0(i) s[i] = 0.0f;
        FA_4(FA_S0)
        device const half4 * kt = (device const half4 *) (k + (ic + lk)*args.nb11 + pk*2);
        // each step's values are fetched while the step before is worked out
        float4 qn = qt[0], k0 = float4(kt[0]), k1 = float4(kt[1]);
        for (int i = 0; i < DK; i += 16) {
            threadgroup_barrier(mem_flags::mem_threadgroup);
#define FA_PUTQ(n) sq[(pq + n)*32 + lq] = qn[n];
#define FA_PUTK(n) sk[(pk + n)*64 + lk] = k0[n]; sk[(pk + 4 + n)*64 + lk] = k1[n];
            FA_4(FA_PUTQ)
            FA_4(FA_PUTK)
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (i + 16 < DK) {
                qn = qt[i/4 + 4];
                k0 = float4(kt[i/4 + 4]);
                k1 = float4(kt[i/4 + 5]);
            }
#define FA_QK(n) { \
                const float4 a = *(threadgroup const float4 *) (sq + (n)*32 + tq), b = *(threadgroup const float4 *) (sk + (n)*64 + tk); \
                s[0] += a*b.x; s[1] += a*b.y; s[2] += a*b.z; s[3] += a*b.w; }
            FA_16(FA_QK)
        }

#define FA_SCALE(i) s[i] *= args.scale;
        FA_4(FA_SCALE)
        if (blk_cur != 2) {
#define FA_MASK(n) { \
                const half4 m = *(device const packed_half4 *) (mask + min(iq1 + tq + n, args.ne01 - 1)*args.nb31 + (ic + tk)*2); \
                s[0][n] += m.x; s[1][n] += m.y; s[2][n] += m.z; s[3][n] += m.w; }
            FA_4(FA_MASK)
        }

        // softmax so far: each new maximum scales what is there down
        const float4 m = max(M, gcn_max16(max(max(s[0], s[1]), max(s[2], s[3])))), ms = exp(M - m);
        M = m;
#define FA_EXP(i) s[i] = exp(s[i] - m);
        FA_4(FA_EXP)
        S = S*ms + gcn_sum16(s[0] + s[1] + s[2] + s[3]);
#define FA_RESCALE(c) o[c] *= ms;
        FA_COLS(FA_RESCALE)

        // o += s*V
        device const half4 * vt = (device const half4 *) (v + (ic + lv)*args.nb21 + pv*2);
        const uint64_t vs = 16*args.nb21/8;
        float4 vn[2*DC];
#define FA_FETCHV(n) if (n < 2*DC) vn[n] = float4(vt[n]);
        FA_4(FA_FETCHV)
        threadgroup_barrier(mem_flags::mem_threadgroup);
#define FA_PUTP(i) *(threadgroup float4 *) (sp + (tk + i)*32 + tq) = s[i];
        FA_4(FA_PUTP)
        for (int i = 0; i < 64; i += 16) {
#define FA_PUTV(n) if (n < 2*DC) *(threadgroup float4 *) (sv + lv*DK + pv + 4*n) = vn[n];
            FA_4(FA_PUTV)
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (i + 16 < 64) {
                vt += vs;
                FA_4(FA_FETCHV)
            }
#define FA_PV4(c, val) o[c] += p*val.x; o[c + 1] += p*val.y; o[c + 2] += p*val.z; o[c + 3] += p*val.w;
#define FA_PV(n) { \
                const float4 p = *(threadgroup const float4 *) (sp + (i + n)*32 + tq); \
                threadgroup const float4 * r = (threadgroup const float4 *) (sv + (n)*DK + t16*4*DC); \
                const float4 x = r[0]; \
                FA_PV4(0, x) \
                if (DC > 1) { const float4 y = r[1]; FA_PV4(4, y) } }
            FA_16(FA_PV)
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }
    }

    S = select(1.0f/S, float4(0.0f), S == 0.0f);
    device float * d = (device float *) dst + ((uint64_t) iq3*args.ne2*args.ne1 + iq2)*DK + t16*4*DC;
#define FA_STORE1(c, n) d[(uint64_t) (iq1 + tq + n)*args.ne1*DK + c] = o[c][n]*S[n];
#define FA_STORE(n) if (iq1 + tq + n < args.ne01) { \
        FA_STORE1(0, n) FA_STORE1(1, n) FA_STORE1(2, n) FA_STORE1(3, n) \
        if (DC > 1) { FA_STORE1(4, n) FA_STORE1(5, n) FA_STORE1(6, n) FA_STORE1(7, n) } }
    FA_4(FA_STORE)
}

typedef decltype(kernel_flash_attn_ext_gcn<64>) flash_attn_ext_gcn_t;
template [[host_name("kernel_flash_attn_ext_gcn_f16_dk64_dv64")]]   kernel flash_attn_ext_gcn_t kernel_flash_attn_ext_gcn<64>;
template [[host_name("kernel_flash_attn_ext_gcn_f16_dk128_dv128")]] kernel flash_attn_ext_gcn_t kernel_flash_attn_ext_gcn<128>;

#endif // GGML_METAL_MUL_MM_GCN
