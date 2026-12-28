// SPDX-License-Identifier: MIT
// ggml's matrix multiplication for Nvidia's cards: matrix times matrix with their matrix instruction (HMMA), through
// Windfall's own function windfall_matmul16x8, and matrix times vector for q4_K and q6_K.
#include "common.h"
#include "dequantize.h"

#ifdef GGML_METAL_NVIDIA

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

// Weights and activations are rounded to 16-bit floats, the sums are 32-bit.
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

// Matrix times vector for SIMD-groups of 32 on a card that converts integers to floats slowly: a quantized value of n bits,
// put behind the exponent of 1, is the float 1 + q/2^n or so. The sum of these times the vector's values has the vector's sum in
// it, which every row needs anyway.
#define NV_ROWS 4 // of src0 per SIMD-group
#define NV_EACH4(X) X(0) X(1) X(2) X(3)
#define NV_EACH16(X) NV_EACH4(X) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15)

// Byte n's lower 4 bits as 1 + q/256, its upper 4 as 1 + q/16: both from the same shift
static inline uint nv_shift4(uint w, int n) { return n < 2 ? w << (15 - 8*n) : w >> (8*n - 15); }
static inline float nv_low4(uint v)  { return as_type<float>((v & 0x078000) | 0x3f800000); }
static inline float nv_high4(uint v) { return as_type<float>((v & 0x780000) | 0x3f800000); }
static inline float nv_byte(uint w, int n)  { return float((w >> 8*n) & 0xff); }

// Which of a q4_K block's scales a thread needs: g: which 64 of its 256 values are the thread's
struct nv_scales4 {
    uint shift, high, mask, low;
    nv_scales4(int g) : shift(16*(g & 1)), high(g < 2 ? 0 : 2), mask(g < 2 ? 0x3f3f : 0x3030), low(g < 2 ? 0 : 0x0f0f) {}
};

// x: the block's 36 words, q: where the thread's 4 words are, y: the vector's, s: their sums
static inline float nv_q4_K(device const uint * x, int q, thread const nv_scales4 & t, thread const float * y0, thread const float * y1,
        float s0, float s1) {
    const uint w[4] = { x[q], x[q + 1], x[q + 2], x[q + 3] };
    const uint head = x[0], c = x[3] >> t.shift;
    // the scales and offsets of 32 values each
    const uint sc = ((x[1] >> t.shift >> t.high) & t.mask) | (c & t.low);
    const uint mn = ((x[2] >> t.shift >> t.high) & t.mask) | ((c >> 4) & t.low);
    float r0 = -s0, r1 = -s1;
#define NV_ADD(i) { const uint v = nv_shift4(w[(i)/4], (i)%4); r0 += nv_low4(v)*y0[i]; r1 += nv_high4(v)*y1[i]; }
    NV_EACH16(NV_ADD)
    const float d = float(as_type<half>(ushort(head))), m = float(as_type<half>(ushort(head >> 16)));
    return d*(256.0f*nv_byte(sc, 0)*r0 + 16.0f*nv_byte(sc, 1)*r1) - m*(nv_byte(mn, 0)*s0 + nv_byte(mn, 1)*s1);
}

static inline void nv_store(thread float * sum, int l, int first_row, int rows, device float * dst) {
    // lanes with the same l%4 add up row l%4
    const float a = (l & 1 ? sum[1] : sum[0]) + simd_shuffle_xor(l & 1 ? sum[0] : sum[1], 1);
    const float b = (l & 1 ? sum[3] : sum[2]) + simd_shuffle_xor(l & 1 ? sum[2] : sum[3], 1);
    float s = (l & 2 ? b : a) + simd_shuffle_xor(l & 2 ? a : b, 2);
    s += simd_shuffle_xor(s, 4);
    s += simd_shuffle_xor(s, 8);
    s += simd_shuffle_xor(s, 16);
    if (l < 4 && first_row + l < rows) {
        dst[first_row + l] = s;
    }
}

static inline float nv_6(uint w, int n) { return as_type<float>(((n < 3 ? w << (17 - 8*n) : w >> 7) & 0x7e0000) | 0x3f800000); }

// 2 words at a multiple of 2 bytes
static inline uint2 nv_words2(device const char * p) { return as_type<uint2>(ushort4(*(device const packed_ushort4 *) p)); }

// x: the block, half: which 128 of its values, c: from which of 32 columns 8 are this thread's, y: 4 rows of the vector's, s: their sums
static inline float nv_q6_K(device const char * x, int part, int c, thread const float * y, thread const float * s) {
    const uint2 l0 = nv_words2(x + 64*part + c), l1 = nv_words2(x + 64*part + 32 + c), h = nv_words2(x + 128 + 32*part + c);
    const uint2 scales = nv_words2(x + 192 + 8*part);
    const float d = float(*(device const half *) (x + 208));
    const uint2 sc = c & 16 ? scales : scales << 8; // bytes 1 and 3 of both
    float r0 = -1.5f*s[0], r1 = -1.5f*s[1], r2 = -1.5f*s[2], r3 = -1.5f*s[3];
#define NV_BITS(l, h) (((l) & 0x0f0f0f0f) | ((h) & 0xf0f0f0f0))
    const uint t0[2] = { NV_BITS(l0.x, h.x << 4), NV_BITS(l0.y, h.y << 4) }, t1[2] = { NV_BITS(l1.x, h.x << 2), NV_BITS(l1.y, h.y << 2) };
    const uint t2[2] = { NV_BITS(l0.x >> 4, h.x), NV_BITS(l0.y >> 4, h.y) }, t3[2] = { NV_BITS(l1.x >> 4, h.x >> 2), NV_BITS(l1.y >> 4, h.y >> 2) };
#define NV_ADD6(i) \
    r0 += nv_6(t0[(i)/4], (i)%4)*y[i];      r1 += nv_6(t1[(i)/4], (i)%4)*y[8 + i]; \
    r2 += nv_6(t2[(i)/4], (i)%4)*y[16 + i]; r3 += nv_6(t3[(i)/4], (i)%4)*y[24 + i];
    NV_EACH4(NV_ADD6) NV_ADD6(4) NV_ADD6(5) NV_ADD6(6) NV_ADD6(7)
    return d*64.0f*(float((char)(sc.x >> 8))*r0 + float(int(sc.x) >> 24)*r1 + float((char)(sc.y >> 8))*r2 + float(int(sc.y) >> 24)*r3);
}

constant short FC_nv_nsg  [[function_constant(FC_MUL_MV + 0)]];
constant short FC_nv_ne12 [[function_constant(FC_MUL_MV + 2)]];
constant short FC_nv_r2   [[function_constant(FC_MUL_MV + 3)]];
constant short FC_nv_r3   [[function_constant(FC_MUL_MV + 4)]];

kernel void kernel_mul_mv_q4_K_f32_nv(
        constant ggml_metal_kargs_mul_mv & args,
        device const char * src0,
        device const char * src1,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiisg[[thread_index_in_simdgroup]],
        ushort sgitg[[simdgroup_index_in_threadgroup]]) {
    const int l = tiisg, r1 = tgpig.y, im = tgpig.z, first_row = (tgpig.x*FC_nv_nsg + sgitg)*NV_ROWS;
    const uint i12 = im%FC_nv_ne12, i13 = im/FC_nv_ne12;
    device const uint * x = (device const uint *) (src0 + (ulong) first_row*args.nb01 + (i12/FC_nv_r2)*args.nb02 + (i13/FC_nv_r3)*args.nb03);
    device const float * y = (device const float *) (src1 + r1*args.nb11 + i12*args.nb12 + i13*args.nb13);
    const int g = l%8/2, h = l%2, nb = args.ne00/256;
    const uint row = args.nb01/4;
    x += 36*(l/8);
    y += 256*(l/8) + 64*g + 16*h;
    const int q = 4 + 8*g + 4*h;
    const nv_scales4 scales(g);
    float sum[NV_ROWS] = { 0.0f, 0.0f, 0.0f, 0.0f };
    for (int ib = l/8; ib < nb; ib += 4) {
        float y0[16], y1[16], s0 = 0.0f, s1 = 0.0f;
#define NV_Y(i) y0[i] = y[i]; y1[i] = y[32 + i]; s0 += y0[i]; s1 += y1[i];
        NV_EACH16(NV_Y)
#define NV_ROW(r) sum[r] += nv_q4_K(x + r*row, q, scales, y0, y1, s0, s1);
        NV_EACH4(NV_ROW)
        x += 4*36;
        y += 4*256;
    }
    nv_store(sum, l, first_row, args.ne01, (device float *) dst + (ulong) im*args.ne0*args.ne1 + (ulong) r1*args.ne0);
}

kernel void kernel_mul_mv_q6_K_f32_nv(
        constant ggml_metal_kargs_mul_mv & args,
        device const char * src0,
        device const char * src1,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiisg[[thread_index_in_simdgroup]],
        ushort sgitg[[simdgroup_index_in_threadgroup]]) {
    const int l = tiisg, r1 = tgpig.y, im = tgpig.z, first_row = (tgpig.x*FC_nv_nsg + sgitg)*NV_ROWS;
    const uint i12 = im%FC_nv_ne12, i13 = im/FC_nv_ne12;
    device const char * x = src0 + (ulong) first_row*args.nb01 + (i12/FC_nv_r2)*args.nb02 + (i13/FC_nv_r3)*args.nb03;
    device const float * yy = (device const float *) (src1 + r1*args.nb11 + i12*args.nb12 + i13*args.nb13);
    const int g = l%8/4, c = l%4*8, nb = args.ne00/256;
    const uint row = args.nb01;
    x += 210*(l/8);
    yy += 256*(l/8) + 128*g + c;
    float sum[NV_ROWS] = { 0.0f, 0.0f, 0.0f, 0.0f };
    for (int ib = l/8; ib < nb; ib += 4) {
        float y[32], s[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
#define NV_Y6(i) { const int j = (i)/8*32 + (i)%8; y[i] = yy[j]; s[(i)/8] += y[i]; }
#define NV_Y16(i) NV_Y6(i) NV_Y6(16 + i)
        NV_EACH16(NV_Y16)
#define NV_ROW6(r) sum[r] += nv_q6_K(x + r*row, g, c, y, s);
        NV_EACH4(NV_ROW6)
        x += 4*210;
        yy += 4*256;
    }
    nv_store(sum, l, first_row, args.ne01, (device float *) dst + (ulong) im*args.ne0*args.ne1 + (ulong) r1*args.ne0);
}
#endif // GGML_METAL_NVIDIA
