// SPDX-License-Identifier: MIT
// ggml's matrix multiplication and flash attention for the matrix instruction (WMMA) of AMD's RDNA3 cards, through Windfall's
// own function windfall_matmul16. Weights and activations are rounded to 16-bit floats, the sums are 32-bit.
#include "common.h"
#include "dequantize.h"

#ifdef GGML_METAL_MUL_MM_WMMA

// sum + a * b for one 16 x 16 piece of a product, which the 64 threads of a wave (thread t % 64) work out together:
// - a: 16 threads hold a row of 16 values each, b: 16 threads hold a column of 16 values each.
// - pick: which 16 threads those are, a's group of 16 (0 to 3) + 4 * b's group. A constant.
// - sum: thread t has rows t / 16, t / 16 + 4, t / 16 + 8 and t / 16 + 12 of column t % 16.
// All 64 threads have to call it. Windfall knows the function by its name and puts the instruction in place of the body,
// which only keeps Metal's compiler from leaving out an input.
__attribute__((noinline))
float4 windfall_matmul16(float4 sum, half4 a0, half4 a1, half4 a2, half4 a3, half4 b0, half4 b1, half4 b2, half4 b3, uint pick) {
    return sum + simd_sum(float4(a0*b0 + a1*b1 + a2*b2 + a3*b3)*pick);
}

// The 64 threads take 64 rows of src0 and 64 of src1, one of each per thread, 16 values at a time.
// Written out, because Metal's compiler leaves such loops rolled and pick has to be a constant.
#define WMMA_ROWS(X, ib) X(0, ib) X(1, ib) X(2, ib) X(3, ib)
#define WMMA_ALL(X) WMMA_ROWS(X, 0) WMMA_ROWS(X, 1) WMMA_ROWS(X, 2) WMMA_ROWS(X, 3)
#define WMMA_ZERO(ia, ib) sum[ib][ia] = 0.0f;
#define WMMA_MADD(ia, ib) sum[ib][ia] = windfall_matmul16(sum[ib][ia], a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], ia + 4 * ib);

// This thread's 16 values of a row of src1 from k on
static inline void wmma_fetch(device const packed_float4 * y, thread half4 * b) {
    b[0] = half4(float4(y[0]));
    b[1] = half4(float4(y[1]));
    b[2] = half4(float4(y[2]));
    b[3] = half4(float4(y[3]));
}

template<typename block_q, short nl, void (*dequantize_func)(device const block_q *, short, thread half4x4 &)>
kernel void kernel_mul_mm_wmma(
        constant ggml_metal_kargs_mul_mm & args,
        device const char * src0,
        device const char * src1,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]]) {
    const int t  = tiitg;
    const int im = tgpig.z, r0 = tgpig.y*64, r1 = tgpig.x*64;
    const int i12 = im%args.ne12, i13 = im/args.ne12;

    device const block_q * x = (device const block_q *) (src0
        + args.nb01*min(r0 + t, args.ne0 - 1) + args.nb02*(i12/args.r2) + args.nb03*(i13/args.r3));
    device const packed_float4 * y = (device const packed_float4 *) (src1
        + args.nb11*min(r1 + t, args.ne1 - 1) + args.nb12*i12 + args.nb13*i13);

    float4 sum[4][4];
    WMMA_ALL(WMMA_ZERO)

    // each step's values are fetched while the step before is worked out
    half4x4 a, an;
    half4 b[4], bn[4];
    dequantize_func(x, 0, an);
    wmma_fetch(y, bn);
    for (int k = 16; ; k += 16) {
        a = an;
        b[0] = bn[0], b[1] = bn[1], b[2] = bn[2], b[3] = bn[3];
        const bool more = k < args.ne00;
        if (more) {
            dequantize_func(x + k/(16*nl), short(k/16%nl), an);
            wmma_fetch(y + k/4, bn);
        }
        WMMA_ALL(WMMA_MADD)
        if (!more) {
            break;
        }
    }

    device float * d = (device float *) dst + (ulong) im*args.ne1*args.ne0 + (ulong) (r1 + t%16)*args.ne0 + r0 + t/16;
    if (r0 + 64 <= args.ne0 && r1 + 64 <= args.ne1) {
#define WMMA_STORE(ia, ib) { device float * e = d + (ulong) 16*ib*args.ne0 + 16*ia; \
        e[0] = sum[ib][ia].x; e[4] = sum[ib][ia].y; e[8] = sum[ib][ia].z; e[12] = sum[ib][ia].w; }
        WMMA_ALL(WMMA_STORE)
    } else { // the matrix's edge
#define WMMA_STORE1(ia, ib, n) if (r0 + t/16 + 16*ia + 4*n < args.ne0) d[(ulong) 16*ib*args.ne0 + 16*ia + 4*n] = sum[ib][ia][n];
#define WMMA_STOREE(ia, ib) if (r1 + t%16 + 16*ib < args.ne1) { \
        WMMA_STORE1(ia, ib, 0) WMMA_STORE1(ia, ib, 1) WMMA_STORE1(ia, ib, 2) WMMA_STORE1(ia, ib, 3) }
        WMMA_ALL(WMMA_STOREE)
    }
}

// Flash attention with F16 keys and values: one head's 32 queries, 64 keys at a time, for one 64-thread wave. Neither bias,
// softcap, sinks nor a padded cache. Results s and o are laid out as windfall_matmul16's sums: thread t has queries
// 16*ia + t/16 + 4*n of column t%16.
constant bool FC_fa_wmma_has_mask [[function_constant(FC_FLASH_ATTN_EXT + 0)]];
static_assert(OP_FLASH_ATTN_EXT_NCPSG == 64, "the pass over the mask's blocks counts in 64 keys");

// The sum or maximum over the 16 threads that share queries
static inline float4 wmma_sum16(float4 x) {
    x = quad_sum(x);
    x += simd_shuffle_xor(x, ushort(4));
    return x + simd_shuffle_xor(x, ushort(8));
}
static inline float4 wmma_max16(float4 x) {
    x = quad_max(x);
    x = max(x, simd_shuffle_xor(x, ushort(4)));
    return max(x, simd_shuffle_xor(x, ushort(8)));
}

template<short DK> // head size of keys and values, up to 128
kernel void kernel_flash_attn_ext_wmma(
        constant ggml_metal_kargs_flash_attn_ext & args,
        device const char * q,
        device const char * k,
        device const char * v,
        device const char * mask,
        device const char * sinks,
        device const char * pad,
        device const char * blk,
        device       char * dst,
        threadgroup  half4 * shmem [[threadgroup(0)]],
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]]) {
    const int t = tiitg, t16 = t%16, iq1 = tgpig.x*32, iq2 = tgpig.y, iq3 = tgpig.z;
    threadgroup half4 * sq = shmem + (t%32)*(DK/4);          // this thread's query
    threadgroup half4 * sr = shmem + 32*(DK/4) + (t%32)*16;  // and its 64 probabilities
    threadgroup half  * sp = (threadgroup half *) (shmem + 32*(DK/4));

    q += min(iq1 + t%32, args.ne01 - 1)*args.nb01 + iq2*args.nb02 + iq3*args.nb03;
    for (short i = t/32; i < DK/4; i += 2) {
        sq[i] = half4(((device const float4 *) q)[i]);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint64_t ikv2 = iq2/(args.ne02/args.ne_12_2), ikv3 = iq3/(args.ne03/args.ne_12_3);
    k += ikv2*args.nb12 + ikv3*args.nb13 + t*args.nb11;
    v += ikv2*args.nb22 + ikv3*args.nb23;
    mask += (iq2%args.ne32)*args.nb32 + (iq3%args.ne33)*args.nb33;
    blk += (((iq3%args.ne33)*args.ne32 + (iq2%args.ne32))*((args.ne01 + 31)/32) + iq1/32)*((args.ne11 + 63)/64);

    float4 o[2][8]; // sums of values, up to the factor 1/S
#define FA_O0(ia, c) o[ia][c] = 0.0f;
#define FA_COLS(X) WMMA_HALF_C(X, 0) WMMA_HALF_C(X, 1) WMMA_HALF_C(X, 2) WMMA_HALF_C(X, 3) \
    if (DK > 64) { WMMA_HALF_C(X, 4) WMMA_HALF_C(X, 5) WMMA_HALF_C(X, 6) WMMA_HALF_C(X, 7) }
#define WMMA_HALF_C(X, c) X(0, c) X(1, c)
#define FA_KEYS(X) X(0, 0) X(0, 1) X(0, 2) X(0, 3) X(1, 0) X(1, 1) X(1, 2) X(1, 3)
    FA_COLS(FA_O0)
    float4 S[2] = { 0.0f, 0.0f }, M[2] = { -FLT_MAX/2, -FLT_MAX/2 };

    for (int ic = 0; ic < args.ne11; ic += 64) {
        const char blk_cur = FC_fa_wmma_has_mask ? blk[ic/64] : char(2); // 0: all masked, 2: nothing masked
        if (blk_cur == 0) {
            continue;
        }

        // s = Q*K^T
        float4 s[2][4];
#define FA_S0(ia, ib) s[ia][ib] = 0.0f;
        FA_KEYS(FA_S0)
        device const half4 * kt = (device const half4 *) (k + ic*args.nb11);
        for (short i = 0; i < DK/4; i += 4) {
            const half4 a0 = sq[i], a1 = sq[i + 1], a2 = sq[i + 2], a3 = sq[i + 3];
            const half4 b0 = kt[i], b1 = kt[i + 1], b2 = kt[i + 2], b3 = kt[i + 3];
#define FA_QK(ia, ib) s[ia][ib] = windfall_matmul16(s[ia][ib], a0, a1, a2, a3, b0, b1, b2, b3, ia + 4 * ib);
            FA_KEYS(FA_QK)
        }

#define FA_SCALE(ia, ib) s[ia][ib] *= args.scale;
        FA_KEYS(FA_SCALE)
        if (blk_cur != 2) {
#define FA_MASK1(ia, ib, n) s[ia][ib][n] += *(device const half *) (mask + min(iq1 + 16*ia + t/16 + 4*n, args.ne01 - 1)*args.nb31 + (ic + 16*ib + t16)*2);
#define FA_MASK(ia, ib) FA_MASK1(ia, ib, 0) FA_MASK1(ia, ib, 1) FA_MASK1(ia, ib, 2) FA_MASK1(ia, ib, 3)
            FA_KEYS(FA_MASK)
        }

        // softmax so far: each new maximum scales what is there down
        float4 ms[2];
#define FA_MAX(ia) { \
            const float4 m = max(M[ia], wmma_max16(max(max(s[ia][0], s[ia][1]), max(s[ia][2], s[ia][3])))); \
            ms[ia] = exp(M[ia] - m); \
            M[ia]  = m; }
        FA_MAX(0) FA_MAX(1)
#define FA_EXP(ia, ib) s[ia][ib] = exp(s[ia][ib] - M[ia]);
        FA_KEYS(FA_EXP)
#define FA_SUM(ia) S[ia] = S[ia]*ms[ia] + wmma_sum16(s[ia][0] + s[ia][1] + s[ia][2] + s[ia][3]);
        FA_SUM(0) FA_SUM(1)
#define FA_RESCALE(ia, c) o[ia][c] *= ms[ia];
        FA_COLS(FA_RESCALE)

        // the instruction wants 16 keys of a query in one thread
#define FA_P1(ia, ib, n) sp[(16*ia + t/16 + 4*n)*64 + 16*ib + t16] = half(s[ia][ib][n]);
#define FA_P(ia, ib) FA_P1(ia, ib, 0) FA_P1(ia, ib, 1) FA_P1(ia, ib, 2) FA_P1(ia, ib, 3)
        FA_KEYS(FA_P)
        threadgroup_barrier(mem_flags::mem_threadgroup);

        // o += s*V
        for (short i = 0; i < 16; i += 4) {
            const half4 a0 = sr[i], a1 = sr[i + 1], a2 = sr[i + 2], a3 = sr[i + 3];
#define FA_V1(j, col) *(device const half *) (vt + (j)*args.nb21 + 2*min(col, DK - 1))
#define FA_V4(j, col) half4(FA_V1(j, col), FA_V1(j + 1, col), FA_V1(j + 2, col), FA_V1(j + 3, col))
#define FA_PV(ia, c) o[ia][c] = windfall_matmul16(o[ia][c], a0, a1, a2, a3, b0, b1, b2, b3, ia + 4 * (c % 4));
            device const char * vt = v + (ic + 4*i)*args.nb21;
            {
                const half4 b0 = FA_V4(0, t), b1 = FA_V4(4, t), b2 = FA_V4(8, t), b3 = FA_V4(12, t);
                WMMA_HALF_C(FA_PV, 0) WMMA_HALF_C(FA_PV, 1) WMMA_HALF_C(FA_PV, 2) WMMA_HALF_C(FA_PV, 3)
            }
            if (DK > 64) {
                const half4 b0 = FA_V4(0, 64 + t), b1 = FA_V4(4, 64 + t), b2 = FA_V4(8, 64 + t), b3 = FA_V4(12, 64 + t);
                WMMA_HALF_C(FA_PV, 4) WMMA_HALF_C(FA_PV, 5) WMMA_HALF_C(FA_PV, 6) WMMA_HALF_C(FA_PV, 7)
            }
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    S[0] = select(1.0f/S[0], float4(0.0f), S[0] == 0.0f);
    S[1] = select(1.0f/S[1], float4(0.0f), S[1] == 0.0f);
    device float * d = (device float *) dst + ((ulong) iq3*args.ne2*args.ne1 + iq2)*DK + t16;
#define FA_STORE1(ia, c, n) { const int row = iq1 + 16*ia + t/16 + 4*n; if (row < args.ne01) d[(ulong) row*args.ne1*DK + 16*c] = o[ia][c][n]*S[ia][n]; }
#define FA_STORE(ia, c) if (16*c + t16 < DK) { FA_STORE1(ia, c, 0) FA_STORE1(ia, c, 1) FA_STORE1(ia, c, 2) FA_STORE1(ia, c, 3) }
    FA_COLS(FA_STORE)
}

typedef decltype(kernel_flash_attn_ext_wmma<64>) flash_attn_ext_wmma_t;
template [[host_name("kernel_flash_attn_ext_wmma_f16_dk64_dv64")]]   kernel flash_attn_ext_wmma_t kernel_flash_attn_ext_wmma<64>;
template [[host_name("kernel_flash_attn_ext_wmma_f16_dk80_dv80")]]   kernel flash_attn_ext_wmma_t kernel_flash_attn_ext_wmma<80>;
template [[host_name("kernel_flash_attn_ext_wmma_f16_dk96_dv96")]]   kernel flash_attn_ext_wmma_t kernel_flash_attn_ext_wmma<96>;
template [[host_name("kernel_flash_attn_ext_wmma_f16_dk112_dv112")]] kernel flash_attn_ext_wmma_t kernel_flash_attn_ext_wmma<112>;
template [[host_name("kernel_flash_attn_ext_wmma_f16_dk128_dv128")]] kernel flash_attn_ext_wmma_t kernel_flash_attn_ext_wmma<128>;

typedef decltype(kernel_mul_mm_wmma<block_q4_K, QK_NL, dequantize_q4_K>) mul_mm_wmma_t;
#define WMMA_KERNELS(type, nl) \
template [[host_name("kernel_mul_mm_wmma_" #type "_f32")]] kernel mul_mm_wmma_t kernel_mul_mm_wmma<block_##type, nl, dequantize_##type>;
WMMA_KERNELS(q1_0, 8)
WMMA_KERNELS(q2_0, 4)
WMMA_KERNELS(q4_0, 2)
WMMA_KERNELS(q4_1, 2)
WMMA_KERNELS(q5_0, 2)
WMMA_KERNELS(q5_1, 2)
WMMA_KERNELS(q8_0, 2)
WMMA_KERNELS(mxfp4, 2)
WMMA_KERNELS(q2_K, QK_NL)
WMMA_KERNELS(q3_K, QK_NL)
WMMA_KERNELS(q4_K, QK_NL)
WMMA_KERNELS(q5_K, QK_NL)
WMMA_KERNELS(q6_K, QK_NL)
WMMA_KERNELS(iq2_xxs, QK_NL)
WMMA_KERNELS(iq2_xs, QK_NL)
WMMA_KERNELS(iq3_xxs, QK_NL)
WMMA_KERNELS(iq3_s, QK_NL)
WMMA_KERNELS(iq2_s, QK_NL)
WMMA_KERNELS(iq1_s, QK_NL)
WMMA_KERNELS(iq1_m, QK_NL)
WMMA_KERNELS(iq4_nl, 2)
WMMA_KERNELS(iq4_xs, QK_NL)
WMMA_KERNELS(tq2_0, QK_NL)
#endif // GGML_METAL_MUL_MM_WMMA
