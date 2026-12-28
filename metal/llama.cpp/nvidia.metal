// SPDX-License-Identifier: MIT
// ggml's matrix multiplication for Nvidia's cards: matrix times matrix and flash attention with their matrix instruction
// (HMMA), through Windfall's own function windfall_matmul16x8, and matrix times vector for q4_K, q6_K and q8_0.
// Windfall believes the alignment of vectors in kernels with _windfall in their name, and reads them whole. An Nvidia card stops
// at one that isn't aligned: ggml-metal-device.patch uses these kernels only when the rows start at multiples of 16 bytes.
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

// Written out, because Metal's compiler leaves such loops rolled and indexes the arrays at run time
#define NV_EACH2(X) X(0) X(1)
#define NV_EACH4(X) X(0) X(1) X(2) X(3)
#define NV_EACH16(X) NV_EACH4(X) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15)

// 2 words at a multiple of 2 bytes
static inline uint2 nv_words2(device const char * p) { return as_type<uint2>(ushort4(*(device const packed_ushort4 *) p)); }

// A row's 16 weights from k on, a multiple of 16: fetch reads them, get makes them 16-bit floats, NV_WEIGHT times too large, so
// that small ones keep their precision. The matrix instruction doesn't care about the order of k, only that both sides have the
// same: get's pairs are 0 and 2, 1 and 3, 4 and 6 and so on. That spares bytes a trip: two of them are put behind an exponent
// at once, which makes them floats without a conversion.
#define NV_WEIGHT 64.0f
#define NV_HALF2(x) half2(half(x), half(x))

template<typename block_q, short nl, void (*dequantize_func)(device const block_q *, short, thread half4x4 &)>
struct nv_weights { // all types
    half4x4 v;
    void fetch(device const char * row, int k) {
        half4x4 t; // in the thread's own address space, unlike v
        dequantize_func((device const block_q *) row + k/(16*nl), short(k/16%nl), t);
        v = t;
    }
    void get(thread uint4 * p) const {
#define NV_PAIR(i, a, b) as_type<uint>(half2(v[i].a, v[i].b)*half(NV_WEIGHT))
#define NV_GET(i) p[i] = uint4(NV_PAIR((2*i), x, z), NV_PAIR((2*i), y, w), NV_PAIR((2*i + 1), x, z), NV_PAIR((2*i + 1), y, w));
        NV_EACH2(NV_GET)
    }
};

struct nv_weights_q4_K { // each 32 have their own scale and offset
    uint4 head, w;
    short j;
    void fetch(device const char * row, int k) {
        device const uint4 * x = (device const uint4 *) (row + k/256*144);
        j = k/32%8;
        head = x[0];
        w = x[1 + j/2*2 + k/16%2];
    }
    void get(thread uint4 * p) const {
        const int b = 8*(j & 3);
        const uint s0 = head.y >> b, s1 = head.z >> b, s2 = head.w >> b;
        const uint sc = j < 4 ? s0 & 63 : (s2 & 15) | ((s0 >> 2) & 48);
        const uint mn = j < 4 ? s1 & 63 : ((s2 >> 4) & 15) | ((s1 >> 2) & 48);
        const float s = NV_WEIGHT*as_type<half2>(head.x).x*float(sc);
        const half2 scale = NV_HALF2(s), offset = NV_HALF2(-16.0f*s - NV_WEIGHT*as_type<half2>(head.x).y*float(mn));
        const int left = j & 1 ? 2 : 6, right = j & 1 ? 6 : 2;
#define NV_Q4(x) as_type<uint>(fma(as_type<half2>(((x) & 0x03c003c0u) | 0x4c004c00u), scale, offset)) // 16 + q
#define NV_GETQ4(i) p[i] = uint4(NV_Q4(w[2*i] << left), NV_Q4(w[2*i] >> right), NV_Q4(w[2*i + 1] << left), NV_Q4(w[2*i + 1] >> right));
        NV_EACH2(NV_GETQ4)
    }
};

struct nv_weights_q6_K { // each 16 have their own scale
    uint2 l[2], h[2];
    half d;
    char sc;
    short j;
    void fetch(device const char * row, int k) {
        device const char * x = row + k/256*210;
        j = k/32%8;
#define NV_FETCHQ6(i) l[i] = nv_words2(x + j/4*64 + k%64 + 8*i); h[i] = nv_words2(x + 128 + j/4*32 + k%32 + 8*i);
        NV_EACH2(NV_FETCHQ6)
        sc = x[192 + k/16%16];
        d = *(device const half *) (x + 208);
    }
    void get(thread uint4 * p) const {
        const int low = j & 2 ? 4 : 0, high = 2*(j & 3);
        const half2 scale = NV_HALF2(NV_WEIGHT*d*float(sc));
#define NV_Q6(x) as_type<uint>((as_type<half2>((x) | 0x54005400u) - NV_HALF2(96.0f))*scale) // 64 + 32 + q
#define NV_BITS6(i, j) const uint v##j = ((l[i][j] >> low) & 0x0f0f0f0fu) | (((h[i][j] >> high) & 0x03030303u) << 4);
#define NV_GETQ6(i) { NV_BITS6(i, 0) NV_BITS6(i, 1) \
        p[i] = uint4(NV_Q6((v0 & 0x00ff00ffu) << 4), NV_Q6((v0 >> 4) & 0x03f003f0u), \
                     NV_Q6((v1 & 0x00ff00ffu) << 4), NV_Q6((v1 >> 4) & 0x03f003f0u)); }
        NV_EACH2(NV_GETQ6)
    }
};

struct nv_weights_q8_0 {
    uint2 w[2];
    half d;
    void fetch(device const char * row, int k) {
        device const char * x = row + k/32*34;
        d = *(device const half *) x;
#define NV_FETCHQ8(i) w[i] = nv_words2(x + 2 + k%32 + 8*i);
        NV_EACH2(NV_FETCHQ8)
    }
    void get(thread uint4 * p) const {
        const half2 scale = NV_HALF2(NV_WEIGHT*d);
#define NV_Q8(x) as_type<uint>((as_type<half2>((((x) & 0x03fc03fcu) ^ 0x02000200u) | 0x5c005c00u) - NV_HALF2(384.0f))*scale) // 256 + 128 + q
#define NV_GETQ8(i) p[i] = uint4(NV_Q8(w[i].x << 2), NV_Q8(w[i].x >> 6), NV_Q8(w[i].y << 2), NV_Q8(w[i].y >> 6));
        NV_EACH2(NV_GETQ8)
    }
};

// Weights and activations are rounded to 16-bit floats, the sums are 32-bit.
// A threadgroup of 4 SIMD-groups multiplies HMMA_M rows of src0 by HMMA_N of src1, 32 values at a time. Each thread puts 16
// of two rows of src0 and of one of src1 into threadgroup memory, as its readers want them. Each SIMD-group then has 64 rows of src0 and half of those
// of src1, so that every value put there is read twice, and used 4 or 8 times.
#define HMMA_M 128
#define HMMA_N 64
#define HMMA_A(X, ib) X(0, ib) X(1, ib) X(2, ib) X(3, ib)
#define HMMA_ALL(X) HMMA_A(X, 0) HMMA_A(X, 1) HMMA_A(X, 2) HMMA_A(X, 3)
#define HMMA_ZERO(ia, ib) sum[ib][ia] = 0.0f;
#define HMMA_MADD(ia, ib) sum[ib][ia] = windfall_matmul16x8(sum[ib][ia], as_type<half4>(a[ia].xy), as_type<half4>(a[ia].zw), b[ib]);

template<typename weights>
kernel void kernel_mul_mm_hmma(
        constant ggml_metal_kargs_mul_mm & args,
        device const char * src0,
        device const char * src1,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]],
        ushort sgitg[[simdgroup_index_in_threadgroup]],
        ushort tiisg[[thread_index_in_simdgroup]]) {
    // For each row two times 16 values, as pairs. Two of each: one is written while SIMD-groups may still read the other.
    threadgroup uint4 sa[2*HMMA_M*4];
    threadgroup uint4 sb[2*HMMA_N*4];

    const int t  = tiitg, l = tiisg;
    const int im = tgpig.z, r0 = tgpig.y*HMMA_M, r1 = tgpig.x*HMMA_N;
    const int i12 = im%args.ne12, i13 = im/args.ne12;
    const int tb = t%64, kb = t/64; // which row of src1 and which 16 of each 32 values
    const int ta = tb/8*16 + tb%8;  // which row of src0, the other is 8 behind it

    device const char * x = src0 + args.nb02*(i12/args.r2) + args.nb03*(i13/args.r3);
    device const char * x0 = x + args.nb01*min(r0 + ta, args.ne0 - 1), * x1 = x + args.nb01*min(r0 + ta + 8, args.ne0 - 1);
    device const float4 * y = (device const float4 *) (src1
        + args.nb11*min(r1 + tb, args.ne1 - 1) + args.nb12*i12 + args.nb13*i13) + 4*kb;

    // where this thread's values go, and where its pieces are
    threadgroup uint4 * wa = sa + 8*tb + 4*kb, * wb = sb + 4*tb + 2*kb;
    threadgroup const uint4 * pa = sa + 8*(sgitg%2*32 + l/4) + l%4;
    threadgroup const uint2 * pb = (threadgroup const uint2 *) (sb + 4*(sgitg/2*32 + l/4)) + l%4;

    float4 sum[4][4];
    HMMA_ALL(HMMA_ZERO)

    // each step's values are fetched while the step before is worked out
    weights an0, an1;
    float4 bn[4];
#define HMMA_FETCHB(i) bn[i] = y[k/4 + i];
    int k = 0;
    an0.fetch(x0, k + 16*kb);
    an1.fetch(x1, k + 16*kb);
    NV_EACH4(HMMA_FETCHB)
    while (true) {
        const int o = k/32%2;
        uint4 v0[2], v1[2];
        an0.get(v0);
        an1.get(v1);
        threadgroup uint4 * va = wa + o*(HMMA_M*4), * vb = wb + o*(HMMA_N*4);
#define HMMA_PUTA(i) va[2*i] = uint4(v0[i].x, v1[i].x, v0[i].y, v1[i].y), va[2*i + 1] = uint4(v0[i].z, v1[i].z, v0[i].w, v1[i].w);
#define HMMA_PAIR(i, a, b) as_type<uint>(half2(half(bn[i].a), half(bn[i].b)))
#define HMMA_PUTB(i) vb[i] = uint4(HMMA_PAIR((2*i), x, z), HMMA_PAIR((2*i), y, w), HMMA_PAIR((2*i + 1), x, z), HMMA_PAIR((2*i + 1), y, w));
        NV_EACH2(HMMA_PUTA)
        NV_EACH2(HMMA_PUTB)
        k += 32;
        const bool more = k < args.ne00;
        if (more) {
            an0.fetch(x0, k + 16*kb);
            an1.fetch(x1, k + 16*kb);
            NV_EACH4(HMMA_FETCHB)
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        threadgroup const uint4 * qa = pa + o*(HMMA_M*4);
        threadgroup const uint2 * qb = pb + o*(HMMA_N*8);
#define HMMA_GETA(i) a[i] = qa[64*i + 4*u];
#define HMMA_GETB(i) b[i] = as_type<half4>(qb[64*i + 4*u]);
#define HMMA_HALF(n) { const int u = n; uint4 a[4]; half4 b[4]; NV_EACH4(HMMA_GETA) NV_EACH4(HMMA_GETB) HMMA_ALL(HMMA_MADD) }
        NV_EACH2(HMMA_HALF)
        if (!more) {
            break;
        }
    }
#define HMMA_UNSCALE(ia, ib) sum[ib][ia] *= 1.0f/NV_WEIGHT;
    HMMA_ALL(HMMA_UNSCALE)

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

// Flash attention with F16 keys and values: one head's 32 queries in one SIMD-group, 64 keys at a time. Neither bias,
// softcap, sinks nor a padded cache. Sums s and o are laid out as windfall_matmul16x8's: thread 4*q + c/2 has queries
// 16*g + q and 16*g + q + 8, of each 8 keys or columns c and c + 1. As a piece of the next product's a that is right already.
constant bool FC_nv_fa_has_mask [[function_constant(FC_FLASH_ATTN_EXT + 0)]];
static_assert(OP_FLASH_ATTN_EXT_NCPSG == 64, "the pass over the mask's blocks counts in 64 keys");

template<short DK> // head size of keys and values, up to 128
kernel void kernel_flash_attn_ext_hmma(
        constant ggml_metal_kargs_flash_attn_ext & args,
        device const char * src0,
        device const char * k,
        device const char * v,
        device const char * mask,
        device const char * sinks,
        device const char * pad,
        device const char * blk,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiitg[[thread_index_in_threadgroup]]) {
    threadgroup uint4 sq[DK/8*32]; // the queries, which each thread keeps here for itself

    const int t = tiitg, q = t/4, c = t%4*2, iq1 = tgpig.x*32, iq2 = tgpig.y, iq3 = tgpig.z;

    src0 += iq2*args.nb02 + iq3*args.nb03;
#define FA_QUERY(g, r) ((device const float *) (src0 + min(iq1 + 16*g + q + r, args.ne01 - 1)*args.nb01))
#define FA_PAIR(p, i) as_type<uint>(half2(half(p[i]), half(p[i + 1])))
    for (short g = 0; g < 2; g++) {
        device const float * a = FA_QUERY(g, 0);
        device const float * b = FA_QUERY(g, 8);
        for (short i = 0; i < DK/16; i++) {
            const int j = 16*i + c;
            sq[(2*i + g)*32 + t] = uint4(FA_PAIR(a, j), FA_PAIR(b, j), FA_PAIR(a, j + 8), FA_PAIR(b, j + 8));
        }
    }

    const uint64_t ikv2 = iq2/(args.ne02/args.ne_12_2), ikv3 = iq3/(args.ne03/args.ne_12_3);
    k += ikv2*args.nb12 + ikv3*args.nb13 + q*args.nb11 + 2*c;
    v += ikv2*args.nb22 + ikv3*args.nb23 + c*args.nb21 + 2*q;
    mask += (iq2%args.ne32)*args.nb32 + (iq3%args.ne33)*args.nb33;
    blk += (((iq3%args.ne33)*args.ne32 + (iq2%args.ne32))*((args.ne01 + 31)/32) + iq1/32)*((args.ne11 + 63)/64);

#define FA_G(X, i) X(0, i) X(1, i)
#define FA_KEYS(X) FA_G(X, 0) FA_G(X, 1) FA_G(X, 2) FA_G(X, 3) FA_G(X, 4) FA_G(X, 5) FA_G(X, 6) FA_G(X, 7)
#define FA_COLS2(X, i) if (DK > 8*(i)) { X(i) X((i) + 1) }
#define FA_COLS(X) FA_COLS2(X, 0) FA_COLS2(X, 2) FA_COLS2(X, 4) FA_COLS2(X, 6) FA_COLS2(X, 8) FA_COLS2(X, 10) FA_COLS2(X, 12) FA_COLS2(X, 14)
    float4 o[16][2]; // sums of values, up to the factor 1/S
#define FA_O0(d) o[d][0] = 0.0f; o[d][1] = 0.0f;
    FA_COLS(FA_O0)
    float2 S[2] = { 0.0f, 0.0f }, M[2] = { -FLT_MAX/2, -FLT_MAX/2 };

    for (int ic = 0; ic < args.ne11; ic += 64) {
        const char blk_cur = FC_nv_fa_has_mask ? blk[ic/64] : char(2); // 0: all masked, 2: nothing masked
        if (blk_cur == 0) {
            continue;
        }

        // s = Q*K^T
        float4 s[8][2];
#define FA_S0(g, i) s[i][g] = 0.0f;
        FA_KEYS(FA_S0)
        for (short p = 0; p < DK/16; p++) {
            const uint4 a0 = sq[2*p*32 + t], a1 = sq[(2*p + 1)*32 + t];
#define FA_QK(i) { \
            device const packed_uint2 * kt = (device const packed_uint2 *) (k + (ic + 8*i)*args.nb11 + 32*p); \
            const half4 b = as_type<half4>(uint2(kt[0].x, kt[2].x)); \
            s[i][0] = windfall_matmul16x8(s[i][0], as_type<half4>(a0.xy), as_type<half4>(a0.zw), b); \
            s[i][1] = windfall_matmul16x8(s[i][1], as_type<half4>(a1.xy), as_type<half4>(a1.zw), b); }
            FA_QK(0) FA_QK(1) FA_QK(2) FA_QK(3) FA_QK(4) FA_QK(5) FA_QK(6) FA_QK(7)
        }

#define FA_SCALE(g, i) s[i][g] *= args.scale;
        FA_KEYS(FA_SCALE)
        if (blk_cur != 2) {
#define FA_MASK2(g, i, r) float2(*(device const packed_half2 *) (mask + min(iq1 + 16*g + q + r, args.ne01 - 1)*args.nb31 + (ic + 8*i + c)*2))
#define FA_MASK(g, i) s[i][g] += float4(FA_MASK2(g, i, 0), FA_MASK2(g, i, 8));
            FA_KEYS(FA_MASK)
        }

        // softmax so far: each new maximum scales what is there down. A query's keys are in 4 threads.
        float2 ms[2];
#define FA_MAX(g) { \
            float4 m4 = max(max(max(s[0][g], s[1][g]), max(s[2][g], s[3][g])), max(max(s[4][g], s[5][g]), max(s[6][g], s[7][g]))); \
            const float2 m = max(M[g], quad_max(float2(max(m4.x, m4.y), max(m4.z, m4.w)))); \
            ms[g] = exp(M[g] - m); \
            M[g]  = m; }
        FA_MAX(0) FA_MAX(1)
#define FA_EXP(g, i) s[i][g] = exp(s[i][g] - M[g].xxyy);
        FA_KEYS(FA_EXP)
#define FA_SUM(g) { \
            const float4 s4 = s[0][g] + s[1][g] + s[2][g] + s[3][g] + s[4][g] + s[5][g] + s[6][g] + s[7][g]; \
            S[g] = S[g]*ms[g] + quad_sum(float2(s4.x + s4.y, s4.z + s4.w)); }
        FA_SUM(0) FA_SUM(1)
#define FA_RESCALE(d) o[d][0] *= ms[0].xxyy; o[d][1] *= ms[1].xxyy;
        FA_COLS(FA_RESCALE)

        // o += s*V
#define FA_V(j, d) *(device const half *) (vt + (j)*args.nb21 + 16*(d))
#define FA_PV(d) { \
            const half4 b = half4(FA_V(0, d), FA_V(1, d), FA_V(8, d), FA_V(9, d)); \
            o[d][0] = windfall_matmul16x8(o[d][0], a0, a1, b); \
            o[d][1] = windfall_matmul16x8(o[d][1], a2, a3, b); }
#define FA_VALUES(i) { \
            device const char * vt = v + (ic + 16*i)*args.nb21; \
            const half4 a0 = half4(s[2*i][0]), a1 = half4(s[2*i + 1][0]), a2 = half4(s[2*i][1]), a3 = half4(s[2*i + 1][1]); \
            FA_COLS(FA_PV) }
        FA_VALUES(0) FA_VALUES(1) FA_VALUES(2) FA_VALUES(3)
    }

    S[0] = select(1.0f/S[0], float2(0.0f), S[0] == 0.0f);
    S[1] = select(1.0f/S[1], float2(0.0f), S[1] == 0.0f);
    device float * d = (device float *) dst + ((ulong) iq3*args.ne2*args.ne1 + iq2)*DK + c;
#define FA_STORE1(i, g, r, x0, x1) { const int row = iq1 + 16*g + q + r; \
        if (row < args.ne01) { device float * e = d + (ulong) row*args.ne1*DK + 8*(i); e[0] = x0; e[1] = x1; } }
#define FA_STORE(i) { \
        const float4 o0 = o[i][0]*S[0].xxyy, o1 = o[i][1]*S[1].xxyy; \
        FA_STORE1(i, 0, 0, o0.x, o0.y) FA_STORE1(i, 0, 8, o0.z, o0.w) FA_STORE1(i, 1, 0, o1.x, o1.y) FA_STORE1(i, 1, 8, o1.z, o1.w) }
    FA_COLS(FA_STORE)
}

typedef decltype(kernel_flash_attn_ext_hmma<64>) flash_attn_ext_hmma_t;
template [[host_name("kernel_flash_attn_ext_windfall_f16_dk64_dv64")]]   kernel flash_attn_ext_hmma_t kernel_flash_attn_ext_hmma<64>;
template [[host_name("kernel_flash_attn_ext_windfall_f16_dk80_dv80")]]   kernel flash_attn_ext_hmma_t kernel_flash_attn_ext_hmma<80>;
template [[host_name("kernel_flash_attn_ext_windfall_f16_dk96_dv96")]]   kernel flash_attn_ext_hmma_t kernel_flash_attn_ext_hmma<96>;
template [[host_name("kernel_flash_attn_ext_windfall_f16_dk112_dv112")]] kernel flash_attn_ext_hmma_t kernel_flash_attn_ext_hmma<112>;
template [[host_name("kernel_flash_attn_ext_windfall_f16_dk128_dv128")]] kernel flash_attn_ext_hmma_t kernel_flash_attn_ext_hmma<128>;

typedef decltype(kernel_mul_mm_hmma<nv_weights_q4_K>) mul_mm_hmma_t;
#define HMMA_KERNELS(type, nl) \
template [[host_name("kernel_mul_mm_windfall_" #type "_f32")]] kernel mul_mm_hmma_t kernel_mul_mm_hmma<nv_weights<block_##type, nl, dequantize_##type>>;
HMMA_KERNELS(q1_0, 8)
HMMA_KERNELS(q2_0, 4)
HMMA_KERNELS(q4_0, 2)
HMMA_KERNELS(q4_1, 2)
HMMA_KERNELS(q5_0, 2)
HMMA_KERNELS(q5_1, 2)
HMMA_KERNELS(mxfp4, 2)
HMMA_KERNELS(q2_K, QK_NL)
HMMA_KERNELS(q3_K, QK_NL)
HMMA_KERNELS(q5_K, QK_NL)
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
template [[host_name("kernel_mul_mm_windfall_q4_K_f32")]] kernel mul_mm_hmma_t kernel_mul_mm_hmma<nv_weights_q4_K>;
template [[host_name("kernel_mul_mm_windfall_q6_K_f32")]] kernel mul_mm_hmma_t kernel_mul_mm_hmma<nv_weights_q6_K>;
template [[host_name("kernel_mul_mm_windfall_q8_0_f32")]] kernel mul_mm_hmma_t kernel_mul_mm_hmma<nv_weights_q8_0>;

// Matrix times vector for SIMD-groups of 32, with 16-bit floats, two at a time: weights become them without a conversion, as
// above. q4_K's keep the exponent's 16 on top, and the vector's sum says how much of the result that is. The vector is NV_SHRINK
// times smaller, so that the sums don't overflow.
#define NV_ROWS 4 // of src0 per SIMD-group
#define NV_SHRINK 16.0f
#define NV_EACH8(X) NV_EACH4(X) X(4) X(5) X(6) X(7)

// 16 values of the vector: fetch reads them, get makes them 16-bit floats, in the pairs 0 and 2, 1 and 3, 4 and 6 and so on
struct nv_16 {
    float4 f[4];
    half2 v[8];
    float sum;
    void fetch(device const float4 * p) {
#define NV_FETCH16(i) f[i] = p[i];
        NV_EACH4(NV_FETCH16)
    }
    // zero: a 0 that the compiler doesn't know. It keeps two values together in a register, or it would work with each alone.
    void get(uint zero) {
        sum = 0.0f;
#define NV_GET16(i) { \
            const float4 a = f[i]*(1.0f/NV_SHRINK); \
            v[2*i]     = as_type<half2>(as_type<uint>(half2(half(a.x), half(a.z))) | zero); \
            v[2*i + 1] = as_type<half2>(as_type<uint>(half2(half(a.y), half(a.w))) | zero); \
            sum += f[i].x + f[i].y + f[i].z + f[i].w; }
        NV_EACH4(NV_GET16)
    }
};

// A thread's weights of one row, 16 from every 32: fetch reads them, dot multiplies them with the vector's
#define NV_DOT(r, i, x) r = fma(as_type<half2>(x), y.v[i], r);
static inline float nv_total(half2 r) { return float(r.x) + float(r.y); }

struct nv_row_q4_K { // 144 bytes for 256 weights, each 32 have their own scale and offset. 64 of them, 32 threads for 4 blocks.
    enum { bytes = 144, weights = 256, vectors = 2, blocks = 4 };
    uint4 w, h;
    void fetch(device const char * x, int part) {
        device const uint4 * p = (device const uint4 *) x;
        w = p[1 + part], h = p[0];
    }
    float dot(int part, thread const nv_16 * y2) const {
        half2 r0 = 0.0f, r1 = 0.0f;
        {
            thread const nv_16 & y = y2[0];
#define NV_LOW4(i)  NV_DOT(r0, (2*i), ((w[i] << 6) & 0x03c003c0u) | 0x4c004c00u) NV_DOT(r0, (2*i + 1), ((w[i] >> 2) & 0x03c003c0u) | 0x4c004c00u)
            NV_EACH4(NV_LOW4)
        }
        {
            thread const nv_16 & y = y2[1];
#define NV_HIGH4(i) NV_DOT(r1, (2*i), ((w[i] << 2) & 0x03c003c0u) | 0x4c004c00u) NV_DOT(r1, (2*i + 1), ((w[i] >> 6) & 0x03c003c0u) | 0x4c004c00u)
            NV_EACH4(NV_HIGH4)
        }
        const uint shift = part & 2 ? 16 : 0, high = part < 4 ? 0 : 2, mask = part < 4 ? 0x3f3f : 0x3030, low = part < 4 ? 0 : 0x0f0f;
        const uint c = h.w >> shift;
        const uint sc = ((h.y >> shift >> high) & mask) | (c & low), mn = ((h.z >> shift >> high) & mask) | ((c >> 4) & low);
        const float2 dm = float2(as_type<half2>(h.x));
        const float s0 = y2[0].sum, s1 = y2[1].sum;
        return dm.x*(float(sc & 0xff)*(NV_SHRINK*nv_total(r0) - 16.0f*s0) + float((sc >> 8) & 0xff)*(NV_SHRINK*nv_total(r1) - 16.0f*s1))
             - dm.y*(float(mn & 0xff)*s0 + float((mn >> 8) & 0xff)*s1);
    }
};

struct nv_row_q6_K { // 210 bytes for 256 weights, each 16 have their own scale. 64 of them, 32 threads for 8 blocks.
    enum { bytes = 210, weights = 256, vectors = 4, blocks = 8 };
    uint2 l[2], m[2], h[2], scales;
    half d;
    void fetch(device const char * x, int part) {
        device const char * p = x + 64*(part/2) + 16*(part%2), * q = x + 128 + 32*(part/2) + 16*(part%2);
        l[0] = nv_words2(p),      l[1] = nv_words2(p + 8);
        m[0] = nv_words2(p + 32), m[1] = nv_words2(p + 40);
        h[0] = nv_words2(q),      h[1] = nv_words2(q + 8);
        scales = nv_words2(x + 192 + 8*(part/2));
        d = *(device const half *) (x + 208);
    }
    float dot(int part, thread const nv_16 * y4) const {
        float r[4];
        // 64 + 32 + q, and minus 96, which is exact
#define NV_DOT6(i, b) s = fma(as_type<half2>(((b) & 0x03f003f0u) | 0x54005400u) - NV_HALF2(96.0f), y.v[i], s);
#define NV_WORD6(i, f) { const uint t = f((i/2), (i%2)); NV_DOT6((2*i), t << 4) NV_DOT6((2*i + 1), t >> 4) }
#define NV_BITS(l, h) (((l) & 0x0f0f0f0fu) | ((h) & 0x30303030u))
#define NV_T0(i, j) NV_BITS(l[i][j], h[i][j] << 4)
#define NV_T1(i, j) NV_BITS(m[i][j], h[i][j] << 2)
#define NV_T2(i, j) NV_BITS(l[i][j] >> 4, h[i][j])
#define NV_T3(i, j) NV_BITS(m[i][j] >> 4, h[i][j] >> 2)
#define NV_PART6(n) { thread const nv_16 & y = y4[n]; half2 s = 0.0f; \
            NV_WORD6(0, NV_T##n) NV_WORD6(1, NV_T##n) NV_WORD6(2, NV_T##n) NV_WORD6(3, NV_T##n) \
            r[n] = NV_SHRINK*nv_total(s); }
        NV_EACH4(NV_PART6)
        const uint2 sc = scales >> 8*(part%2); // bytes 0 and 2 of both
        return float(d)*(float((char) (sc.x & 0xff))*r[0] + float((char) ((sc.x >> 16) & 0xff))*r[1]
             + float((char) (sc.y & 0xff))*r[2] + float((char) ((sc.y >> 16) & 0xff))*r[3]);
    }
};

struct nv_row_q8_0 { // 34 bytes for 32 weights. 16 of them, 32 threads for 16 blocks.
    enum { bytes = 34, weights = 32, vectors = 1, blocks = 16 };
    uint2 w[2];
    half d;
    void fetch(device const char * x, int part) {
        w[0] = nv_words2(x + 2 + 16*part), w[1] = nv_words2(x + 2 + 16*part + 8);
        d = *(device const half *) x;
    }
    float dot(int part, thread const nv_16 * y1) const {
        thread const nv_16 & y = y1[0];
        half2 r = 0.0f;
        // 256 + 128 + q, and minus 384, which is exact
#define NV_DOT8(i, b) r = fma(as_type<half2>((((b) & 0x03fc03fcu) ^ 0x02000200u) | 0x5c005c00u) - NV_HALF2(384.0f), y.v[i], r);
#define NV_WORD8(i) NV_DOT8((2*i), w[i/2][i%2] << 2) NV_DOT8((2*i + 1), w[i/2][i%2] >> 6)
        NV_EACH4(NV_WORD8)
        return float(d)*NV_SHRINK*nv_total(r);
    }
};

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

// The card fetches a line again for each load that comes before the first one's data. So one load per row, a word of each 32
// bytes, asks for the data NV_AHEAD steps early.
#ifndef NV_AHEAD
#define NV_AHEAD 1
#endif

template<typename row_t>
kernel void kernel_mul_mv_windfall(
        constant ggml_metal_kargs_mul_mv & args,
        device const char * src0,
        device const char * src1,
        device       char * dst,
        uint3  tgpig[[threadgroup_position_in_grid]],
        ushort tiisg[[thread_index_in_simdgroup]],
        ushort sgitg[[simdgroup_index_in_threadgroup]]) {
    const int l = tiisg, r1 = tgpig.y, im = tgpig.z, first_row = (tgpig.x*FC_nv_nsg + sgitg)*NV_ROWS;
    const uint i12 = im%FC_nv_ne12, i13 = im/FC_nv_ne12;
    const int parts = 32/row_t::blocks, part = l%parts, nb = args.ne00/row_t::weights;
    int ib = l/parts;
    device const char * x = src0 + (ulong) first_row*args.nb01 + (i12/FC_nv_r2)*args.nb02 + (i13/FC_nv_r3)*args.nb03 + row_t::bytes*ib;
    // the thread's 16 of each 32 values
    device const float4 * y = (device const float4 *) (src1 + r1*args.nb11 + i12*args.nb12 + i13*args.nb13)
        + row_t::weights/4*ib + 8*row_t::vectors*(part/2) + 4*(part%2);
    const uint row = args.nb01;
    float sum[NV_ROWS] = { 0.0f, 0.0f, 0.0f, 0.0f };

#define NV_FETCHX(r) xc[r].fetch(x + r*row, part);
#define NV_FETCHY(i) if (i < row_t::vectors) { yc[i%row_t::vectors].fetch(y + 8*i); }
#define NV_GETY(i) if (i < row_t::vectors) { yc[i%row_t::vectors].get(l >> 5); }
#define NV_ADDROW(r) sum[r] += xc[r].dot(part, yc);
#if NV_AHEAD
    const int step = row_t::bytes*row_t::blocks, pieces = step > 1024 ? 2 : 1;
    device const char * ahead = x - row_t::bytes*ib + NV_AHEAD*step + (l*(step/pieces)/32 & ~3);
    uint seen = 0;
#define NV_TOUCH(r) t[r] = *(device const uint *) (ahead + r*row); if (pieces > 1) t[4 + r] = *(device const uint *) (ahead + r*row + step/2);
#endif
    for (; ib < nb; ib += row_t::blocks) {
        row_t xc[NV_ROWS];
#if NV_AHEAD
        uint t[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        if (ib - l/parts + (NV_AHEAD + 1)*row_t::blocks <= nb) {
            NV_EACH4(NV_TOUCH)
        }
        ahead += step;
#endif
        nv_16 yc[row_t::vectors];
        NV_EACH4(NV_FETCHX)
        NV_EACH4(NV_FETCHY)
        NV_EACH4(NV_GETY)
        NV_EACH4(NV_ADDROW)
#if NV_AHEAD
        seen |= t[0] | t[1] | t[2] | t[3] | t[4] | t[5] | t[6] | t[7];
#endif
        x += row_t::bytes*row_t::blocks;
        y += row_t::weights/4*row_t::blocks;
    }
#if NV_AHEAD
    sum[0] += float(seen & uint(l >> 5)); // 0, but the compiler doesn't know, or it would leave the loads out
#endif
    nv_store(sum, l, first_row, args.ne01, (device float *) dst + (ulong) im*args.ne0*args.ne1 + (ulong) r1*args.ne0);
}

typedef decltype(kernel_mul_mv_windfall<nv_row_q4_K>) mul_mv_windfall_t;
template [[host_name("kernel_mul_mv_q4_K_f32_windfall")]] kernel mul_mv_windfall_t kernel_mul_mv_windfall<nv_row_q4_K>;
template [[host_name("kernel_mul_mv_q6_K_f32_windfall")]] kernel mul_mv_windfall_t kernel_mul_mv_windfall<nv_row_q6_K>;
template [[host_name("kernel_mul_mv_q8_0_f32_windfall")]] kernel mul_mv_windfall_t kernel_mul_mv_windfall<nv_row_q8_0>;
#endif // GGML_METAL_NVIDIA
