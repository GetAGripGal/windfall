// SPDX-License-Identifier: MIT
// ggml's matrix multiplication for the matrix instruction (HMMA) of Nvidia's cards, through Windfall's own function
// windfall_matmul16x8. Weights and activations are rounded to 16-bit floats, the sums are 32-bit.
#include "common.h"
#include "dequantize.h"

#ifdef GGML_METAL_MUL_MM_HMMA

// sum + a * b for a 16 x 16 piece a and a 16 x 8 piece b, which the 32 threads of a SIMD-group work out together. Thread
// l has, with q = l / 4 and c = l % 4 * 2:
// - a0: row q, columns c and c + 1, row q + 8, columns c and c + 1; a1: the same with columns c + 8 and c + 9
// - b: column q, rows c, c + 1, c + 8 and c + 9
// - sum: row q, columns c and c + 1, row q + 8, columns c and c + 1
// All 32 threads have to call it. Windfall knows the function by its name and puts the instruction in place of the body,
// which only keeps Metal's compiler from leaving out an input.
__attribute__((noinline))
float4 windfall_matmul16x8(float4 sum, half4 a0, half4 a1, half4 b) {
    return sum + simd_sum(float4(a0*b + a1*b));
}

// A threadgroup of 4 SIMD-groups multiplies HMMA_M rows of src0 by HMMA_N of src1, 16 values at a time. The threads put
// these into threadgroup memory in the order in which the instruction wants them. Each SIMD-group then has 64 rows of
// src0 and half of those of src1, so that every value put there is read twice, and used 4 or 8 times.
#define HMMA_M 128
#define HMMA_N 64

// Written out, because Metal's compiler leaves such loops rolled and indexes the arrays at run time
#define HMMA_A(X, ib) X(0, ib) X(1, ib) X(2, ib) X(3, ib)
#define HMMA_ALL(X) HMMA_A(X, 0) HMMA_A(X, 1) HMMA_A(X, 2) HMMA_A(X, 3)
#define HMMA_ZERO(ia, ib) sum[ib][ia] = 0.0f;
#define HMMA_MADD(ia, ib) sum[ib][ia] = windfall_matmul16x8(sum[ib][ia], as_type<half4>(a[ia].xy), as_type<half4>(a[ia].zw), \
        as_type<half4>(ib % 2 ? b[ib / 2].zw : b[ib / 2].xy));

template<typename block_q, short nl, void (*dequantize_func)(device const block_q *, short, thread half4x4 &)>
kernel void kernel_mul_mm_hmma(
        constant ggml_metal_kargs_mul_mm & args,
        device const char * src0,
        device const char * src1,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]],
        ushort sgitg[[simdgroup_index_in_threadgroup]],
        ushort tiisg[[thread_index_in_simdgroup]]) {
    // two of each: one is written while SIMD-groups may still read the other
    threadgroup uint4 sa[2*HMMA_M/16*32];
    threadgroup uint4 sb[2*HMMA_N/16*32];

    const int t  = tiitg, l = tiisg;
    const int im = tgpig.z, r0 = tgpig.y*HMMA_M, r1 = tgpig.x*HMMA_N;
    const int i12 = im%args.ne12, i13 = im/args.ne12;
    const int tb = t%HMMA_N, kb = t/HMMA_N; // the row of src1, and which 8 of each 16 values

    device const block_q * x = (device const block_q *) (src0
        + args.nb01*min(r0 + t, args.ne0 - 1) + args.nb02*(i12/args.r2) + args.nb03*(i13/args.r3));
    device const packed_float4 * y = (device const packed_float4 *) (src1
        + args.nb11*min(r1 + tb, args.ne1 - 1) + args.nb12*i12 + args.nb13*i13) + 2*kb;

    // where this thread's values go, as pairs of them
    threadgroup uint * wa = (threadgroup uint *) sa + t/16*128 + t%8*16 + t/8%2;
    threadgroup uint * wb = (threadgroup uint *) sb + tb/16*128 + tb%8*16 + tb/8%2*2 + kb;
    // and where its SIMD-group's pieces are
    threadgroup const uint4 * pa = sa + sgitg%2*4*32 + l;
    threadgroup const uint4 * pb = sb + sgitg/2*2*32 + l;

    float4 sum[4][4];
    HMMA_ALL(HMMA_ZERO)

    // each step's values are fetched while the step before is worked out
    half4x4 an;
    half4 bn[2];
    dequantize_func(x, 0, an);
    bn[0] = half4(float4(y[0])), bn[1] = half4(float4(y[1]));
    for (int k = 16; ; k += 16) {
        const int o = k/16%2;
        threadgroup uint * va = wa + o*(HMMA_M/16*128);
        threadgroup uint * vb = wb + o*(HMMA_N/16*128);
        va[0]  = as_type<uint>(an[0].xy), va[4]  = as_type<uint>(an[0].zw);
        va[8]  = as_type<uint>(an[1].xy), va[12] = as_type<uint>(an[1].zw);
        va[2]  = as_type<uint>(an[2].xy), va[6]  = as_type<uint>(an[2].zw);
        va[10] = as_type<uint>(an[3].xy), va[14] = as_type<uint>(an[3].zw);
        vb[0]  = as_type<uint>(bn[0].xy), vb[4]  = as_type<uint>(bn[0].zw);
        vb[8]  = as_type<uint>(bn[1].xy), vb[12] = as_type<uint>(bn[1].zw);
        const bool more = k < args.ne00;
        if (more) {
            dequantize_func(x + k/(16*nl), short(k/16%nl), an);
            bn[0] = half4(float4(y[k/4])), bn[1] = half4(float4(y[k/4 + 1]));
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        threadgroup const uint4 * qa = pa + o*(HMMA_M/16*32);
        threadgroup const uint4 * qb = pb + o*(HMMA_N/16*32);
        const uint4 a[4] = { qa[0], qa[32], qa[64], qa[96] };
        const uint4 b[2] = { qb[0], qb[32] };
        HMMA_ALL(HMMA_MADD)
        if (!more) {
            break;
        }
    }

    const int row = r0 + sgitg%2*64 + l/4, col = r1 + sgitg/2*32 + l%4*2;
    device float * d = (device float *) dst + (ulong) im*args.ne1*args.ne0 + (ulong) col*args.ne0 + row;
    if (r0 + HMMA_M <= args.ne0 && r1 + HMMA_N <= args.ne1) {
#define HMMA_STORE(ia, ib) { device float * e = d + (ulong) 8*ib*args.ne0 + 16*ia; \
        e[0] = sum[ib][ia].x; e[args.ne0] = sum[ib][ia].y; e[8] = sum[ib][ia].z; e[args.ne0 + 8] = sum[ib][ia].w; }
        HMMA_ALL(HMMA_STORE)
    } else { // the matrix's edge
#define HMMA_STORE1(ia, ib, r, c, n) if (row + 16*ia + r < args.ne0 && col + 8*ib + c < args.ne1) \
        d[(ulong) (8*ib + c)*args.ne0 + 16*ia + r] = sum[ib][ia][n];
#define HMMA_STOREE(ia, ib) HMMA_STORE1(ia, ib, 0, 0, 0) HMMA_STORE1(ia, ib, 0, 1, 1) HMMA_STORE1(ia, ib, 8, 0, 2) HMMA_STORE1(ia, ib, 8, 1, 3)
        HMMA_ALL(HMMA_STOREE)
    }
}

typedef decltype(kernel_mul_mm_hmma<block_q4_K, QK_NL, dequantize_q4_K>) mul_mm_hmma_t;
#define HMMA_KERNELS(type, nl) \
template [[host_name("kernel_mul_mm_hmma_" #type "_f32")]] kernel mul_mm_hmma_t kernel_mul_mm_hmma<block_##type, nl, dequantize_##type>;
HMMA_KERNELS(q1_0, 8)
HMMA_KERNELS(q2_0, 4)
HMMA_KERNELS(q4_0, 2)
HMMA_KERNELS(q4_1, 2)
HMMA_KERNELS(q5_0, 2)
HMMA_KERNELS(q5_1, 2)
HMMA_KERNELS(q8_0, 2)
HMMA_KERNELS(mxfp4, 2)
HMMA_KERNELS(q2_K, QK_NL)
HMMA_KERNELS(q3_K, QK_NL)
HMMA_KERNELS(q4_K, QK_NL)
HMMA_KERNELS(q5_K, QK_NL)
HMMA_KERNELS(q6_K, QK_NL)
HMMA_KERNELS(iq2_xxs, QK_NL)
HMMA_KERNELS(iq2_xs, QK_NL)
HMMA_KERNELS(iq3_xxs, QK_NL)
HMMA_KERNELS(iq3_s, QK_NL)
HMMA_KERNELS(iq2_s, QK_NL)
HMMA_KERNELS(iq1_s, QK_NL)
HMMA_KERNELS(iq1_m, QK_NL)
HMMA_KERNELS(iq4_nl, 2)
HMMA_KERNELS(iq4_xs, QK_NL)
HMMA_KERNELS(tq2_0, QK_NL)
#endif // GGML_METAL_MUL_MM_HMMA
