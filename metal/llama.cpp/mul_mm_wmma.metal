// SPDX-License-Identifier: MIT
// mul_mm_wmma: ggml's matrix multiplication for the matrix instruction (WMMA) of AMD's RDNA3 cards, through Windfall's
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

// The 64 threads take 64 rows of src0 and 64 (32 with experts) of src1, one of each per thread, 16 values at a time.
// Written out, because Metal's compiler leaves such loops rolled and pick has to be a constant.
#define WMMA_ROWS(X, ib) X(0, ib) X(1, ib) X(2, ib) X(3, ib)
#define WMMA_ALL(X) WMMA_ROWS(X, 0) WMMA_ROWS(X, 1) WMMA_ROWS(X, 2) WMMA_ROWS(X, 3)
#define WMMA_HALF(X) WMMA_ROWS(X, 0) WMMA_ROWS(X, 1)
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

// kernel_mul_mm_id for the same instruction: one expert's 64 rows times up to 32 of the tokens that chose it
template<typename block_q, short nl, void (*dequantize_func)(device const block_q *, short, thread half4x4 &)>
kernel void kernel_mul_mm_id_wmma(
        constant ggml_metal_kargs_mul_mm_id & args,
        device const char * src0,
        device const char * src1,
        device const uint * htpe,
        device const int  * hids,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]]) {
    const uint tile = tgpig.x;
    if (tile >= htpe[0] || tiitg >= 64) { // ggml dispatches this operation with 128 threads
        return;
    }
    const int t = tiitg, r0 = tgpig.y*64;
    const int im = htpe[1 + 3*tile], first = htpe[2 + 3*tile], n = min(int(htpe[3 + 3*tile]), 32); // expert, entries

    device const block_q * x = (device const block_q *) (src0 + args.nb01*min(r0 + t, args.ne0 - 1) + args.nb02*im);
    const int id = hids[first + min(t%32, n - 1)];
    device const packed_float4 * y = (device const packed_float4 *) (src1
        + args.nb11*((id%args.ne20)%args.ne11) + args.nb12*(id/args.ne20));

    float4 sum[2][4];
    WMMA_HALF(WMMA_ZERO)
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
        WMMA_HALF(WMMA_MADD)
        if (!more) {
            break;
        }
    }

    const int row = r0 + t/16;
#define WMMA_ID_STORE1(ia, ib, n) if (row + 16*ia + 4*n < args.ne0) d[row + 16*ia + 4*n] = sum[ib][ia][n];
#define WMMA_ID_STORE(ib) if (t%16 + 16*ib < n) { \
        const int to = hids[first + t%16 + 16*ib]; \
        device float * d = (device float *) dst + ((ulong) (to/args.ne20)*args.ne1 + to%args.ne20)*args.ne0; \
        WMMA_ID_STORE1(0, ib, 0) WMMA_ID_STORE1(0, ib, 1) WMMA_ID_STORE1(0, ib, 2) WMMA_ID_STORE1(0, ib, 3) \
        WMMA_ID_STORE1(1, ib, 0) WMMA_ID_STORE1(1, ib, 1) WMMA_ID_STORE1(1, ib, 2) WMMA_ID_STORE1(1, ib, 3) \
        WMMA_ID_STORE1(2, ib, 0) WMMA_ID_STORE1(2, ib, 1) WMMA_ID_STORE1(2, ib, 2) WMMA_ID_STORE1(2, ib, 3) \
        WMMA_ID_STORE1(3, ib, 0) WMMA_ID_STORE1(3, ib, 1) WMMA_ID_STORE1(3, ib, 2) WMMA_ID_STORE1(3, ib, 3) }
    WMMA_ID_STORE(0)
    WMMA_ID_STORE(1)
}

typedef decltype(kernel_mul_mm_wmma   <block_q4_K, QK_NL, dequantize_q4_K>) mul_mm_wmma_t;
typedef decltype(kernel_mul_mm_id_wmma<block_q4_K, QK_NL, dequantize_q4_K>) mul_mm_id_wmma_t;
#define WMMA_KERNELS(type, nl) \
template [[host_name("kernel_mul_mm_wmma_" #type "_f32")]]    kernel mul_mm_wmma_t    kernel_mul_mm_wmma   <block_##type, nl, dequantize_##type>; \
template [[host_name("kernel_mul_mm_id_wmma_" #type "_f32")]] kernel mul_mm_id_wmma_t kernel_mul_mm_id_wmma<block_##type, nl, dequantize_##type>;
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
