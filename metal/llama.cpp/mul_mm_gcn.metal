// SPDX-License-Identifier: MIT
// mul_mm_gcn: ggml's matrix multiplication (src0 quantized, src1 float) for GCN's 64-lane waves, in place of the
// simdgroup_matrix kernels Apple's GPUs want. The threadgroup unpacks a BM x BK tile of src0 and a BN x BK tile of src1
// into threadgroup memory as floats, k first, so that each thread's TM rows and TN columns are neighbours there; each
// thread then keeps its own TM x TN sums in registers, one multiply-add per sum and k. BM * BN = NT * TM * TN.
#include <metal_stdlib>
using namespace metal;

#ifndef BM // ggml_metal_library_get_pipeline_mul_mm has BM, BN and NT too
#ifndef MUL_MM_GCN_BM
#define MUL_MM_GCN_BM 128
#endif
#define BM MUL_MM_GCN_BM
#define BN 64
#define BK 16
#define NT BM
#define TM 8
#define TN 8
#endif
#define UNROLL _Pragma("clang loop unroll(full)") for

struct mm_args { // ggml_metal_kargs_mul_mm
    int ne00, ne02;
    ulong nb01, nb02, nb03;
    int ne12;
    ulong nb10, nb11, nb12, nb13;
    int ne0, ne1;
    short r2, r3;
};

// Blocks of q6_K and q8_0 can start 2 bytes off a multiple of 4. AMD's cards read words from there, Nvidia's stop.
#ifdef MUL_MM_GCN_ALIGNED
static inline uint word(device const uint *q, int i) {
    device const ushort *h = (device const ushort *)q + 2 * i;
    return h[0] | uint(h[1]) << 16;
}
#else
static inline uint word(device const uint *q, int i) { return q[i]; }
#endif

// One thread's share of a row's BK values: VA of them from k0 on, in the block at p
#define VA (BM * BK / NT)
#define VB (BN * BK / NT)

struct q4_K {
    enum { BYTES = 144 };
    uint w0, s0, s1, s2;
    void head(device const uchar *p) {
        device const uint *w = (device const uint *)p;
        w0 = w[0], s0 = w[1], s1 = w[2], s2 = w[3];
    }
    void fetch(device const uchar *p, uint k, thread uint *x) { // k: 0..255, a multiple of VA
        device const uint *q = (device const uint *)(p + 16 + 32 * (k / 64) + k % 32);
        UNROLL (int i = 0; i < VA / 4; i++) x[i] = q[i];
    }
    void unpack(thread const uint *w, uint k, thread float *v) {
        const uint j = k / 32, b = 8 * (j & 3);
        const uint lo = (j < 4 ? s0 : s1) >> b, hi = s2 >> b; // scales[j], scales[j + 4 if j >= 4]
        const uint mn = s1 >> b;
        const uint sc = j < 4 ? lo & 63 : (hi & 15) | ((s0 >> b & 0xc0) >> 2);
        const uint ml = j < 4 ? mn & 63 : (hi >> 4 & 15) | ((s1 >> b & 0xc0) >> 2);
        const float2 d = float2(as_type<half2>(w0));
        const float dl = d.x * float(sc), m = d.y * float(ml);
        UNROLL (int i = 0; i < VA / 4; i++) {
            const uint x = (w[i] >> (j & 1 ? 4 : 0)) & 0x0f0f0f0f;
            UNROLL (int n = 0; n < 4; n++) v[4 * i + n] = dl * float((x >> 8 * n) & 0xff) - m;
        }
    }
};

struct q6_K {
    enum { BYTES = 210 };
    float d;
    void head(device const uchar *p) { d = float(*(device const half *)(p + 208)); }
    // ql[128], qh[64], scales[16]: 128 values share 64 bytes of ql (32 low nibbles, then high) and 32 of qh
    void fetch(device const uchar *p, uint k, thread uint *x) {
        const uint g = k / 128, r = k % 128, col = r % 32, row = r / 32;
        device const uint *l = (device const uint *)(p + 64 * g + 32 * (row & 1) + col);
        device const uint *h = (device const uint *)(p + 128 + 32 * g + col);
        UNROLL (int i = 0; i < VA / 4; i++)
            x[i] = ((word(l, i) >> (row & 2 ? 4 : 0)) & 0x0f0f0f0f) | (((word(h, i) >> 2 * row) & 0x03030303) << 4);
        x[VA / 4] = uint(int(*(device const char *)(p + 192 + k / 16)));
    }
    void unpack(thread const uint *x, uint k, thread float *v) {
        const float s = d * float(int(x[VA / 4])), m = 32.0f * s;
        UNROLL (int i = 0; i < VA / 4; i++) UNROLL (int n = 0; n < 4; n++) v[4 * i + n] = s * float((x[i] >> 8 * n) & 0xff) - m;
    }
};

struct q8_0 {
    enum { BYTES = 272 }; // 8 blocks of 32 values, 34 bytes each
    void head(device const uchar *) {}
    void fetch(device const uchar *p, uint k, thread uint *x) {
        p += 34 * (k / 32);
        device const uint *q = (device const uint *)(p + 2 + k % 32);
        UNROLL (int i = 0; i < VA / 4; i++) x[i] = word(q, i) ^ 0x80808080;
        x[VA / 4] = uint(*(device const ushort *)p);
    }
    void unpack(thread const uint *x, uint k, thread float *v) {
        const float d = as_type<half2>(x[VA / 4]).x, m = 128.0f * d;
        UNROLL (int i = 0; i < VA / 4; i++) UNROLL (int n = 0; n < 4; n++) v[4 * i + n] = d * float((x[i] >> 8 * n) & 0xff) - m;
    }
};

// The sums, and all that touches them, are written out: Metal's compiler leaves some of these loops rolled whatever the
// pragma says, and an array indexed at run time costs the card a branch per access.
#if TM == 4
#define ROWS(X, j) X(j, 0)
#elif TM == 8
#define ROWS(X, j) X(j, 0) X(j, 1)
#elif TM == 16
#define ROWS(X, j) X(j, 0) X(j, 1) X(j, 2) X(j, 3)
#endif
#define SUMS4(X, j) ROWS(X, j) ROWS(X, j + 1) ROWS(X, j + 2) ROWS(X, j + 3)
#if TN == 4
#define SUMS(X) SUMS4(X, 0)
#elif TN == 8
#define SUMS(X) SUMS4(X, 0) SUMS4(X, 4)
#endif
typedef float4 acc_t[TN][TM / 4];

// One value of k: adds src0's TM rows times src1's TN columns to the thread's sums
static inline __attribute__((always_inline)) void step1(thread acc_t &acc, threadgroup const float *a, threadgroup const float *b) {
    float4 va[4], vb[2];
#define LOADA(j, i) va[i] = *(threadgroup const float4 *)(a + 4 * (i));
    ROWS(LOADA, 0)
    vb[0] = *(threadgroup const float4 *)b;
#if TN == 8
    vb[1] = *(threadgroup const float4 *)(b + 4);
#endif
#define MADD(j, i) acc[j][i] += va[i] * vb[(j) / 4][(j) % 4];
    SUMS(MADD)
}

static inline __attribute__((always_inline)) void step(thread acc_t &acc, threadgroup const float *a, threadgroup const float *b) {
    step1(acc, a, b);
    step1(acc, a + BM, b + BN);
    step1(acc, a + 2 * BM, b + 2 * BN);
    step1(acc, a + 3 * BM, b + 3 * BN);
}

// This thread's VB values of src1, 4 at a time
#define FETCH1(i) nb[i] = float4(*(device const packed_float4 *)(y + 4 * (i)));
#define PUT4(i) sb[(kb + 4 * (i)) * BN + lb] = vb[i].x; sb[(kb + 4 * (i) + 1) * BN + lb] = vb[i].y; \
    sb[(kb + 4 * (i) + 2) * BN + lb] = vb[i].z; sb[(kb + 4 * (i) + 3) * BN + lb] = vb[i].w;
#if VB == 4
#define FETCHB FETCH1(0)
#define PUTB PUT4(0)
#elif VB == 8
#define FETCHB FETCH1(0) FETCH1(1)
#define PUTB PUT4(0) PUT4(1)
#elif VB == 16
#define FETCHB FETCH1(0) FETCH1(1) FETCH1(2) FETCH1(3)
#define PUTB PUT4(0) PUT4(1) PUT4(2) PUT4(3)
#endif

template <typename Q>
kernel void kernel_mul_mm_gcn(constant mm_args &args [[buffer(0)]], device const uchar *src0 [[buffer(1)]],
                       device const uchar *src1 [[buffer(2)]], device float *dst [[buffer(3)]],
                       uint3 tg [[threadgroup_position_in_grid]], uint ti [[thread_index_in_threadgroup]]) {
    threadgroup float sa[BK * BM], sb[BK * BN];
    const uint t = ti;
    const int im = int(tg.z), r0 = int(tg.y) * BM, r1 = int(tg.x) * BN;
    const int i12 = im % args.ne12, i13 = im / args.ne12;
    const uint la = t % BM, lb = t % BN;                     // the src0 row and src1 row this thread unpacks
    const uint ka = t / BM * VA, kb = t / BN * VB;           // from which k in the tile
    const int ra = min(r0 + int(la), args.ne0 - 1), rb = min(r1 + int(lb), args.ne1 - 1);
    device const uchar *x = src0 + args.nb01 * ulong(ra) + args.nb02 * ulong(i12 / args.r2) + args.nb03 * ulong(i13 / args.r3);
    device const float *y = (device const float *)(src1 + args.nb11 * ulong(rb) + args.nb12 * ulong(i12) + args.nb13 * ulong(i13)) + kb;
    const uint ta = t % (BM / TM) * TM, tb = t / (BM / TM) * TN;

    acc_t acc;
#define ZERO(j, i) acc[j][i] = 0.0f;
    SUMS(ZERO)
    // Each step's data is fetched while the step before it is computed, so that its latency is hidden.
    Q q, qn;
    uint xa[VA / 4 + 1], na[VA / 4 + 1];
    float4 vb[4], nb[4];
    qn.head(x);
    qn.fetch(x, ka, na);
    FETCHB
    for (int k = 0; k < args.ne00; k += BK) {
        const uint kb256 = uint(k) % 256;
        q = qn;
        UNROLL (int i = 0; i < VA / 4 + 1; i++) xa[i] = na[i];
        vb[0] = nb[0], vb[1] = nb[1], vb[2] = nb[2], vb[3] = nb[3];
        float va[VA];
        q.unpack(xa, kb256 + ka, va);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        UNROLL (int i = 0; i < VA; i++) sa[(ka + i) * BM + la] = va[i];
        PUTB
        threadgroup_barrier(mem_flags::mem_threadgroup);
        y += BK;
        if (k + BK < args.ne00) {
            if (kb256 + BK == 256) {
                x += Q::BYTES;
                qn.head(x);
            }
            qn.fetch(x, (kb256 + BK) % 256 + ka, na);
            FETCHB
        }
        // by hand: Metal's compiler leaves this loop rolled, whatever the pragma says
        step(acc, sa + ta, sb + tb);
        step(acc, sa + ta + 4 * BM, sb + tb + 4 * BN);
#if BK > 8
        step(acc, sa + ta + 8 * BM, sb + tb + 8 * BN);
        step(acc, sa + ta + 12 * BM, sb + tb + 12 * BN);
#endif
#if BK > 16
        step(acc, sa + ta + 16 * BM, sb + tb + 16 * BN);
        step(acc, sa + ta + 20 * BM, sb + tb + 20 * BN);
        step(acc, sa + ta + 24 * BM, sb + tb + 24 * BN);
        step(acc, sa + ta + 28 * BM, sb + tb + 28 * BN);
#endif
    }
    device float *out = dst + ulong(im) * ulong(args.ne1) * ulong(args.ne0);
    out += ulong(r1 + tb) * ulong(args.ne0) + r0 + ta;
    if (r0 + ta + TM <= args.ne0 && r1 + tb + TN <= args.ne1) {
#define STORE(j, i) *(device packed_float4 *)(out + ulong(j) * ulong(args.ne0) + 4 * (i)) = acc[j][i];
        SUMS(STORE)
    } else { // the matrix's edge
#define STORE1(j, i, n) if (r0 + ta + 4 * (i) + n < args.ne0) out[ulong(j) * ulong(args.ne0) + 4 * (i) + n] = acc[j][i][n];
#define STOREE(j, i) if (r1 + tb + j < args.ne1) { STORE1(j, i, 0) STORE1(j, i, 1) STORE1(j, i, 2) STORE1(j, i, 3) }
        SUMS(STOREE)
    }
}

typedef decltype(kernel_mul_mm_gcn<q4_K>) mm_t;
template [[host_name("kernel_mul_mm_gcn_q4_K_f32")]] kernel mm_t kernel_mul_mm_gcn<q4_K>;
template [[host_name("kernel_mul_mm_gcn_q6_K_f32")]] kernel mm_t kernel_mul_mm_gcn<q6_K>;
template [[host_name("kernel_mul_mm_gcn_q8_0_f32")]] kernel mm_t kernel_mul_mm_gcn<q8_0>;

// mul_mv_gcn: the same matrices times one column at a time, for generation. Each thread takes 32 weights of a block (16 of
// q8_0) from ROWS rows as whole words, since AMD's cards turn any byte of a word into a float in one instruction. HOW is 0,
// 1 to read only words at multiples of 4, or 2 to do that and leave out the arithmetic (wrong results; how fast is reading?).
struct mv_args { // ggml_metal_kargs_mul_mv
    int ne00, ne01, ne02;
    ulong nb00, nb01, nb02, nb03;
    int ne10, ne11, ne12;
    ulong nb10, nb11, nb12, nb13;
    int ne0, ne1, nr0;
    short r2, r3;
};

static inline float dot_bytes(uint w, float4 v) { return dot(float4(as_type<uchar4>(w)), v); }
static inline float sum4(float4 v) { return v.x + v.y + v.z + v.w; }

// N words from offset at of the block at p. odd is ~0 if they start 2 bytes after a multiple of 4, or else 0
template<int N, int HOW>
struct mv_words {
    uint w[N];
    mv_words(device const uchar *p, int at, uint odd) {
        if (HOW) {
            device const uint *q = (device const uint *)(p + at - int(odd & 2));
            uint u[N + 1];
            UNROLL (int i = 0; i <= N; i++) u[i] = q[i];
            UNROLL (int i = 0; i < N; i++) w[i] = (u[i] & ~odd) | ((u[i] >> 16 | u[i + 1] << 16) & odd);
        } else {
            UNROLL (int i = 0; i < N; i++) w[i] = word((device const uint *)(p + at), i);
        }
    }
};

template<int HOW>
struct mv_q4_K {
    enum { BLOCK = 256, BYTES = 144, LANES = 8 };
    float4 v[8];
    float lo, hi; // sums of v
    void column(device const float *y, int t) {
        device const packed_float4 *p = (device const packed_float4 *)(y + 64 * (t / 2) + 16 * (t & 1));
        UNROLL (int i = 0; i < 4; i++) v[i] = p[i], v[i + 4] = p[i + 8];
        lo = sum4(v[0]) + sum4(v[1]) + sum4(v[2]) + sum4(v[3]);
        hi = sum4(v[4]) + sum4(v[5]) + sum4(v[6]) + sum4(v[7]);
    }
    float row(device const uchar *p, int t, uint) const {
        device const uint *w = (device const uint *)p, *q = w + 4 + 8 * (t / 2) + 4 * (t & 1);
        const uint w0 = w[0], s0 = w[1], s1 = w[2], s2 = w[3], shift = 16 * (t / 2 & 1);
        if (HOW == 2) return float(w0 ^ s0 ^ s1 ^ s2 ^ q[0] ^ q[1] ^ q[2] ^ q[3]) + lo + hi;
        const uint sc = (t < 4 ? s0 : (s2 & 0x0f0f0f0f) | (s0 & 0xc0c0c0c0) >> 2) >> shift;
        const uint mn = (t < 4 ? s1 : (s2 >> 4 & 0x0f0f0f0f) | (s1 & 0xc0c0c0c0) >> 2) >> shift;
        float a = 0, b = 0;
        UNROLL (int i = 0; i < 4; i++) {
            const uint x = word(q, i);
            a += dot_bytes(x & 0x0f0f0f0f, v[i]);
            b += dot_bytes(x >> 4 & 0x0f0f0f0f, v[i + 4]);
        }
        const half2 d = as_type<half2>(w0);
        return float(d.x) * (a * float(sc & 63) + b * float(sc >> 8 & 63)) - float(d.y) * (lo * float(mn & 63) + hi * float(mn >> 8 & 63));
    }
};

template<int HOW>
struct mv_q6_K {
    enum { BLOCK = 256, BYTES = 210, LANES = 8 };
    float4 v[8], sums;
    void column(device const float *y, int t) {
        device const packed_float4 *p = (device const packed_float4 *)(y + 128 * (t / 4) + 8 * (t & 3));
        UNROLL (int k = 0; k < 4; k++) {
            v[2 * k] = p[8 * k], v[2 * k + 1] = p[8 * k + 1];
            sums[k] = 32 * (sum4(v[2 * k]) + sum4(v[2 * k + 1])); // the weights are stored with 32 added
        }
    }
    float row(device const uchar *p, int t, uint odd) const {
        const int half1 = t / 4, i = t & 3;
        const mv_words<2, HOW> l(p, 64 * half1 + 8 * i, odd), m(p, 64 * half1 + 8 * i + 32, odd), h(p, 128 + 32 * half1 + 8 * i, odd);
        const mv_words<2, HOW> s(p, 192 + 8 * half1, odd);
        const float d = float(*(device const half *)(p + 208));
        if (HOW == 2) return float(l.w[0] ^ l.w[1] ^ m.w[0] ^ m.w[1] ^ h.w[0] ^ h.w[1] ^ s.w[0] ^ s.w[1]) + d + sum4(sums);
        float4 a = -sums;
        UNROLL (int j = 0; j < 2; j++) {
            const uint l0 = l.w[j], l1 = m.w[j], x = h.w[j];
            a[0] += dot_bytes((l0 & 0x0f0f0f0f) | (x & 0x03030303) << 4, v[j]);
            a[1] += dot_bytes((l1 & 0x0f0f0f0f) | (x << 2 & 0x30303030), v[2 + j]);
            a[2] += dot_bytes((l0 >> 4 & 0x0f0f0f0f) | (x & 0x30303030), v[4 + j]);
            a[3] += dot_bytes((l1 >> 4 & 0x0f0f0f0f) | (x >> 2 & 0x30303030), v[6 + j]);
        }
        const int up = 24 - 8 * (i / 2), up2 = up - 16; // the scale's signed byte, at the top of a word
        const int s0 = int(s.w[0]), s1 = int(s.w[1]);
        return d * (a[0] * float(s0 << up >> 24) + a[1] * float(s0 << up2 >> 24) + a[2] * float(s1 << up >> 24) + a[3] * float(s1 << up2 >> 24));
    }
};

template<int HOW>
struct mv_q8_0 {
    enum { BLOCK = 32, BYTES = 34, LANES = 2 };
    float4 v[4];
    float sum;
    void column(device const float *y, int t) {
        device const packed_float4 *p = (device const packed_float4 *)(y + 16 * t);
        UNROLL (int i = 0; i < 4; i++) v[i] = p[i];
        sum = 128 * (sum4(v[0]) + sum4(v[1]) + sum4(v[2]) + sum4(v[3]));
    }
    float row(device const uchar *p, int t, uint odd) const {
        const mv_words<4, HOW> q(p, 2 + 16 * t, ~odd);
        const float d = float(*(device const half *)p);
        if (HOW == 2) return float(q.w[0] ^ q.w[1] ^ q.w[2] ^ q.w[3]) + d + sum;
        float a = -sum;
        UNROLL (int i = 0; i < 4; i++) a += dot_bytes(q.w[i] ^ 0x80808080, v[i]); // signed bytes, with 128 added
        return d * a;
    }
};

template<typename Q, int ROWS>
kernel void kernel_mul_mv_gcn(
        constant mv_args & args,
        device const uchar * src0,
        device const uchar * src1,
        device       float * dst,
        uint3  tg[[threadgroup_position_in_grid]],
        ushort lane[[thread_index_in_simdgroup]],
        ushort sg[[simdgroup_index_in_threadgroup]],
        ushort nsg[[simdgroups_per_threadgroup]]) {
    const int first = (tg.x * nsg + sg) * ROWS, r1 = tg.y, im = tg.z, i12 = im % args.ne12, i13 = im / args.ne12;
    const int blocks = args.ne00 / Q::BLOCK, step = 32 / Q::LANES, t = lane % Q::LANES, b0 = lane / Q::LANES;
    const ulong m = ulong(i12 / args.r2) * args.nb02 + ulong(i13 / args.r3) * args.nb03;
    device const float *y = (device const float *)(src1 + ulong(r1) * args.nb11 + ulong(i12) * args.nb12 + ulong(i13) * args.nb13);
    ulong x[ROWS];
    uint odd[ROWS]; // of the blocks: see mv_words
    float sum[ROWS];
    UNROLL (int r = 0; r < ROWS; r++) {
        x[r] = m + ulong(min(first + r, args.ne01 - 1)) * args.nb01;
        odd[r] = -((uint(x[r]) + b0 * Q::BYTES) >> 1 & 1); // step is a multiple of 4
        sum[r] = 0;
    }
    for (int b = b0; b < blocks; b += step) {
        Q q;
        q.column(y + b * Q::BLOCK, t);
        UNROLL (int r = 0; r < ROWS; r++) sum[r] += q.row(src0 + x[r] + b * Q::BYTES, t, odd[r]);
    }
    device float *out = dst + ulong(im) * ulong(args.ne0) * ulong(args.ne1) + ulong(r1) * ulong(args.ne0) + first;
    UNROLL (int r = 0; r < ROWS; r++) {
        const float s = simd_sum(sum[r]);
        if (lane == 0 && first + r < args.ne0) out[r] = s;
    }
}

typedef decltype(kernel_mul_mv_gcn<mv_q4_K<0>, 4>) mv_t;
#define MV_ROWS(type, how, rows) template [[host_name("kernel_mul_mv_gcn_" #type "_f32_" #rows "_" #how)]] kernel mv_t kernel_mul_mv_gcn<mv_##type<how>, rows>;
#define MV(type, how) MV_ROWS(type, how, 2) MV_ROWS(type, how, 4) MV_ROWS(type, how, 8)
MV(q4_K, 0) MV(q4_K, 2) MV(q6_K, 0) MV(q6_K, 1) MV(q6_K, 2) MV(q8_0, 0) MV(q8_0, 1) MV(q8_0, 2)
