// SPDX-License-Identifier: MIT
// Tuned Apple Silicon Metal 4 compute kernels for libkiln_apple.
// Targets Apple M5 Pro (MTLGPUFamilyApple10 / MTLGPUFamilyMetal4):
//   - M=1 Decode GEMV: 4-row/simdgroup register-reused coalesced SIMD kernels
//   - M>=8 Prefill GEMM: 64x64x64 Metal 4 mpp::tensor_ops::matmul2d (Neural Accelerators)
//                        + simdgroup_matrix_multiply_accumulate path
//   - FlashDecoding Split-KV GQA Attention: OSCAR2 (INT2), TQ2_QJL, TQ3_QJL
// 100% SIP-safe standard MSL 4.0.

#include <metal_stdlib>
#include <metal_simdgroup_matrix>
#include <metal_tensor>
#include <MetalPerformancePrimitives/MetalPerformancePrimitives.h>

using namespace metal;
using namespace mpp::tensor_ops;

// ============================================================================
// Common Constants & Inline Helpers
// ============================================================================

constant float K_TQ_C2[4] = {
    -1.510418f, -0.452780f, 0.452780f, 1.510418f
};
constant float K_TQ_B2[3] = {
    -0.981599f, 0.0f, 0.981599f
};
constant float K_TQ_C3[8] = {
    -2.151946f, -1.343909f, -0.756005f, -0.245094f,
     0.245094f,  0.756005f,  1.343909f,  2.151946f
};
constant float K_TQ_B3[7] = {
    -1.747927f, -1.049957f, -0.500550f, 0.0f,
     0.500550f,  1.049957f,  1.747927f
};

constant float KILN_TQ_SQRT_PI_OVER_2 = 1.2533141373155002512f;

static inline ulong splitmix64(ulong x) {
    x += 0x9e3779b97f4a7c15UL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9UL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebUL;
    return x ^ (x >> 31);
}

static inline float read_fp16_le(device const uchar* p) {
    ushort bits = *(device const ushort*)p;
    return float(as_type<half>(bits));
}

static inline void write_fp16_le(device uchar* p, float v) {
    ushort bits = as_type<ushort>(half(v));
    p[0] = uchar(bits & 0xFFu);
    p[1] = uchar((bits >> 8) & 0xFFu);
}

static inline uint qtip_r2_state_from_prev(uint prev, uint mask) {
    uint st = (prev >> 20) & 3u;
    st = (st << 2) | ((prev >> 22) & 3u);
    st = (st << 2) | ((prev >> 24) & 3u);
    st = (st << 2) | ((prev >> 26) & 3u);
    st = (st << 2) | ((prev >> 28) & 3u);
    st = (st << 2) | ((prev >> 30) & 3u);
    return st & mask;
}

static inline uint qtip_r4_state_from_prev(uint prev, uint mask) {
    uint st = (prev >> 20) & 0xFu;
    st = (st << 4) | ((prev >> 24) & 0xFu);
    st = (st << 4) | ((prev >> 28) & 0xFu);
    return st & mask;
}

// ============================================================================
// 1. Batched Fast Walsh-Hadamard Transform (FWHT-128 & FWHT-256)
// ============================================================================

struct FwhtParams {
    uint M;
    uint K;
    uint qk;
    uint _pad;
};

kernel void fwht_128_f32(
    device const float* x [[buffer(0)]],
    device float*       y [[buffer(1)]],
    constant FwhtParams& p [[buffer(2)]],
    uint tid  [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float sm[128];
    const ulong base = ulong(tgid.y) * ulong(p.K) + ulong(tgid.x) * 128UL;
    sm[tid] = x[base + tid];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint len = 1u; len < 128u; len <<= 1u) {
        uint partner = tid ^ len;
        float a = sm[tid];
        float b = sm[partner];
        threadgroup_barrier(mem_flags::mem_threadgroup);
        sm[tid] = (tid < partner) ? (a + b) : (b - a);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    y[base + tid] = sm[tid] * 0.08838834764831844f;
}

kernel void fwht_256_f32(
    device const float* x [[buffer(0)]],
    device float*       y [[buffer(1)]],
    constant FwhtParams& p [[buffer(2)]],
    uint tid  [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float sm[256];
    const ulong base = ulong(tgid.y) * ulong(p.K) + ulong(tgid.x) * 256UL;
    sm[tid]       = x[base + tid];
    sm[tid + 128] = x[base + tid + 128];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint len = 1u; len < 256u; len <<= 1u) {
        uint i0 = tid,        p0 = i0 ^ len;
        uint i1 = tid + 128u, p1 = i1 ^ len;
        float a0 = sm[i0], b0 = sm[p0];
        float a1 = sm[i1], b1 = sm[p1];
        threadgroup_barrier(mem_flags::mem_threadgroup);
        sm[i0] = (i0 < p0) ? (a0 + b0) : (b0 - a0);
        sm[i1] = (i1 < p1) ? (a1 + b1) : (b1 - a1);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    y[base + tid]       = sm[tid]       * 0.0625f;
    y[base + tid + 128] = sm[tid + 128] * 0.0625f;
}

// ============================================================================
// 2. PQ4_1 (QK=128, 66 B/block = 4.125 bpw) — Tuned 4-Row GEMV + 64x64x64 MPP
// ============================================================================

struct MatmulParams {
    uint M;
    uint N;
    uint K;
    uint group_size;
    uint R;
    uint L;
    uint _pad0;
    uint _pad1;
};

// 4 simdgroups (128 threads), 4 output rows/simdgroup = 16 rows/TG.
// Each lane loads 1 ushort (2 bytes = 4 nibbles) from contiguous qs[2*lane..2*lane+1]
// -> 64 bytes/simdgroup = single coalesced cacheline transaction per block per row!
kernel void pq4_1_gemv_f32(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint tgid  [[threadgroup_position_in_grid]])
{
    const uint row_base = tgid * 16u + sg * 4u;
    if (row_base >= p.N) return;

    const uint n_blocks = p.K >> 7;
    const ulong row_bytes = ulong(n_blocks) * 66UL;

    const bool v1 = (row_base + 1u < p.N);
    const bool v2 = (row_base + 2u < p.N);
    const bool v3 = (row_base + 3u < p.N);

    device const uchar* r0 = w_pq4 + ulong(row_base) * row_bytes;
    device const uchar* r1 = v1 ? (r0 + row_bytes) : r0;
    device const uchar* r2 = v2 ? (r0 + row_bytes * 2UL) : r0;
    device const uchar* r3 = v3 ? (r0 + row_bytes * 3UL) : r0;

    float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;
    const uint j2 = lane << 1;

    // Unroll 2 blocks (256 weights) per iteration to hide scale/load latency
    uint ib = 0u;
    for (; ib + 1u < n_blocks; ib += 2u) {
        #pragma unroll
        for (uint u = 0u; u < 2u; ++u) {
            const uint bidx   = ib + u;
            const ulong boff  = ulong(bidx) * 66UL;
            const uint k_base = bidx << 7;
            const float2 xl = *(device const float2*)(x_rot + k_base + j2);
            const float2 xh = *(device const float2*)(x_rot + k_base + 64u + j2);
            {
                device const uchar* b = r0 + boff;
                const float dr = read_fp16_le(b);
                const ushort q2 = *(device const ushort*)(b + 2u + j2);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc0 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                           fma(float(int(qb & 0xFu) - 8), xl.y,
                           fma(float(int(qa >> 4)   - 8), xh.x,
                               float(int(qb >> 4)   - 8) * xh.y))), dr, acc0);
            }
            if (v1) {
                device const uchar* b = r1 + boff;
                const float dr = read_fp16_le(b);
                const ushort q2 = *(device const ushort*)(b + 2u + j2);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc1 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                           fma(float(int(qb & 0xFu) - 8), xl.y,
                           fma(float(int(qa >> 4)   - 8), xh.x,
                               float(int(qb >> 4)   - 8) * xh.y))), dr, acc1);
            }
            if (v2) {
                device const uchar* b = r2 + boff;
                const float dr = read_fp16_le(b);
                const ushort q2 = *(device const ushort*)(b + 2u + j2);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc2 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                           fma(float(int(qb & 0xFu) - 8), xl.y,
                           fma(float(int(qa >> 4)   - 8), xh.x,
                               float(int(qb >> 4)   - 8) * xh.y))), dr, acc2);
            }
            if (v3) {
                device const uchar* b = r3 + boff;
                const float dr = read_fp16_le(b);
                const ushort q2 = *(device const ushort*)(b + 2u + j2);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc3 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                           fma(float(int(qb & 0xFu) - 8), xl.y,
                           fma(float(int(qa >> 4)   - 8), xh.x,
                               float(int(qb >> 4)   - 8) * xh.y))), dr, acc3);
            }
        }
    }
    for (; ib < n_blocks; ++ib) {
        const ulong boff  = ulong(ib) * 66UL;
        const uint k_base = ib << 7;
        const float2 xl = *(device const float2*)(x_rot + k_base + j2);
        const float2 xh = *(device const float2*)(x_rot + k_base + 64u + j2);
        {
            device const uchar* b = r0 + boff;
            const float dr = read_fp16_le(b);
            const ushort q2 = *(device const ushort*)(b + 2u + j2);
            const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
            acc0 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                       fma(float(int(qb & 0xFu) - 8), xl.y,
                       fma(float(int(qa >> 4)   - 8), xh.x,
                           float(int(qb >> 4)   - 8) * xh.y))), dr, acc0);
        }
        if (v1) {
            device const uchar* b = r1 + boff;
            const float dr = read_fp16_le(b);
            const ushort q2 = *(device const ushort*)(b + 2u + j2);
            const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
            acc1 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                       fma(float(int(qb & 0xFu) - 8), xl.y,
                       fma(float(int(qa >> 4)   - 8), xh.x,
                           float(int(qb >> 4)   - 8) * xh.y))), dr, acc1);
        }
        if (v2) {
            device const uchar* b = r2 + boff;
            const float dr = read_fp16_le(b);
            const ushort q2 = *(device const ushort*)(b + 2u + j2);
            const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
            acc2 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                       fma(float(int(qb & 0xFu) - 8), xl.y,
                       fma(float(int(qa >> 4)   - 8), xh.x,
                           float(int(qb >> 4)   - 8) * xh.y))), dr, acc2);
        }
        if (v3) {
            device const uchar* b = r3 + boff;
            const float dr = read_fp16_le(b);
            const ushort q2 = *(device const ushort*)(b + 2u + j2);
            const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
            acc3 = fma(fma(float(int(qa & 0xFu) - 8), xl.x,
                       fma(float(int(qb & 0xFu) - 8), xl.y,
                       fma(float(int(qa >> 4)   - 8), xh.x,
                           float(int(qb >> 4)   - 8) * xh.y))), dr, acc3);
        }
    }

    acc0 = simd_sum(acc0);
    if (v1) acc1 = simd_sum(acc1);
    if (v2) acc2 = simd_sum(acc2);
    if (v3) acc3 = simd_sum(acc3);

    if (lane == 0u) {
        y[row_base + 0u] = acc0;
        if (v1) y[row_base + 1u] = acc1;
        if (v2) y[row_base + 2u] = acc2;
        if (v3) y[row_base + 3u] = acc3;
    }
}

// M>=8 Prefill GEMM: High-occupancy 64x64x32 Metal 4 mpp::tensor_ops::matmul2d (8 KiB TG mem!)
kernel void pq4_1_gemm_mpp(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup half sX[64 * 32]; // 4 KiB
    threadgroup half sW[64 * 32]; // 4 KiB -> total 8 KiB (max occupancy on M5 Pro!)

    const uint m0 = tgid.y * 64u;
    const uint n0 = tgid.x * 64u;
    const uint n_blocks = p.K >> 7;
    const ulong row_bytes = ulong(n_blocks) * 66UL;

    auto tX = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sX, extents<int32_t, 32, 64>());
    auto tW = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sW, extents<int32_t, 32, 64>());

    constexpr auto desc = matmul2d_descriptor(
        64, 64, 32, false, true, false, matmul2d_descriptor::mode::multiply_accumulate);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto c_tile = op.get_destination_cooperative_tensor<decltype(tX), decltype(tW), float>();
    for (ushort i = 0; i < c_tile.get_capacity(); ++i) {
        if (c_tile.is_valid_element(i)) c_tile[i] = 0.0f;
    }

    const uint r_local = tid >> 1;
    const uint c_base  = (tid & 1u) * 16u;

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r_local;
        threadgroup half4* dst_x4 = (threadgroup half4*)(sX + r_local * 32u + c_base);
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x_rot + ulong(gm) * ulong(p.K) + ulong(k0 + c_base));
            dst_x4[0] = half4(xp4[0]); dst_x4[1] = half4(xp4[1]);
            dst_x4[2] = half4(xp4[2]); dst_x4[3] = half4(xp4[3]);
        } else {
            dst_x4[0] = half4(0.0h); dst_x4[1] = half4(0.0h);
            dst_x4[2] = half4(0.0h); dst_x4[3] = half4(0.0h);
        }

        const uint gn  = n0 + r_local;
        const uint blk = k0 >> 7;
        const uint sub = (k0 & 127u) + c_base;
        threadgroup half4* dst_w4 = (threadgroup half4*)(sW + r_local * 32u + c_base);
        if (gn < p.N) {
            device const uchar* bp = w_pq4 + ulong(gn) * row_bytes + ulong(blk) * 66UL;
            const half dr = as_type<half>(*(device const ushort*)bp);
            if (sub < 64u) {
                device const ushort* qp2 = (device const ushort*)(bp + 2u + sub);
                #pragma unroll
                for (uint j = 0u; j < 4u; ++j) {
                    uint w4 = uint(qp2[j * 2u]) | (uint(qp2[j * 2u + 1u]) << 16);
                    dst_w4[j] = half4(float(int((w4 >>  0) & 0xFu) - 8),
                                      float(int((w4 >>  8) & 0xFu) - 8),
                                      float(int((w4 >> 16) & 0xFu) - 8),
                                      float(int((w4 >> 24) & 0xFu) - 8)) * dr;
                }
            } else {
                device const ushort* qp2 = (device const ushort*)(bp + 2u + (sub - 64u));
                #pragma unroll
                for (uint j = 0u; j < 4u; ++j) {
                    uint w4 = uint(qp2[j * 2u]) | (uint(qp2[j * 2u + 1u]) << 16);
                    dst_w4[j] = half4(float(int((w4 >>  4) & 0xFu) - 8),
                                      float(int((w4 >> 12) & 0xFu) - 8),
                                      float(int((w4 >> 20) & 0xFu) - 8),
                                      float(int((w4 >> 28) & 0xFu) - 8)) * dr;
                }
            }
        } else {
            dst_w4[0] = half4(0.0h); dst_w4[1] = half4(0.0h);
            dst_w4[2] = half4(0.0h); dst_w4[3] = half4(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        op.run(tX, tW, c_tile);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    auto tY = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        y, dextents<int32_t, 2>(int(p.N), int(p.M)));
    auto sY = tY.slice(int(n0), int(m0));
    c_tile.store(sY);
}

// simdgroup_matrix_multiply_accumulate comparison/fallback path
kernel void pq4_1_gemm_sgm(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup half sX[32 * 32];
    threadgroup half sW[32 * 32];
    threadgroup float sC[32 * 32];

    const uint m0 = tgid.y * 32u;
    const uint n0 = tgid.x * 32u;
    const uint n_blocks = p.K >> 7;
    const ulong row_bytes = ulong(n_blocks) * 66UL;

    const uint sg_m = (sg >> 1) * 16u;
    const uint sg_n = (sg & 1u) * 16u;

    simdgroup_float8x8 acc[2][2];
    for (uint i = 0; i < 2; ++i)
        for (uint j = 0; j < 2; ++j)
            acc[i][j] = make_filled_simdgroup_matrix<float, 8, 8>(0.0f);

    const uint r = tid >> 2;
    const uint c = (tid & 3u) * 8u;

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r;
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x_rot + ulong(gm) * ulong(p.K) + ulong(k0 + c));
            *(threadgroup half4*)(sX + r * 32u + c + 0u) = half4(xp4[0]);
            *(threadgroup half4*)(sX + r * 32u + c + 4u) = half4(xp4[1]);
        } else {
            *(threadgroup half4*)(sX + r * 32u + c + 0u) = half4(0.0h);
            *(threadgroup half4*)(sX + r * 32u + c + 4u) = half4(0.0h);
        }

        const uint gn = n0 + r;
        const uint blk = k0 >> 7;
        const uint sub = (k0 & 127u) + c;
        if (gn < p.N) {
            device const uchar* bp = w_pq4 + ulong(gn) * row_bytes + ulong(blk) * 66UL;
            const float dr = read_fp16_le(bp);
            if (sub < 64u) {
                device const uchar* qp = bp + 2u + sub;
                for (uint j = 0u; j < 8u; ++j)
                    sW[(c + j) * 32u + r] = half(float(int(qp[j] & 0xFu) - 8) * dr);
            } else {
                device const uchar* qp = bp + 2u + (sub - 64u);
                for (uint j = 0u; j < 8u; ++j)
                    sW[(c + j) * 32u + r] = half(float(int(qp[j] >> 4) - 8) * dr);
            }
        } else {
            for (uint j = 0u; j < 8u; ++j) sW[(c + j) * 32u + r] = half(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        for (uint ks = 0u; ks < 32u; ks += 8u) {
            simdgroup_half8x8 ma0, ma1, mb0, mb1;
            simdgroup_load(ma0, sX + (sg_m + 0u) * 32u + ks, 32);
            simdgroup_load(ma1, sX + (sg_m + 8u) * 32u + ks, 32);
            simdgroup_load(mb0, sW + ks * 32u + (sg_n + 0u), 32);
            simdgroup_load(mb1, sW + ks * 32u + (sg_n + 8u), 32);
            simdgroup_multiply_accumulate(acc[0][0], ma0, mb0, acc[0][0]);
            simdgroup_multiply_accumulate(acc[0][1], ma0, mb1, acc[0][1]);
            simdgroup_multiply_accumulate(acc[1][0], ma1, mb0, acc[1][0]);
            simdgroup_multiply_accumulate(acc[1][1], ma1, mb1, acc[1][1]);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    simdgroup_store(acc[0][0], sC + (sg_m + 0u) * 32u + (sg_n + 0u), 32);
    simdgroup_store(acc[0][1], sC + (sg_m + 0u) * 32u + (sg_n + 8u), 32);
    simdgroup_store(acc[1][0], sC + (sg_m + 8u) * 32u + (sg_n + 0u), 32);
    simdgroup_store(acc[1][1], sC + (sg_m + 8u) * 32u + (sg_n + 8u), 32);
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint idx = tid; idx < 32u * 32u; idx += 128u) {
        uint rm = idx >> 5, cn = idx & 31u;
        if (m0 + rm < p.M && n0 + cn < p.N)
            y[ulong(m0 + rm) * ulong(p.N) + ulong(n0 + cn)] = sC[idx];
    }
}

// ============================================================================
// 3. PQ4_2 (QK=256, 130 B/block = 4.0625 bpw) — Tuned 4-Row GEMV + 64x64x64 MPP
// ============================================================================

kernel void pq4_2_gemv_f32(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint tgid  [[threadgroup_position_in_grid]])
{
    const uint row_base = tgid * 16u + sg * 4u;
    if (row_base >= p.N) return;

    const uint n_blocks = p.K >> 8;
    const ulong row_bytes = ulong(n_blocks) * 130UL;
    const bool v1 = (row_base + 1u < p.N);
    const bool v2 = (row_base + 2u < p.N);
    const bool v3 = (row_base + 3u < p.N);

    device const uchar* r0 = w_pq4 + ulong(row_base) * row_bytes;
    device const uchar* r1 = v1 ? (r0 + row_bytes) : r0;
    device const uchar* r2 = v2 ? (r0 + row_bytes * 2UL) : r0;
    device const uchar* r3 = v3 ? (r0 + row_bytes * 3UL) : r0;

    float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;
    const uint j4 = lane << 2; // 0, 4, ..., 124 -> 1 uint (4 bytes = 8 nibbles) per lane!

    for (uint ib = 0u; ib < n_blocks; ++ib) {
        const ulong boff  = ulong(ib) * 130UL;
        const uint k_base = ib << 8;

        const float4 xl = *(device const float4*)(x_rot + k_base + j4);
        const float4 xh = *(device const float4*)(x_rot + k_base + 128u + j4);

        // 130-byte blocks are 2-byte aligned (NOT 4-byte aligned): use ushort loads!
        {
            device const uchar* b = r0 + boff;
            const float dr = read_fp16_le(b);
            device const ushort* qp = (device const ushort*)(b + 2u + j4);
            const uint q = uint(qp[0]) | (uint(qp[1]) << 16);
            float s = fma(float(int((q >>  0) & 0xFu) - 8), xl.x,
                      fma(float(int((q >>  8) & 0xFu) - 8), xl.y,
                      fma(float(int((q >> 16) & 0xFu) - 8), xl.z,
                      fma(float(int((q >> 24) & 0xFu) - 8), xl.w,
                      fma(float(int((q >>  4) & 0xFu) - 8), xh.x,
                      fma(float(int((q >> 12) & 0xFu) - 8), xh.y,
                      fma(float(int((q >> 20) & 0xFu) - 8), xh.z,
                          float(int((q >> 28) & 0xFu) - 8) * xh.w)))))));
            acc0 = fma(s, dr, acc0);
        }
        if (v1) {
            device const uchar* b = r1 + boff;
            const float dr = read_fp16_le(b);
            device const ushort* qp = (device const ushort*)(b + 2u + j4);
            const uint q = uint(qp[0]) | (uint(qp[1]) << 16);
            float s = fma(float(int((q >>  0) & 0xFu) - 8), xl.x,
                      fma(float(int((q >>  8) & 0xFu) - 8), xl.y,
                      fma(float(int((q >> 16) & 0xFu) - 8), xl.z,
                      fma(float(int((q >> 24) & 0xFu) - 8), xl.w,
                      fma(float(int((q >>  4) & 0xFu) - 8), xh.x,
                      fma(float(int((q >> 12) & 0xFu) - 8), xh.y,
                      fma(float(int((q >> 20) & 0xFu) - 8), xh.z,
                          float(int((q >> 28) & 0xFu) - 8) * xh.w)))))));
            acc1 = fma(s, dr, acc1);
        }
        if (v2) {
            device const uchar* b = r2 + boff;
            const float dr = read_fp16_le(b);
            device const ushort* qp = (device const ushort*)(b + 2u + j4);
            const uint q = uint(qp[0]) | (uint(qp[1]) << 16);
            float s = fma(float(int((q >>  0) & 0xFu) - 8), xl.x,
                      fma(float(int((q >>  8) & 0xFu) - 8), xl.y,
                      fma(float(int((q >> 16) & 0xFu) - 8), xl.z,
                      fma(float(int((q >> 24) & 0xFu) - 8), xl.w,
                      fma(float(int((q >>  4) & 0xFu) - 8), xh.x,
                      fma(float(int((q >> 12) & 0xFu) - 8), xh.y,
                      fma(float(int((q >> 20) & 0xFu) - 8), xh.z,
                          float(int((q >> 28) & 0xFu) - 8) * xh.w)))))));
            acc2 = fma(s, dr, acc2);
        }
        if (v3) {
            device const uchar* b = r3 + boff;
            const float dr = read_fp16_le(b);
            device const ushort* qp = (device const ushort*)(b + 2u + j4);
            const uint q = uint(qp[0]) | (uint(qp[1]) << 16);
            float s = fma(float(int((q >>  0) & 0xFu) - 8), xl.x,
                      fma(float(int((q >>  8) & 0xFu) - 8), xl.y,
                      fma(float(int((q >> 16) & 0xFu) - 8), xl.z,
                      fma(float(int((q >> 24) & 0xFu) - 8), xl.w,
                      fma(float(int((q >>  4) & 0xFu) - 8), xh.x,
                      fma(float(int((q >> 12) & 0xFu) - 8), xh.y,
                      fma(float(int((q >> 20) & 0xFu) - 8), xh.z,
                          float(int((q >> 28) & 0xFu) - 8) * xh.w)))))));
            acc3 = fma(s, dr, acc3);
        }
    }

    acc0 = simd_sum(acc0);
    if (v1) acc1 = simd_sum(acc1);
    if (v2) acc2 = simd_sum(acc2);
    if (v3) acc3 = simd_sum(acc3);

    if (lane == 0u) {
        y[row_base + 0u] = acc0;
        if (v1) y[row_base + 1u] = acc1;
        if (v2) y[row_base + 2u] = acc2;
        if (v3) y[row_base + 3u] = acc3;
    }
}

// High-occupancy 64x64x32 Metal 4 mpp::tensor_ops::matmul2d for PQ4_2 (QK=256, 8 KiB TG mem!)
kernel void pq4_2_gemm_mpp(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup half sX[64 * 32]; // 4 KiB
    threadgroup half sW[64 * 32]; // 4 KiB

    const uint m0 = tgid.y * 64u;
    const uint n0 = tgid.x * 64u;
    const uint n_blocks = p.K >> 8;
    const ulong row_bytes = ulong(n_blocks) * 130UL;

    auto tX = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sX, extents<int32_t, 32, 64>());
    auto tW = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sW, extents<int32_t, 32, 64>());

    constexpr auto desc = matmul2d_descriptor(
        64, 64, 32, false, true, false, matmul2d_descriptor::mode::multiply_accumulate);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto c_tile = op.get_destination_cooperative_tensor<decltype(tX), decltype(tW), float>();
    for (ushort i = 0; i < c_tile.get_capacity(); ++i) {
        if (c_tile.is_valid_element(i)) c_tile[i] = 0.0f;
    }

    const uint r_local = tid >> 1;
    const uint c_base  = (tid & 1u) * 16u;

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r_local;
        threadgroup half4* dst_x4 = (threadgroup half4*)(sX + r_local * 32u + c_base);
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x_rot + ulong(gm) * ulong(p.K) + ulong(k0 + c_base));
            dst_x4[0] = half4(xp4[0]); dst_x4[1] = half4(xp4[1]);
            dst_x4[2] = half4(xp4[2]); dst_x4[3] = half4(xp4[3]);
        } else {
            dst_x4[0] = half4(0.0h); dst_x4[1] = half4(0.0h);
            dst_x4[2] = half4(0.0h); dst_x4[3] = half4(0.0h);
        }

        const uint gn  = n0 + r_local;
        const uint blk = k0 >> 8;
        const uint sub = (k0 & 255u) + c_base;
        threadgroup half4* dst_w4 = (threadgroup half4*)(sW + r_local * 32u + c_base);
        if (gn < p.N) {
            device const uchar* bp = w_pq4 + ulong(gn) * row_bytes + ulong(blk) * 130UL;
            const half dr = as_type<half>(*(device const ushort*)bp);
            if (sub < 128u) {
                device const ushort* qp2 = (device const ushort*)(bp + 2u + sub);
                #pragma unroll
                for (uint j = 0u; j < 4u; ++j) {
                    uint w4 = uint(qp2[j * 2u]) | (uint(qp2[j * 2u + 1u]) << 16);
                    dst_w4[j] = half4(float(int((w4 >>  0) & 0xFu) - 8),
                                      float(int((w4 >>  8) & 0xFu) - 8),
                                      float(int((w4 >> 16) & 0xFu) - 8),
                                      float(int((w4 >> 24) & 0xFu) - 8)) * dr;
                }
            } else {
                device const ushort* qp2 = (device const ushort*)(bp + 2u + (sub - 128u));
                #pragma unroll
                for (uint j = 0u; j < 4u; ++j) {
                    uint w4 = uint(qp2[j * 2u]) | (uint(qp2[j * 2u + 1u]) << 16);
                    dst_w4[j] = half4(float(int((w4 >>  4) & 0xFu) - 8),
                                      float(int((w4 >> 12) & 0xFu) - 8),
                                      float(int((w4 >> 20) & 0xFu) - 8),
                                      float(int((w4 >> 28) & 0xFu) - 8)) * dr;
                }
            }
        } else {
            dst_w4[0] = half4(0.0h); dst_w4[1] = half4(0.0h);
            dst_w4[2] = half4(0.0h); dst_w4[3] = half4(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        op.run(tX, tW, c_tile);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    auto tY = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        y, dextents<int32_t, 2>(int(p.N), int(p.M)));
    auto sY = tY.slice(int(n0), int(m0));
    c_tile.store(sY);
}

// ============================================================================
// 4. FLUTE-4b — Tuned 4-Row GEMV + 64x64x64 Metal 4 MPP GEMM
// ============================================================================

kernel void flute4_gemv_f32(
    device const uint*   packed   [[buffer(0)]],
    device const half*   scales   [[buffer(1)]],
    device const float2* vec_lut2 [[buffer(2)]],
    device const float*  x        [[buffer(3)]],
    device float*        y        [[buffer(4)]],
    constant MatmulParams& p      [[buffer(5)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint tgid  [[threadgroup_position_in_grid]])
{
    threadgroup float2 s_lut[256];
    for (uint i = tid; i < 256u; i += 128u) s_lut[i] = vec_lut2[i];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint row_base = tgid * 16u + sg * 4u;
    if (row_base >= p.N) return;

    const bool v1 = (row_base + 1u < p.N);
    const bool v2 = (row_base + 2u < p.N);
    const bool v3 = (row_base + 3u < p.N);

    const uint words_per_row = p.K >> 3;
    const uint wpg_shift     = ctz(p.group_size >> 3);
    const uint n_groups      = p.K / p.group_size;

    device const uint* p0 = packed + ulong(row_base) * ulong(words_per_row);
    device const uint* p1 = v1 ? (p0 + words_per_row) : p0;
    device const uint* p2 = v2 ? (p0 + words_per_row * 2UL) : p0;
    device const uint* p3 = v3 ? (p0 + words_per_row * 3UL) : p0;

    device const half* s0 = scales + ulong(row_base) * ulong(n_groups);
    device const half* s1 = v1 ? (s0 + n_groups) : s0;
    device const half* s2 = v2 ? (s0 + n_groups * 2UL) : s0;
    device const half* s3 = v3 ? (s0 + n_groups * 3UL) : s0;

    float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;

    for (uint w_idx = lane; w_idx < words_per_row; w_idx += 32u) {
        const uint g = w_idx >> wpg_shift;
        const uint k_off = w_idx << 3;
        const float4 xa = *(device const float4*)(x + k_off);
        const float4 xb = *(device const float4*)(x + k_off + 4u);

        {
            const uint w = p0[w_idx];
            const float2 l0 = s_lut[ w        & 0xFFu];
            const float2 l1 = s_lut[(w >>  8) & 0xFFu];
            const float2 l2 = s_lut[(w >> 16) & 0xFFu];
            const float2 l3 = s_lut[(w >> 24) & 0xFFu];
            float d = fma(xa.x, l0.x, fma(xa.y, l0.y, fma(xa.z, l1.x, fma(xa.w, l1.y,
                      fma(xb.x, l2.x, fma(xb.y, l2.y, fma(xb.z, l3.x, xb.w * l3.y)))))));
            acc0 = fma(d, float(s0[g]), acc0);
        }
        if (v1) {
            const uint w = p1[w_idx];
            const float2 l0 = s_lut[ w        & 0xFFu];
            const float2 l1 = s_lut[(w >>  8) & 0xFFu];
            const float2 l2 = s_lut[(w >> 16) & 0xFFu];
            const float2 l3 = s_lut[(w >> 24) & 0xFFu];
            float d = fma(xa.x, l0.x, fma(xa.y, l0.y, fma(xa.z, l1.x, fma(xa.w, l1.y,
                      fma(xb.x, l2.x, fma(xb.y, l2.y, fma(xb.z, l3.x, xb.w * l3.y)))))));
            acc1 = fma(d, float(s1[g]), acc1);
        }
        if (v2) {
            const uint w = p2[w_idx];
            const float2 l0 = s_lut[ w        & 0xFFu];
            const float2 l1 = s_lut[(w >>  8) & 0xFFu];
            const float2 l2 = s_lut[(w >> 16) & 0xFFu];
            const float2 l3 = s_lut[(w >> 24) & 0xFFu];
            float d = fma(xa.x, l0.x, fma(xa.y, l0.y, fma(xa.z, l1.x, fma(xa.w, l1.y,
                      fma(xb.x, l2.x, fma(xb.y, l2.y, fma(xb.z, l3.x, xb.w * l3.y)))))));
            acc2 = fma(d, float(s2[g]), acc2);
        }
        if (v3) {
            const uint w = p3[w_idx];
            const float2 l0 = s_lut[ w        & 0xFFu];
            const float2 l1 = s_lut[(w >>  8) & 0xFFu];
            const float2 l2 = s_lut[(w >> 16) & 0xFFu];
            const float2 l3 = s_lut[(w >> 24) & 0xFFu];
            float d = fma(xa.x, l0.x, fma(xa.y, l0.y, fma(xa.z, l1.x, fma(xa.w, l1.y,
                      fma(xb.x, l2.x, fma(xb.y, l2.y, fma(xb.z, l3.x, xb.w * l3.y)))))));
            acc3 = fma(d, float(s3[g]), acc3);
        }
    }

    acc0 = simd_sum(acc0);
    if (v1) acc1 = simd_sum(acc1);
    if (v2) acc2 = simd_sum(acc2);
    if (v3) acc3 = simd_sum(acc3);

    if (lane == 0u) {
        y[row_base + 0u] = acc0;
        if (v1) y[row_base + 1u] = acc1;
        if (v2) y[row_base + 2u] = acc2;
        if (v3) y[row_base + 3u] = acc3;
    }
}

kernel void flute4_gemm_mpp(
    device const uint*   packed   [[buffer(0)]],
    device const half*   scales   [[buffer(1)]],
    device const float2* vec_lut2 [[buffer(2)]],
    device const float*  x        [[buffer(3)]],
    device float*        y        [[buffer(4)]],
    constant MatmulParams& p      [[buffer(5)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    // K_TILE=32 keeps threadgroup memory at 9 KiB -> double occupancy on M5 Pro!
    threadgroup half2 s_lut[256];
    threadgroup half  sX[64 * 32];
    threadgroup half  sW[64 * 32];

    for (uint i = tid; i < 256u; i += 128u) s_lut[i] = half2(vec_lut2[i]);
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint m0 = tgid.y * 64u;
    const uint n0 = tgid.x * 64u;
    const uint words_per_row = p.K >> 3;
    const uint g_shift       = ctz(p.group_size);
    const uint n_groups      = p.K >> g_shift;

    auto tX = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sX, extents<int32_t, 32, 64>());
    auto tW = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sW, extents<int32_t, 32, 64>());

    constexpr auto desc = matmul2d_descriptor(
        64, 64, 32, false, true, false, matmul2d_descriptor::mode::multiply_accumulate);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto c_tile = op.get_destination_cooperative_tensor<decltype(tX), decltype(tW), float>();
    for (ushort i = 0; i < c_tile.get_capacity(); ++i) {
        if (c_tile.is_valid_element(i)) c_tile[i] = 0.0f;
    }

    const uint r_local = tid >> 1;
    const uint c_base  = (tid & 1u) * 16u;

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r_local;
        threadgroup half4* dst_x4 = (threadgroup half4*)(sX + r_local * 32u + c_base);
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x + ulong(gm) * ulong(p.K) + ulong(k0 + c_base));
            dst_x4[0] = half4(xp4[0]); dst_x4[1] = half4(xp4[1]);
            dst_x4[2] = half4(xp4[2]); dst_x4[3] = half4(xp4[3]);
        } else {
            dst_x4[0] = half4(0.0h); dst_x4[1] = half4(0.0h);
            dst_x4[2] = half4(0.0h); dst_x4[3] = half4(0.0h);
        }

        const uint gn = n0 + r_local;
        threadgroup half2* dst_w2 = (threadgroup half2*)(sW + r_local * 32u + c_base);
        if (gn < p.N) {
            const uint w0_idx = (k0 + c_base) >> 3;
            const uint g      = (k0 + c_base) >> g_shift;
            const half sc     = scales[ulong(gn) * ulong(n_groups) + ulong(g)];
            const uint2 w2    = *(device const uint2*)(packed + ulong(gn) * ulong(words_per_row) + ulong(w0_idx));
            dst_w2[0] = s_lut[ w2.x        & 0xFFu] * sc;
            dst_w2[1] = s_lut[(w2.x >>  8) & 0xFFu] * sc;
            dst_w2[2] = s_lut[(w2.x >> 16) & 0xFFu] * sc;
            dst_w2[3] = s_lut[(w2.x >> 24) & 0xFFu] * sc;
            dst_w2[4] = s_lut[ w2.y        & 0xFFu] * sc;
            dst_w2[5] = s_lut[(w2.y >>  8) & 0xFFu] * sc;
            dst_w2[6] = s_lut[(w2.y >> 16) & 0xFFu] * sc;
            dst_w2[7] = s_lut[(w2.y >> 24) & 0xFFu] * sc;
        } else {
            for (uint j = 0u; j < 8u; ++j) dst_w2[j] = half2(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        op.run(tX, tW, c_tile);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    auto tY = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        y, dextents<int32_t, 2>(int(p.N), int(p.M)));
    auto sY = tY.slice(int(n0), int(m0));
    c_tile.store(sY);
}

// ============================================================================
// 5. QTIP (R=2 2-bit & R=4 4-bit) — Dynamic Threadgroup Codebook, 2-Row GEMV,
//    64x64x64 Metal 4 MPP GEMM
// ============================================================================

kernel void qtip_r2_gemv_f32(
    device const uint*   packed      [[buffer(0)]],
    device const half*   scales      [[buffer(1)]],
    device const ushort* init_states [[buffer(2)]],
    device const float*  codebook    [[buffer(3)]],
    device const float*  x           [[buffer(4)]],
    device float*        y           [[buffer(5)]],
    constant MatmulParams& p         [[buffer(6)]],
    threadgroup float*   s_cb        [[threadgroup(0)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint tgid  [[threadgroup_position_in_grid]])
{
    const uint cb_size = 1u << p.L;
    const uint mask    = cb_size - 1u;
    for (uint i = tid; i < cb_size; i += 128u) s_cb[i] = codebook[i];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint row0 = tgid * 8u + sg * 2u;
    const uint row1 = row0 + 1u;
    if (row0 >= p.N) return;
    const bool v1 = (row1 < p.N);

    const uint words_per_row = p.K >> 4;
    const uint wpg_shift     = ctz(p.group_size >> 4);
    const uint wpg_mask      = (p.group_size >> 4) - 1u;
    const uint n_groups      = p.K / p.group_size;

    device const uint*   p0 = packed      + ulong(row0) * ulong(words_per_row);
    device const uint*   p1 = v1 ? (p0 + words_per_row) : p0;
    device const half*   s0 = scales      + ulong(row0) * ulong(n_groups);
    device const half*   s1 = v1 ? (s0 + n_groups) : s0;
    device const ushort* i0 = init_states + ulong(row0) * ulong(n_groups);
    device const ushort* i1 = v1 ? (i0 + n_groups) : i0;

    float acc0 = 0.0f, acc1 = 0.0f;

    for (uint w_idx = lane; w_idx < words_per_row; w_idx += 32u) {
        const uint g      = w_idx >> wpg_shift;
        const uint w_in_g = w_idx & wpg_mask;
        device const float4* x4 = (device const float4*)(x + (w_idx << 4));
        const float4 xv0 = x4[0], xv1 = x4[1], xv2 = x4[2], xv3 = x4[3];

        {
            uint st = (w_in_g == 0u) ? (uint(i0[g]) & mask) : qtip_r2_state_from_prev(p0[w_idx - 1u], mask);
            uint w = p0[w_idx];
            float gs = 0.0f;
            uint s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            uint s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            uint s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            uint s_d = ((s_c << 2) | (w & 3u)) & mask; w >>= 2; st = s_d;
            gs = fma(xv0.x, s_cb[s_a], fma(xv0.y, s_cb[s_b], fma(xv0.z, s_cb[s_c], fma(xv0.w, s_cb[s_d], gs))));

            s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            s_d = ((s_c << 2) | (w & 3u)) & mask; w >>= 2; st = s_d;
            gs = fma(xv1.x, s_cb[s_a], fma(xv1.y, s_cb[s_b], fma(xv1.z, s_cb[s_c], fma(xv1.w, s_cb[s_d], gs))));

            s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            s_d = ((s_c << 2) | (w & 3u)) & mask; w >>= 2; st = s_d;
            gs = fma(xv2.x, s_cb[s_a], fma(xv2.y, s_cb[s_b], fma(xv2.z, s_cb[s_c], fma(xv2.w, s_cb[s_d], gs))));

            s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            s_d = ((s_c << 2) | (w & 3u)) & mask;
            gs = fma(xv3.x, s_cb[s_a], fma(xv3.y, s_cb[s_b], fma(xv3.z, s_cb[s_c], fma(xv3.w, s_cb[s_d], gs))));
            acc0 = fma(gs, float(s0[g]), acc0);
        }
        if (v1) {
            uint st = (w_in_g == 0u) ? (uint(i1[g]) & mask) : qtip_r2_state_from_prev(p1[w_idx - 1u], mask);
            uint w = p1[w_idx];
            float gs = 0.0f;
            uint s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            uint s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            uint s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            uint s_d = ((s_c << 2) | (w & 3u)) & mask; w >>= 2; st = s_d;
            gs = fma(xv0.x, s_cb[s_a], fma(xv0.y, s_cb[s_b], fma(xv0.z, s_cb[s_c], fma(xv0.w, s_cb[s_d], gs))));

            s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            s_d = ((s_c << 2) | (w & 3u)) & mask; w >>= 2; st = s_d;
            gs = fma(xv1.x, s_cb[s_a], fma(xv1.y, s_cb[s_b], fma(xv1.z, s_cb[s_c], fma(xv1.w, s_cb[s_d], gs))));

            s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            s_d = ((s_c << 2) | (w & 3u)) & mask; w >>= 2; st = s_d;
            gs = fma(xv2.x, s_cb[s_a], fma(xv2.y, s_cb[s_b], fma(xv2.z, s_cb[s_c], fma(xv2.w, s_cb[s_d], gs))));

            s_a = ((st << 2) | (w & 3u)) & mask; w >>= 2;
            s_b = ((s_a << 2) | (w & 3u)) & mask; w >>= 2;
            s_c = ((s_b << 2) | (w & 3u)) & mask; w >>= 2;
            s_d = ((s_c << 2) | (w & 3u)) & mask;
            gs = fma(xv3.x, s_cb[s_a], fma(xv3.y, s_cb[s_b], fma(xv3.z, s_cb[s_c], fma(xv3.w, s_cb[s_d], gs))));
            acc1 = fma(gs, float(s1[g]), acc1);
        }
    }

    acc0 = simd_sum(acc0);
    if (v1) acc1 = simd_sum(acc1);

    if (lane == 0u) {
        y[row0] = acc0;
        if (v1) y[row1] = acc1;
    }
}

kernel void qtip_r4_gemv_f32(
    device const uint*   packed      [[buffer(0)]],
    device const half*   scales      [[buffer(1)]],
    device const ushort* init_states [[buffer(2)]],
    device const float*  codebook    [[buffer(3)]],
    device const float*  x           [[buffer(4)]],
    device float*        y           [[buffer(5)]],
    constant MatmulParams& p         [[buffer(6)]],
    threadgroup float*   s_cb        [[threadgroup(0)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint tgid  [[threadgroup_position_in_grid]])
{
    const uint cb_size = 1u << p.L;
    const uint mask    = cb_size - 1u;
    for (uint i = tid; i < cb_size; i += 128u) s_cb[i] = codebook[i];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint row0 = tgid * 8u + sg * 2u;
    const uint row1 = row0 + 1u;
    if (row0 >= p.N) return;
    const bool v1 = (row1 < p.N);

    const uint words_per_row = p.K >> 3;
    const uint wpg_shift     = ctz(p.group_size >> 3);
    const uint wpg_mask      = (p.group_size >> 3) - 1u;
    const uint n_groups      = p.K / p.group_size;

    device const uint*   p0 = packed      + ulong(row0) * ulong(words_per_row);
    device const uint*   p1 = v1 ? (p0 + words_per_row) : p0;
    device const half*   s0 = scales      + ulong(row0) * ulong(n_groups);
    device const half*   s1 = v1 ? (s0 + n_groups) : s0;
    device const ushort* i0 = init_states + ulong(row0) * ulong(n_groups);
    device const ushort* i1 = v1 ? (i0 + n_groups) : i0;

    float acc0 = 0.0f, acc1 = 0.0f;

    for (uint w_idx = lane; w_idx < words_per_row; w_idx += 32u) {
        const uint g      = w_idx >> wpg_shift;
        const uint w_in_g = w_idx & wpg_mask;
        device const float4* x4 = (device const float4*)(x + (w_idx << 3));
        const float4 xv0 = x4[0], xv1 = x4[1];

        {
            uint st = (w_in_g == 0u) ? (uint(i0[g]) & mask) : qtip_r4_state_from_prev(p0[w_idx - 1u], mask);
            uint w = p0[w_idx];
            uint s_a = ((st << 4) | (w & 0xFu)) & mask; w >>= 4;
            uint s_b = ((s_a << 4) | (w & 0xFu)) & mask; w >>= 4;
            uint s_c = ((s_b << 4) | (w & 0xFu)) & mask; w >>= 4;
            uint s_d = ((s_c << 4) | (w & 0xFu)) & mask; w >>= 4; st = s_d;
            float gs = fma(xv0.x, s_cb[s_a], fma(xv0.y, s_cb[s_b], fma(xv0.z, s_cb[s_c], xv0.w * s_cb[s_d])));
            s_a = ((st << 4) | (w & 0xFu)) & mask; w >>= 4;
            s_b = ((s_a << 4) | (w & 0xFu)) & mask; w >>= 4;
            s_c = ((s_b << 4) | (w & 0xFu)) & mask; w >>= 4;
            s_d = ((s_c << 4) | (w & 0xFu)) & mask;
            gs = fma(xv1.x, s_cb[s_a], fma(xv1.y, s_cb[s_b], fma(xv1.z, s_cb[s_c], fma(xv1.w, s_cb[s_d], gs))));
            acc0 = fma(gs, float(s0[g]), acc0);
        }
        if (v1) {
            uint st = (w_in_g == 0u) ? (uint(i1[g]) & mask) : qtip_r4_state_from_prev(p1[w_idx - 1u], mask);
            uint w = p1[w_idx];
            uint s_a = ((st << 4) | (w & 0xFu)) & mask; w >>= 4;
            uint s_b = ((s_a << 4) | (w & 0xFu)) & mask; w >>= 4;
            uint s_c = ((s_b << 4) | (w & 0xFu)) & mask; w >>= 4;
            uint s_d = ((s_c << 4) | (w & 0xFu)) & mask; w >>= 4; st = s_d;
            float gs = fma(xv0.x, s_cb[s_a], fma(xv0.y, s_cb[s_b], fma(xv0.z, s_cb[s_c], xv0.w * s_cb[s_d])));
            s_a = ((st << 4) | (w & 0xFu)) & mask; w >>= 4;
            s_b = ((s_a << 4) | (w & 0xFu)) & mask; w >>= 4;
            s_c = ((s_b << 4) | (w & 0xFu)) & mask; w >>= 4;
            s_d = ((s_c << 4) | (w & 0xFu)) & mask;
            gs = fma(xv1.x, s_cb[s_a], fma(xv1.y, s_cb[s_b], fma(xv1.z, s_cb[s_c], fma(xv1.w, s_cb[s_d], gs))));
            acc1 = fma(gs, float(s1[g]), acc1);
        }
    }

    acc0 = simd_sum(acc0);
    if (v1) acc1 = simd_sum(acc1);

    if (lane == 0u) {
        y[row0] = acc0;
        if (v1) y[row1] = acc1;
    }
}

kernel void qtip_r2_gemm_mpp(
    device const uint*   packed      [[buffer(0)]],
    device const half*   scales      [[buffer(1)]],
    device const ushort* init_states [[buffer(2)]],
    device const float*  codebook    [[buffer(3)]],
    device const float*  x           [[buffer(4)]],
    device float*        y           [[buffer(5)]],
    constant MatmulParams& p         [[buffer(6)]],
    threadgroup half*    s_cb        [[threadgroup(0)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    // K_TILE=32 keeps total TG mem at 10 KiB (L=10) -> high occupancy!
    threadgroup half sX[64 * 32];
    threadgroup half sW[64 * 32];

    const uint cb_size = 1u << p.L;
    const uint mask    = cb_size - 1u;
    for (uint i = tid; i < cb_size; i += 128u) s_cb[i] = half(codebook[i]);
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint m0 = tgid.y * 64u;
    const uint n0 = tgid.x * 64u;
    const uint words_per_row = p.K >> 4;
    const uint wpg_shift     = ctz(p.group_size >> 4);
    const uint wpg_mask      = (p.group_size >> 4) - 1u;
    const uint n_groups      = p.K / p.group_size;

    auto tX = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sX, extents<int32_t, 32, 64>());
    auto tW = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sW, extents<int32_t, 32, 64>());

    constexpr auto desc = matmul2d_descriptor(
        64, 64, 32, false, true, false, matmul2d_descriptor::mode::multiply_accumulate);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto c_tile = op.get_destination_cooperative_tensor<decltype(tX), decltype(tW), float>();
    for (ushort i = 0; i < c_tile.get_capacity(); ++i) {
        if (c_tile.is_valid_element(i)) c_tile[i] = 0.0f;
    }

    const uint r_local = tid >> 1;
    const uint c_base  = (tid & 1u) * 16u;

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r_local;
        threadgroup half4* dst_x4 = (threadgroup half4*)(sX + r_local * 32u + c_base);
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x + ulong(gm) * ulong(p.K) + ulong(k0 + c_base));
            dst_x4[0] = half4(xp4[0]); dst_x4[1] = half4(xp4[1]);
            dst_x4[2] = half4(xp4[2]); dst_x4[3] = half4(xp4[3]);
        } else {
            dst_x4[0] = half4(0.0h); dst_x4[1] = half4(0.0h);
            dst_x4[2] = half4(0.0h); dst_x4[3] = half4(0.0h);
        }

        const uint gn = n0 + r_local;
        threadgroup half* dst_w = sW + r_local * 32u + c_base;
        if (gn < p.N) {
            const uint w_idx  = (k0 + c_base) >> 4;
            const uint g      = w_idx >> wpg_shift;
            const uint w_in_g = w_idx & wpg_mask;
            device const uint* p_row = packed + ulong(gn) * ulong(words_per_row);
            const half sc     = scales[ulong(gn) * ulong(n_groups) + ulong(g)];
            uint st = (w_in_g == 0u)
                ? (uint(init_states[ulong(gn) * ulong(n_groups) + ulong(g)]) & mask)
                : qtip_r2_state_from_prev(p_row[w_idx - 1u], mask);
            uint word = p_row[w_idx];
            #pragma unroll
            for (uint j = 0u; j < 16u; ++j) {
                st = ((st << 2) | (word & 3u)) & mask;
                word >>= 2;
                dst_w[j] = sc * s_cb[st];
            }
        } else {
            for (uint j = 0u; j < 16u; ++j) dst_w[j] = half(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        op.run(tX, tW, c_tile);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    auto tY = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        y, dextents<int32_t, 2>(int(p.N), int(p.M)));
    auto sY = tY.slice(int(n0), int(m0));
    c_tile.store(sY);
}

kernel void qtip_r4_gemm_mpp(
    device const uint*   packed      [[buffer(0)]],
    device const half*   scales      [[buffer(1)]],
    device const ushort* init_states [[buffer(2)]],
    device const float*  codebook    [[buffer(3)]],
    device const float*  x           [[buffer(4)]],
    device float*        y           [[buffer(5)]],
    constant MatmulParams& p         [[buffer(6)]],
    threadgroup half*    s_cb        [[threadgroup(0)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup half sX[64 * 32];
    threadgroup half sW[64 * 32];

    const uint cb_size = 1u << p.L;
    const uint mask    = cb_size - 1u;
    for (uint i = tid; i < cb_size; i += 128u) s_cb[i] = half(codebook[i]);
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint m0 = tgid.y * 64u;
    const uint n0 = tgid.x * 64u;
    const uint words_per_row = p.K >> 3;
    const uint wpg_shift     = ctz(p.group_size >> 3);
    const uint wpg_mask      = (p.group_size >> 3) - 1u;
    const uint n_groups      = p.K / p.group_size;

    auto tX = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sX, extents<int32_t, 32, 64>());
    auto tW = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sW, extents<int32_t, 32, 64>());

    constexpr auto desc = matmul2d_descriptor(
        64, 64, 32, false, true, false, matmul2d_descriptor::mode::multiply_accumulate);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto c_tile = op.get_destination_cooperative_tensor<decltype(tX), decltype(tW), float>();
    for (ushort i = 0; i < c_tile.get_capacity(); ++i) {
        if (c_tile.is_valid_element(i)) c_tile[i] = 0.0f;
    }

    const uint r_local = tid >> 1;
    const uint c_base  = (tid & 1u) * 16u;

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r_local;
        threadgroup half4* dst_x4 = (threadgroup half4*)(sX + r_local * 32u + c_base);
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x + ulong(gm) * ulong(p.K) + ulong(k0 + c_base));
            dst_x4[0] = half4(xp4[0]); dst_x4[1] = half4(xp4[1]);
            dst_x4[2] = half4(xp4[2]); dst_x4[3] = half4(xp4[3]);
        } else {
            dst_x4[0] = half4(0.0h); dst_x4[1] = half4(0.0h);
            dst_x4[2] = half4(0.0h); dst_x4[3] = half4(0.0h);
        }

        const uint gn = n0 + r_local;
        threadgroup half* dst_w = sW + r_local * 32u + c_base;
        if (gn < p.N) {
            const uint w0_idx = (k0 + c_base) >> 3;
            device const uint* p_row = packed + ulong(gn) * ulong(words_per_row);
            for (uint wi = 0u; wi < 2u; ++wi) {
                const uint w_idx  = w0_idx + wi;
                const uint g      = w_idx >> wpg_shift;
                const uint w_in_g = w_idx & wpg_mask;
                const half sc     = scales[ulong(gn) * ulong(n_groups) + ulong(g)];
                uint st = (w_in_g == 0u)
                    ? (uint(init_states[ulong(gn) * ulong(n_groups) + ulong(g)]) & mask)
                    : qtip_r4_state_from_prev(p_row[w_idx - 1u], mask);
                uint word = p_row[w_idx];
                #pragma unroll
                for (uint j = 0u; j < 8u; ++j) {
                    st = ((st << 4) | (word & 0xFu)) & mask;
                    word >>= 4;
                    dst_w[wi * 8u + j] = sc * s_cb[st];
                }
            }
        } else {
            for (uint j = 0u; j < 16u; ++j) dst_w[j] = half(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        op.run(tX, tW, c_tile);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    auto tY = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        y, dextents<int32_t, 2>(int(p.N), int(p.M)));
    auto sY = tY.slice(int(n0), int(m0));
    c_tile.store(sY);
}

// ============================================================================
// 6. OSCAR2 Pack + Split-KV FlashDecoding GQA Attention (Saturates all 20 cores!)
// ============================================================================

struct OscarPackParams {
    uint  n_tokens;
    uint  n_head_kv;
    uint  d;
    float clip_sigma;
    uint  has_rot;
    uint  _pad;
};

kernel void oscar2_pack(
    device const float* src    [[buffer(0)]],
    device const float* rot    [[buffer(1)]],
    device uchar*       dst    [[buffer(2)]],
    constant OscarPackParams& p [[buffer(3)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s_x[256];
    threadgroup float s_y[256];
    threadgroup float s_meta[4];

    const uint tok = tgid.x;
    const uint hkv = tgid.y;
    const uint d   = p.d;
    if (tok >= p.n_tokens || hkv >= p.n_head_kv || (d != 64u && d != 128u && d != 256u)) return;

    device const float* x_in = src + (ulong(tok) * ulong(p.n_head_kv) + ulong(hkv)) * ulong(d);
    for (uint i = tid; i < d; i += 64u) s_x[i] = x_in[i];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    if (p.has_rot) {
        device const float* rm = rot + ulong(hkv) * ulong(d) * ulong(d);
        for (uint r = tid; r < d; r += 64u) {
            device const float* row = rm + ulong(r) * ulong(d);
            float acc = 0.0f;
            for (uint c = 0u; c < d; ++c) acc = fma(row[c], s_x[c], acc);
            s_y[r] = acc;
        }
    } else {
        for (uint i = tid; i < d; i += 64u) s_y[i] = s_x[i];
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint stride = 4u + (d >> 2);
    device uchar* out_p = dst + (ulong(hkv) * ulong(p.n_tokens) + ulong(tok)) * ulong(stride);

    if (tid == 0u) {
        float lo = s_y[0], hi = s_y[0];
        if (p.clip_sigma > 0.0f) {
            float sum = 0.0f, sum2 = 0.0f;
            for (uint i = 0u; i < d; ++i) {
                sum  += s_y[i];
                sum2 = fma(s_y[i], s_y[i], sum2);
            }
            float mean = sum / float(d);
            float var  = max(0.0f, sum2 / float(d) - mean * mean);
            float sd   = sqrt(var);
            lo = mean - p.clip_sigma * sd;
            hi = mean + p.clip_sigma * sd;
        } else {
            for (uint i = 1u; i < d; ++i) {
                lo = min(lo, s_y[i]);
                hi = max(hi, s_y[i]);
            }
        }
        float scale = (hi > lo) ? ((hi - lo) * (1.0f / 3.0f)) : 0.0f;
        half hs = half(scale);
        half hz = half(lo);
        write_fp16_le(out_p + 0u, float(hs));
        write_fp16_le(out_p + 2u, float(hz));
        float rs = float(hs);
        float rz = float(hz);
        s_meta[0] = rs;
        s_meta[1] = rz;
        s_meta[2] = (rs > 1e-30f) ? (1.0f / rs) : 0.0f;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const float rz    = s_meta[1];
    const float inv_s = s_meta[2];
    device uchar* qdst = out_p + 4u;
    const uint nbytes = d >> 2;
    for (uint bi = tid; bi < nbytes; bi += 64u) {
        uint base = bi << 2;
        uchar packed = 0u;
        for (uint k = 0u; k < 4u; ++k) {
            float fq = (s_y[base + k] - rz) * inv_s;
            int qi = clamp(int(rint(fq)), 0, 3);
            packed |= uchar(uint(qi) << (k * 2u));
        }
        qdst[bi] = packed;
    }
}

struct OscarDecodeParams {
    uint  n_head_q;
    uint  n_head_kv;
    uint  n_kv;
    uint  d;
    float scale;
    uint  n_sink;
    uint  n_recent;
    uint  flags;    // bit0=has_rot_k, bit1=has_rot_v, bit2=has_exact
    uint  n_splits;
    uint  _pad;
};

// Stage 1: Zero-Spill GQA Shared-KV Split-KV FlashDecoding for OSCAR2!
// Grid: (n_head_kv * n_q_groups, n_splits, 1), TG: (128, 1, 1) = 4 simdgroups.
// Each simdgroup owns 1 GQA query head in pure float4 registers (ZERO spills!),
// while all 4 simdgroups share a single cooperative DRAM load of TILE_T=16 K/V tokens
// into threadgroup SRAM -> 4x less KV DRAM traffic + zero register spills!
kernel void oscar2_attn_split(
    device const float* q          [[buffer(0)]],
    device const uchar* k_packed   [[buffer(1)]],
    device const uchar* v_packed   [[buffer(2)]],
    device const float* rot_k      [[buffer(3)]],
    device const half*  k_exact    [[buffer(4)]],
    device const half*  v_exact    [[buffer(5)]],
    device float2*      part_ml    [[buffer(6)]],
    device float*       part_rot   [[buffer(7)]],
    device float*       part_ex    [[buffer(8)]],
    constant OscarDecodeParams& p  [[buffer(9)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s_q_tmp[256];      // 1 KiB scratch (latched into float4 regs!)
    threadgroup uchar s_ktile[32 * 36];  // 1.15 KiB K tile (d=128)
    threadgroup uchar s_vtile[32 * 36];  // 1.15 KiB V tile (d=128)

    const uint gqa        = p.n_head_q / p.n_head_kv;
    const uint n_q_groups = (gqa + 3u) >> 2;
    const uint hkv        = tgid.x / n_q_groups;
    const uint q_grp      = tgid.x - hkv * n_q_groups;
    const uint split      = tgid.y;
    if (hkv >= p.n_head_kv || split >= p.n_splits) return;

    const uint hq_base   = hkv * gqa + q_grp * 4u;
    const uint n_q       = min(4u, gqa - q_grp * 4u);
    const uint d         = p.d;
    if (d != 64u && d != 128u && d != 256u) return;
    const uint stride    = 4u + (d >> 2);
    const bool has_rot_k = (p.flags & 1u) != 0u;
    const bool has_exact = (p.flags & 4u) != 0u;

    const uint chunk = (p.n_kv + p.n_splits - 1u) / p.n_splits;
    const uint t_beg = split * chunk;
    const uint t_end = min(t_beg + chunk, p.n_kv);

    const bool sg_active = (sg < n_q);
    const uint my_hq     = hq_base + (sg_active ? sg : 0u);
    const uint n_ep      = d >> 5;
    const uint base_i    = lane * n_ep;

    device const uchar* kh_base = k_packed + ulong(hkv) * ulong(p.n_kv) * ulong(stride);
    device const uchar* vh_base = v_packed + ulong(hkv) * ulong(p.n_kv) * ulong(stride);
    device const half*  ke_base = has_exact ? (k_exact + ulong(hkv) * ulong(p.n_kv) * ulong(d)) : nullptr;
    device const half*  ve_base = has_exact ? (v_exact + ulong(hkv) * ulong(p.n_kv) * ulong(d)) : nullptr;

    float m_max = -INFINITY;
    float l_sum = 0.0f;

    if (d == 128u) {
        // Latch qv & qrv directly into each simdgroup's float4 registers (3.3 KiB TG mem!)
        float4 qv = float4(0.0f);
        float4 qrv = float4(0.0f);
        for (uint qi = 0u; qi < n_q; ++qi) {
            device const float* qh = q + ulong(hq_base + qi) * 128UL;
            for (uint i = tid; i < 128u; i += 128u) s_q_tmp[i] = qh[i];
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (sg == qi) qv = *(threadgroup const float4*)(s_q_tmp + base_i);
            if (has_rot_k) {
                device const float* rk = rot_k + ulong(hkv) * 16384UL;
                float val = 0.0f;
                if (tid < 128u) {
                    device const float* row = rk + ulong(tid) * 128UL;
                    for (uint c = 0u; c < 128u; ++c) val = fma(row[c], s_q_tmp[c], val);
                }
                threadgroup_barrier(mem_flags::mem_threadgroup);
                if (tid < 128u) s_q_tmp[tid] = val;
                threadgroup_barrier(mem_flags::mem_threadgroup);
            }
            if (sg == qi) qrv = *(threadgroup const float4*)(s_q_tmp + base_i);
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }

        const float scale_l2e = p.scale * 1.4426950408889634f;
        const float qrv_sum   = simd_sum(qrv.x + qrv.y + qrv.z + qrv.w);
        float4 acc_r = float4(0.0f);
        float4 acc_e = float4(0.0f);

        if (!has_exact) {
            // Ultra-fast branch-free 4-token batched softmax with TILE_T=32
            for (uint t0 = t_beg; t0 < t_end; t0 += 32u) {
                const uint cnt = min(32u, t_end - t0);
                const uint total_u32 = (cnt * 36u) >> 2;
                device const uint* k_src = (device const uint*)(kh_base + ulong(t0) * 36UL);
                device const uint* v_src = (device const uint*)(vh_base + ulong(t0) * 36UL);
                threadgroup uint*  k_dst = (threadgroup uint*)s_ktile;
                threadgroup uint*  v_dst = (threadgroup uint*)s_vtile;
                for (uint wi = tid; wi < total_u32; wi += 128u) {
                    k_dst[wi] = k_src[wi];
                    v_dst[wi] = v_src[wi];
                }
                threadgroup_barrier(mem_flags::mem_threadgroup);

                if (sg_active) {
                    uint tl = 0u;
                    for (; tl + 3u < cnt; tl += 4u) {
                        float logits[4];
                        #pragma unroll
                        for (uint k = 0u; k < 4u; ++k) {
                            threadgroup const uchar* kp = s_ktile + (tl + k) * 36u;
                            const float ks = float(as_type<half>(*(threadgroup const ushort*)(kp + 0u)));
                            const float kz = float(as_type<half>(*(threadgroup const ushort*)(kp + 2u)));
                            const uchar b  = kp[4u + lane];
                            const float4 qk = float4(float((b >> 0) & 3u), float((b >> 2) & 3u),
                                                     float((b >> 4) & 3u), float((b >> 6) & 3u));
                            logits[k] = fma(simd_sum(dot(qrv, qk)), ks, qrv_sum * kz) * scale_l2e;
                        }
                        const float m_blk = max(max(logits[0], logits[1]), max(logits[2], logits[3]));
                        const float m_new = max(m_max, m_blk);
                        const float alpha = isfinite(m_max) ? fast::exp2(m_max - m_new) : 0.0f;
                        const float w0 = fast::exp2(logits[0] - m_new);
                        const float w1 = fast::exp2(logits[1] - m_new);
                        const float w2 = fast::exp2(logits[2] - m_new);
                        const float w3 = fast::exp2(logits[3] - m_new);
                        l_sum = fma(l_sum, alpha, w0 + w1 + w2 + w3);
                        m_max = m_new;
                        acc_r *= alpha;

                        #pragma unroll
                        for (uint k = 0u; k < 4u; ++k) {
                            threadgroup const uchar* vp = s_vtile + (tl + k) * 36u;
                            const float vs = float(as_type<half>(*(threadgroup const ushort*)(vp + 0u)));
                            const float vz = float(as_type<half>(*(threadgroup const ushort*)(vp + 2u)));
                            const uchar b  = vp[4u + lane];
                            const float wk = (k == 0u) ? w0 : ((k == 1u) ? w1 : ((k == 2u) ? w2 : w3));
                            const float4 vv = float4(float((b >> 0) & 3u), float((b >> 2) & 3u),
                                                     float((b >> 4) & 3u), float((b >> 6) & 3u)) * vs + vz;
                            acc_r = fma(vv, wk, acc_r);
                        }
                    }
                    for (; tl < cnt; ++tl) {
                        threadgroup const uchar* kp = s_ktile + tl * 36u;
                        const float ks = float(as_type<half>(*(threadgroup const ushort*)(kp + 0u)));
                        const float kz = float(as_type<half>(*(threadgroup const ushort*)(kp + 2u)));
                        const uchar b  = kp[4u + lane];
                        const float4 qk = float4(float((b >> 0) & 3u), float((b >> 2) & 3u),
                                                 float((b >> 4) & 3u), float((b >> 6) & 3u));
                        const float logit = fma(simd_sum(dot(qrv, qk)), ks, qrv_sum * kz) * scale_l2e;
                        const float m_new = max(m_max, logit);
                        const float alpha = isfinite(m_max) ? fast::exp2(m_max - m_new) : 0.0f;
                        const float w     = fast::exp2(logit - m_new);
                        l_sum = fma(l_sum, alpha, w);
                        m_max = m_new;
                        threadgroup const uchar* vp = s_vtile + tl * 36u;
                        const float vs = float(as_type<half>(*(threadgroup const ushort*)(vp + 0u)));
                        const float vz = float(as_type<half>(*(threadgroup const ushort*)(vp + 2u)));
                        const uchar vb = vp[4u + lane];
                        const float4 vv = float4(float((vb >> 0) & 3u), float((vb >> 2) & 3u),
                                                 float((vb >> 4) & 3u), float((vb >> 6) & 3u)) * vs + vz;
                        acc_r = fma(acc_r, alpha, w * vv);
                    }
                }
                threadgroup_barrier(mem_flags::mem_threadgroup);
            }
        } else {
            for (uint t0 = t_beg; t0 < t_end; t0 += 32u) {
                const uint cnt = min(32u, t_end - t0);
                const uint total_u32 = (cnt * 36u) >> 2;
                device const uint* k_src = (device const uint*)(kh_base + ulong(t0) * 36UL);
                device const uint* v_src = (device const uint*)(vh_base + ulong(t0) * 36UL);
                threadgroup uint*  k_dst = (threadgroup uint*)s_ktile;
                threadgroup uint*  v_dst = (threadgroup uint*)s_vtile;
                for (uint wi = tid; wi < total_u32; wi += 128u) {
                    k_dst[wi] = k_src[wi];
                    v_dst[wi] = v_src[wi];
                }
                threadgroup_barrier(mem_flags::mem_threadgroup);

                if (sg_active) {
                    for (uint tl = 0u; tl < cnt; ++tl) {
                        const uint t = t0 + tl;
                        const bool is_exact = (t < p.n_sink || (p.n_recent > 0u && t + p.n_recent >= p.n_kv));
                        float logit;
                        if (is_exact) {
                            const half4 kh = *(device const half4*)(ke_base + ulong(t) * 128UL + base_i);
                            logit = simd_sum(dot(qv, float4(kh))) * scale_l2e;
                        } else {
                            threadgroup const uchar* kp = s_ktile + tl * 36u;
                            const float ks = float(as_type<half>(*(threadgroup const ushort*)(kp + 0u)));
                            const float kz = float(as_type<half>(*(threadgroup const ushort*)(kp + 2u)));
                            const uchar b  = kp[4u + lane];
                            const float4 qk = float4(float((b >> 0) & 3u), float((b >> 2) & 3u),
                                                     float((b >> 4) & 3u), float((b >> 6) & 3u));
                            logit = fma(simd_sum(dot(qrv, qk)), ks, qrv_sum * kz) * scale_l2e;
                        }
                        const float m_new = max(m_max, logit);
                        const float alpha = isfinite(m_max) ? fast::exp2(m_max - m_new) : 0.0f;
                        const float w     = fast::exp2(logit - m_new);
                        l_sum = fma(l_sum, alpha, w);
                        m_max = m_new;
                        if (is_exact) {
                            const half4 vh = *(device const half4*)(ve_base + ulong(t) * 128UL + base_i);
                            acc_r *= alpha;
                            acc_e  = fma(acc_e, alpha, w * float4(vh));
                        } else {
                            threadgroup const uchar* vp = s_vtile + tl * 36u;
                            const float vs = float(as_type<half>(*(threadgroup const ushort*)(vp + 0u)));
                            const float vz = float(as_type<half>(*(threadgroup const ushort*)(vp + 2u)));
                            const uchar b  = vp[4u + lane];
                            const float4 vv = float4(float((b >> 0) & 3u), float((b >> 2) & 3u),
                                                     float((b >> 4) & 3u), float((b >> 6) & 3u)) * vs + vz;
                            acc_r  = fma(acc_r, alpha, w * vv);
                            acc_e *= alpha;
                        }
                    }
                }
                threadgroup_barrier(mem_flags::mem_threadgroup);
            }
        }

        if (sg_active) {
            const ulong slot = ulong(my_hq) * ulong(p.n_splits) + ulong(split);
            if (lane == 0u) part_ml[slot] = float2(isfinite(m_max) ? (m_max * 0.6931471805599453f) : -INFINITY, l_sum);
            *(device float4*)(part_rot + slot * 128UL + base_i) = acc_r;
            *(device float4*)(part_ex  + slot * 128UL + base_i) = acc_e;
        }
    } else {
        // Generic d=64 / d=256 path
        float q_reg[8], qr_reg[8], acc_r[8], acc_e[8];
        for (uint e = 0u; e < n_ep; ++e) { q_reg[e] = 0.0f; qr_reg[e] = 0.0f; acc_r[e] = 0.0f; acc_e[e] = 0.0f; }
        for (uint qi = 0u; qi < n_q; ++qi) {
            device const float* qh = q + ulong(hq_base + qi) * ulong(d);
            for (uint i = tid; i < d; i += 128u) s_q_tmp[i] = qh[i];
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (sg == qi) for (uint e = 0u; e < n_ep; ++e) q_reg[e] = s_q_tmp[base_i + e];
            if (has_rot_k) {
                device const float* rk = rot_k + ulong(hkv) * ulong(d) * ulong(d);
                float vals[2] = { 0.0f, 0.0f };
                uint k = 0u;
                for (uint r = tid; r < d; r += 128u, ++k) {
                    device const float* row = rk + ulong(r) * ulong(d);
                    float a = 0.0f;
                    for (uint c = 0u; c < d; ++c) a = fma(row[c], s_q_tmp[c], a);
                    vals[k] = a;
                }
                threadgroup_barrier(mem_flags::mem_threadgroup);
                k = 0u;
                for (uint r = tid; r < d; r += 128u, ++k) s_q_tmp[r] = vals[k];
                threadgroup_barrier(mem_flags::mem_threadgroup);
            }
            if (sg == qi) for (uint e = 0u; e < n_ep; ++e) qr_reg[e] = s_q_tmp[base_i + e];
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }
        if (sg_active) {
            for (uint t = t_beg; t < t_end; ++t) {
                const bool is_exact = has_exact && (t < p.n_sink || (p.n_recent > 0u && t + p.n_recent >= p.n_kv));
                float dp = 0.0f;
                if (is_exact) {
                    device const half* ke = ke_base + ulong(t) * ulong(d) + base_i;
                    for (uint e = 0u; e < n_ep; ++e) dp = fma(q_reg[e], float(ke[e]), dp);
                } else {
                    device const uchar* kp = kh_base + ulong(t) * ulong(stride);
                    const float ks = read_fp16_le(kp + 0u), kz = read_fp16_le(kp + 2u);
                    device const uchar* kq = kp + 4u;
                    for (uint e = 0u; e < n_ep; ++e) {
                        uint idx = base_i + e;
                        dp = fma(qr_reg[e], fma(float((uint(kq[idx >> 2]) >> ((idx & 3u) * 2u)) & 3u), ks, kz), dp);
                    }
                }
                const float logit = simd_sum(dp) * p.scale;
                const float m_new = max(m_max, logit);
                const float alpha = isfinite(m_max) ? exp(m_max - m_new) : 0.0f;
                const float w     = exp(logit - m_new);
                l_sum = fma(l_sum, alpha, w);
                m_max = m_new;
                if (is_exact) {
                    device const half* ve = ve_base + ulong(t) * ulong(d) + base_i;
                    for (uint e = 0u; e < n_ep; ++e) { acc_r[e] *= alpha; acc_e[e] = fma(acc_e[e], alpha, w * float(ve[e])); }
                } else {
                    device const uchar* vp = vh_base + ulong(t) * ulong(stride);
                    const float vs = read_fp16_le(vp + 0u), vz = read_fp16_le(vp + 2u);
                    device const uchar* vq = vp + 4u;
                    for (uint e = 0u; e < n_ep; ++e) {
                        uint idx = base_i + e;
                        acc_r[e] = fma(acc_r[e], alpha, w * fma(float((uint(vq[idx >> 2]) >> ((idx & 3u) * 2u)) & 3u), vs, vz));
                        acc_e[e] *= alpha;
                    }
                }
            }
            const ulong slot = ulong(my_hq) * ulong(p.n_splits) + ulong(split);
            if (lane == 0u) part_ml[slot] = float2(m_max, l_sum);
            for (uint e = 0u; e < n_ep; ++e) {
                part_rot[slot * ulong(d) + base_i + e] = acc_r[e];
                part_ex[slot * ulong(d) + base_i + e]  = acc_e[e];
            }
        }
    }
}

// Stage 2: Merge splits + unrotate V once per head. Grid: (n_head_q, 1, 1), TG: (128, 1, 1)
kernel void oscar2_attn_reduce(
    device const float2* part_ml  [[buffer(0)]],
    device const float*  part_rot [[buffer(1)]],
    device const float*  part_ex  [[buffer(2)]],
    device const float*  rot_v    [[buffer(3)]],
    device float*        out      [[buffer(4)]],
    constant OscarDecodeParams& p [[buffer(5)]],
    uint tid  [[thread_index_in_threadgroup]],
    uint tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s_tot_rot[256];
    threadgroup float s_tot_ex[256];
    threadgroup float s_w[64];
    threadgroup float s_meta[1];

    const uint hq = tgid;
    if (hq >= p.n_head_q) return;
    const uint gqa = p.n_head_q / p.n_head_kv;
    const uint hkv = hq / gqa;
    const uint d   = p.d;
    if (d != 64u && d != 128u && d != 256u) return;
    const uint ns  = p.n_splits;
    const ulong base_slot = ulong(hq) * ulong(ns);

    if (tid == 0u) {
        float g_max = -INFINITY;
        for (uint s = 0u; s < ns; ++s) {
            float2 ml = part_ml[base_slot + s];
            if (ml.y > 0.0f && isfinite(ml.x)) g_max = max(g_max, ml.x);
        }
        float g_l = 0.0f;
        for (uint s = 0u; s < ns; ++s) {
            float2 ml = part_ml[base_slot + s];
            float ws = (ml.y > 0.0f && isfinite(ml.x)) ? exp(ml.x - g_max) : 0.0f;
            s_w[s] = ws;
            g_l = fma(ml.y, ws, g_l);
        }
        s_meta[0] = (g_l > 0.0f) ? (1.0f / g_l) : 0.0f;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint i = tid; i < d; i += 128u) {
        float ar = 0.0f, ae = 0.0f;
        for (uint s = 0u; s < ns; ++s) {
            float ws = s_w[s];
            ar = fma(part_rot[(base_slot + s) * ulong(d) + i], ws, ar);
            ae = fma(part_ex[(base_slot + s) * ulong(d) + i],  ws, ae);
        }
        s_tot_rot[i] = ar;
        s_tot_ex[i]  = ae;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const float inv_l = s_meta[0];
    device float* oh = out + ulong(hq) * ulong(d);
    if ((p.flags & 2u) != 0u) {
        device const float* rv = rot_v + ulong(hkv) * ulong(d) * ulong(d);
        for (uint c = tid; c < d; c += 128u) {
            float vu = 0.0f;
            for (uint r = 0u; r < d; ++r) vu = fma(rv[ulong(r) * ulong(d) + c], s_tot_rot[r], vu);
            oh[c] = (s_tot_ex[c] + vu) * inv_l;
        }
    } else {
        for (uint c = tid; c < d; c += 128u) oh[c] = (s_tot_ex[c] + s_tot_rot[c]) * inv_l;
    }
}

// ============================================================================
// 7. TQ2_QJL & TQ3_QJL Pack + Split-KV FlashDecoding GQA Attention
// ============================================================================

struct TqPackParams {
    uint  n_tokens;
    uint  n_head_kv;
    uint  d;
    uint  bits;
    uint  with_qjl;
    uint  _pad;
    ulong rot_seed;
    ulong jl_seed;
};

static inline void tg_apply_signs(threadgroup float* buf, uint d, ulong seed, uint tid, uint nthr) {
    for (uint i = tid; i < d; i += nthr) {
        ulong blk  = ulong(i >> 6);
        uint  bit  = i & 63u;
        ulong bits = splitmix64(seed ^ (blk * 0x517cc1b727220a95UL));
        if (((bits >> bit) & 1UL) == 0UL) buf[i] = -buf[i];
    }
}

static inline void tg_fwht(threadgroup float* buf, uint d, uint tid, uint nthr) {
    for (uint len = 1u; len < d; len <<= 1u) {
        for (uint i = tid; i < (d >> 1); i += nthr) {
            uint blk = i / len;
            uint j   = i - blk * len;
            uint idx = blk * (len << 1) + j;
            float a = buf[idx], b = buf[idx + len];
            buf[idx]       = a + b;
            buf[idx + len] = a - b;
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
}

static inline uchar tq_q2(float z) {
    if (z < K_TQ_B2[1]) return (z < K_TQ_B2[0]) ? 0u : 1u;
    return (z < K_TQ_B2[2]) ? 2u : 3u;
}

static inline uchar tq_q3(float z) {
    if (z < K_TQ_B3[3]) {
        if (z < K_TQ_B3[1]) return (z < K_TQ_B3[0]) ? 0u : 1u;
        return (z < K_TQ_B3[2]) ? 2u : 3u;
    }
    if (z < K_TQ_B3[5]) return (z < K_TQ_B3[4]) ? 4u : 5u;
    return (z < K_TQ_B3[6]) ? 6u : 7u;
}

kernel void tq_qjl_pack(
    device const float* src [[buffer(0)]],
    device uchar*       dst [[buffer(1)]],
    constant TqPackParams& p [[buffer(2)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s_u[256];
    threadgroup float s_r[256];
    threadgroup float s_norms[2];

    const uint tok = tgid.x;
    const uint hkv = tgid.y;
    const uint d   = p.d;
    if (tok >= p.n_tokens || hkv >= p.n_head_kv || (d != 64u && d != 128u && d != 256u)) return;

    const uint idx_b  = (p.bits == 2u) ? (d >> 2) : ((d * 3u) >> 3);
    const uint meta_b = p.with_qjl ? 4u : 2u;
    const uint qjl_b  = p.with_qjl ? (d >> 3) : 0u;
    const uint stride = meta_b + idx_b + qjl_b;

    device const float* x_in = src + (ulong(tok) * ulong(p.n_head_kv) + ulong(hkv)) * ulong(d);
    device uchar* out_p      = dst + (ulong(hkv) * ulong(p.n_tokens) + ulong(tok)) * ulong(stride);

    for (uint i = tid; i < d; i += 64u) s_u[i] = x_in[i];
    threadgroup_barrier(mem_flags::mem_threadgroup);

    if (tid == 0u) {
        float nsq = 0.0f;
        for (uint i = 0u; i < d; ++i) nsq = fma(s_u[i], s_u[i], nsq);
        s_norms[0] = sqrt(nsq);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const float norm_x = s_norms[0];
    if (norm_x <= 0.0f || !isfinite(norm_x)) {
        for (uint i = tid; i < stride; i += 64u) out_p[i] = 0u;
        return;
    }

    tg_apply_signs(s_u, d, p.rot_seed, tid, 64u);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    tg_fwht(s_u, d, tid, 64u);

    const float sqrt_d     = sqrt(float(d));
    const float inv_sqrt_d = 1.0f / sqrt_d;
    const float inv_scale  = inv_sqrt_d / norm_x;
    for (uint i = tid; i < d; i += 64u) s_u[i] *= inv_scale;
    threadgroup_barrier(mem_flags::mem_threadgroup);

    if (tid == 0u) write_fp16_le(out_p, norm_x);
    device uchar* idx_dst = out_p + meta_b;

    if (p.bits == 2u) {
        for (uint bi = tid; bi < (d >> 2); bi += 64u) {
            uint base = bi << 2;
            uchar packed = 0u;
            for (uint k = 0u; k < 4u; ++k) {
                uchar qv = tq_q2(s_u[base + k] * sqrt_d);
                packed |= uchar(qv << (k * 2u));
                if (p.with_qjl) s_r[base + k] = s_u[base + k] - K_TQ_C2[qv] * inv_sqrt_d;
            }
            idx_dst[bi] = packed;
        }
    } else {
        for (uint gi = tid; gi < (d >> 3); gi += 64u) {
            uint base = gi << 3;
            uint w = 0u;
            for (uint k = 0u; k < 8u; ++k) {
                uchar qv = tq_q3(s_u[base + k] * sqrt_d);
                w |= (uint(qv) << (k * 3u));
                if (p.with_qjl) s_r[base + k] = s_u[base + k] - K_TQ_C3[qv] * inv_sqrt_d;
            }
            device uchar* op = idx_dst + gi * 3u;
            op[0] = uchar(w & 0xFFu);
            op[1] = uchar((w >> 8) & 0xFFu);
            op[2] = uchar((w >> 16) & 0xFFu);
        }
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    if (p.with_qjl) {
        if (tid == 0u) {
            float rsq = 0.0f;
            for (uint i = 0u; i < d; ++i) rsq = fma(s_r[i], s_r[i], rsq);
            s_norms[1] = sqrt(rsq);
            write_fp16_le(out_p + 2u, s_norms[1]);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        device uchar* qjl_dst = out_p + 4u + idx_b;
        if (s_norms[1] <= 0.0f || !isfinite(s_norms[1])) {
            for (uint i = tid; i < (d >> 3); i += 64u) qjl_dst[i] = 0u;
        } else {
            tg_apply_signs(s_r, d, p.jl_seed, tid, 64u);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            tg_fwht(s_r, d, tid, 64u);
            for (uint bi = tid; bi < (d >> 3); bi += 64u) {
                uint base = bi << 3;
                uchar sb = 0u;
                for (uint k = 0u; k < 8u; ++k)
                    if (s_r[base + k] >= 0.0f) sb |= uchar(1u << k);
                qjl_dst[bi] = sb;
            }
        }
    }
}

struct TqDecodeParams {
    uint  n_head_q;
    uint  n_head_kv;
    uint  n_kv;
    uint  d;
    uint  k_bits;
    uint  k_with_qjl;
    float scale;
    uint  n_splits;
    ulong rot_seed;
    ulong jl_seed;
};

// Stage 1: Zero-Spill GQA Shared-KV Split-KV FlashDecoding for TQ2_QJL & TQ3_QJL!
// Grid: (n_head_kv * n_q_groups, n_splits, 1), TG: (128, 1, 1) = 4 simdgroups.
// Simdgroup sg owns query head (hq_base + sg) in pure float4 registers (ZERO spills!),
// while all 4 simdgroups cooperatively load TILE_T=16 K & FP16 V tokens ONCE into SRAM!
kernel void tq_qjl_attn_split(
    device const float* q        [[buffer(0)]],
    device const uchar* k_packed [[buffer(1)]],
    device const half*  v_fp16   [[buffer(2)]],
    device float2*      part_ml  [[buffer(3)]],
    device float*       part_acc [[buffer(4)]],
    constant TqDecodeParams& p   [[buffer(5)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint lane  [[thread_index_in_simdgroup]],
    uint sg    [[simdgroup_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s_q_tmp[256];      // 1 KiB FWHT scratch
    threadgroup uchar s_ktile[16 * 132]; // 2.1 KiB K tile (max 132 B/vec @ d=256)
    threadgroup half  s_vtile[16 * 128]; // 4.0 KiB V tile for d=128

    const uint gqa        = p.n_head_q / p.n_head_kv;
    const uint n_q_groups = (gqa + 3u) >> 2;
    const uint hkv        = tgid.x / n_q_groups;
    const uint q_grp      = tgid.x - hkv * n_q_groups;
    const uint split      = tgid.y;
    if (hkv >= p.n_head_kv || split >= p.n_splits) return;

    const uint hq_base    = hkv * gqa + q_grp * 4u;
    const uint n_q        = min(4u, gqa - q_grp * 4u);
    const bool sg_active  = (sg < n_q);
    const uint my_hq      = hq_base + (sg_active ? sg : 0u);
    const uint d          = p.d;
    if (d != 64u && d != 128u && d != 256u) return;
    const float inv_sqrt_d = 1.0f / sqrt(float(d));

    const uint idx_b  = (p.k_bits == 2u) ? (d >> 2) : ((d * 3u) >> 3);
    const uint meta_b = p.k_with_qjl ? 4u : 2u;
    const uint qjl_b  = p.k_with_qjl ? (d >> 3) : 0u;
    const uint stride = meta_b + idx_b + qjl_b;

    const uint chunk = (p.n_kv + p.n_splits - 1u) / p.n_splits;
    const uint t_beg = split * chunk;
    const uint t_end = min(t_beg + chunk, p.n_kv);

    const uint n_ep      = d >> 5;
    const uint base_i    = lane * n_ep;
    const float qjl_coeff = KILN_TQ_SQRT_PI_OVER_2 / float(d);

    device const uchar* kh_base = k_packed + ulong(hkv) * ulong(p.n_kv) * ulong(stride);
    device const half*  vh_base = v_fp16   + ulong(hkv) * ulong(p.n_kv) * ulong(d);

    float m_max = -INFINITY;
    float l_sum = 0.0f;

    if (d == 128u) {
        // Transform each of the n_q query heads and latch into each simdgroup's float4 regs
        float4 qrv = float4(0.0f);
        float4 qjv = float4(0.0f);
        for (uint qi = 0u; qi < n_q; ++qi) {
            device const float* qh = q + ulong(hq_base + qi) * 128UL;
            for (uint i = tid; i < 128u; i += 128u) s_q_tmp[i] = qh[i];
            threadgroup_barrier(mem_flags::mem_threadgroup);
            tg_apply_signs(s_q_tmp, 128u, p.rot_seed, tid, 128u);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            tg_fwht(s_q_tmp, 128u, tid, 128u);
            for (uint i = tid; i < 128u; i += 128u) s_q_tmp[i] *= inv_sqrt_d;
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (sg == qi) qrv = *(threadgroup const float4*)(s_q_tmp + base_i);
            if (p.k_with_qjl) {
                threadgroup_barrier(mem_flags::mem_threadgroup);
                tg_apply_signs(s_q_tmp, 128u, p.jl_seed, tid, 128u);
                threadgroup_barrier(mem_flags::mem_threadgroup);
                tg_fwht(s_q_tmp, 128u, tid, 128u);
                if (sg == qi) qjv = *(threadgroup const float4*)(s_q_tmp + base_i);
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }

        const float scale_l2e = p.scale * 1.4426950408889634f;
        float4 acc = float4(0.0f);
        for (uint t0 = t_beg; t0 < t_end; t0 += 16u) {
            const uint cnt = min(16u, t_end - t0);
            // Cooperatively load cnt K vectors (52 B or 68 B, both % 4 == 0) + cnt FP16 V vectors ONCE!
            const uint k_u32 = (cnt * stride) >> 2;
            device const uint* k_src = (device const uint*)(kh_base + ulong(t0) * ulong(stride));
            threadgroup uint*  k_dst = (threadgroup uint*)s_ktile;
            for (uint wi = tid; wi < k_u32; wi += 128u) k_dst[wi] = k_src[wi];

            const uint v_u4 = cnt * 16u; // 128 halfs = 16 uint4 per token
            device const uint4* v_src = (device const uint4*)(vh_base + ulong(t0) * 128UL);
            threadgroup uint4*  v_dst = (threadgroup uint4*)s_vtile;
            for (uint wi = tid; wi < v_u4; wi += 128u) v_dst[wi] = v_src[wi];
            threadgroup_barrier(mem_flags::mem_threadgroup);

            if (sg_active) {
                uint tl = 0u;
                for (; tl + 3u < cnt; tl += 4u) {
                    float logits[4];
                    #pragma unroll
                    for (uint k = 0u; k < 4u; ++k) {
                        threadgroup const uchar* kp = s_ktile + (tl + k) * stride;
                        const float norm_x = float(as_type<half>(*(threadgroup const ushort*)(kp + 0u)));
                        float dot_v = 0.0f;
                        if (norm_x > 0.0f) {
                            threadgroup const uchar* idx_src = kp + meta_b;
                            float4 kc;
                            if (p.k_bits == 2u) {
                                const uchar b = idx_src[lane];
                                kc = float4(K_TQ_C2[(b >> 0) & 3u], K_TQ_C2[(b >> 2) & 3u],
                                            K_TQ_C2[(b >> 4) & 3u], K_TQ_C2[(b >> 6) & 3u]);
                            } else {
                                uint grp = lane >> 1;
                                uint ho  = (lane & 1u) * 12u;
                                threadgroup const uchar* ip = idx_src + grp * 3u;
                                uint w = (uint(ip[0]) | (uint(ip[1]) << 8) | (uint(ip[2]) << 16)) >> ho;
                                kc = float4(K_TQ_C3[(w >> 0) & 7u], K_TQ_C3[(w >> 3) & 7u],
                                            K_TQ_C3[(w >> 6) & 7u], K_TQ_C3[(w >> 9) & 7u]);
                            }
                            dot_v = norm_x * inv_sqrt_d * simd_sum(dot(qrv, kc));
                            if (p.k_with_qjl) {
                                const float norm_r = float(as_type<half>(*(threadgroup const ushort*)(kp + 2u)));
                                if (norm_r > 0.0f) {
                                    threadgroup const uchar* qjl_src = kp + 4u + idx_b;
                                    uchar sb = qjl_src[lane >> 1] >> ((lane & 1u) * 4u);
                                    float4 ks = float4((sb & 1u) ? 1.0f : -1.0f, (sb & 2u) ? 1.0f : -1.0f,
                                                       (sb & 4u) ? 1.0f : -1.0f, (sb & 8u) ? 1.0f : -1.0f);
                                    dot_v = fma(norm_x * norm_r * qjl_coeff, simd_sum(dot(qjv, ks)), dot_v);
                                }
                            }
                        }
                        logits[k] = dot_v * scale_l2e;
                    }
                    const float m_blk = max(max(logits[0], logits[1]), max(logits[2], logits[3]));
                    const float m_new = max(m_max, m_blk);
                    const float alpha = isfinite(m_max) ? fast::exp2(m_max - m_new) : 0.0f;
                    const float w0 = fast::exp2(logits[0] - m_new);
                    const float w1 = fast::exp2(logits[1] - m_new);
                    const float w2 = fast::exp2(logits[2] - m_new);
                    const float w3 = fast::exp2(logits[3] - m_new);
                    l_sum = fma(l_sum, alpha, w0 + w1 + w2 + w3);
                    m_max = m_new;
                    acc *= alpha;
                    acc = fma(float4(*(threadgroup const half4*)(s_vtile + (tl + 0u) * 128u + base_i)), w0, acc);
                    acc = fma(float4(*(threadgroup const half4*)(s_vtile + (tl + 1u) * 128u + base_i)), w1, acc);
                    acc = fma(float4(*(threadgroup const half4*)(s_vtile + (tl + 2u) * 128u + base_i)), w2, acc);
                    acc = fma(float4(*(threadgroup const half4*)(s_vtile + (tl + 3u) * 128u + base_i)), w3, acc);
                }
                for (; tl < cnt; ++tl) {
                    threadgroup const uchar* kp = s_ktile + tl * stride;
                    const float norm_x = float(as_type<half>(*(threadgroup const ushort*)(kp + 0u)));
                    float dot_v = 0.0f;
                    if (norm_x > 0.0f) {
                        threadgroup const uchar* idx_src = kp + meta_b;
                        float4 kc;
                        if (p.k_bits == 2u) {
                            const uchar b = idx_src[lane];
                            kc = float4(K_TQ_C2[(b >> 0) & 3u], K_TQ_C2[(b >> 2) & 3u],
                                        K_TQ_C2[(b >> 4) & 3u], K_TQ_C2[(b >> 6) & 3u]);
                        } else {
                            uint grp = lane >> 1;
                            uint ho  = (lane & 1u) * 12u;
                            threadgroup const uchar* ip = idx_src + grp * 3u;
                            uint w = (uint(ip[0]) | (uint(ip[1]) << 8) | (uint(ip[2]) << 16)) >> ho;
                            kc = float4(K_TQ_C3[(w >> 0) & 7u], K_TQ_C3[(w >> 3) & 7u],
                                        K_TQ_C3[(w >> 6) & 7u], K_TQ_C3[(w >> 9) & 7u]);
                        }
                        dot_v = norm_x * inv_sqrt_d * simd_sum(dot(qrv, kc));
                        if (p.k_with_qjl) {
                            const float norm_r = float(as_type<half>(*(threadgroup const ushort*)(kp + 2u)));
                            if (norm_r > 0.0f) {
                                threadgroup const uchar* qjl_src = kp + 4u + idx_b;
                                uchar sb = qjl_src[lane >> 1] >> ((lane & 1u) * 4u);
                                float4 ks = float4((sb & 1u) ? 1.0f : -1.0f, (sb & 2u) ? 1.0f : -1.0f,
                                                   (sb & 4u) ? 1.0f : -1.0f, (sb & 8u) ? 1.0f : -1.0f);
                                dot_v = fma(norm_x * norm_r * qjl_coeff, simd_sum(dot(qjv, ks)), dot_v);
                            }
                        }
                    }
                    const float logit = dot_v * scale_l2e;
                    const float m_new = max(m_max, logit);
                    const float alpha = isfinite(m_max) ? fast::exp2(m_max - m_new) : 0.0f;
                    const float w     = fast::exp2(logit - m_new);
                    l_sum = fma(l_sum, alpha, w);
                    m_max = m_new;
                    const half4 vh = *(threadgroup const half4*)(s_vtile + tl * 128u + base_i);
                    acc = fma(acc, alpha, w * float4(vh));
                }
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }

        if (sg_active) {
            const ulong slot = ulong(my_hq) * ulong(p.n_splits) + ulong(split);
            if (lane == 0u) part_ml[slot] = float2(isfinite(m_max) ? (m_max * 0.6931471805599453f) : -INFINITY, l_sum);
            *(device float4*)(part_acc + slot * 128UL + base_i) = acc;
        }
    } else {
        // Generic d=64 / d=256 path
        float qr_reg[8], qjl_reg[8], acc[8];
        for (uint e = 0u; e < n_ep; ++e) { qr_reg[e] = 0.0f; qjl_reg[e] = 0.0f; acc[e] = 0.0f; }
        for (uint qi = 0u; qi < n_q; ++qi) {
            device const float* qh = q + ulong(hq_base + qi) * ulong(d);
            for (uint i = tid; i < d; i += 128u) s_q_tmp[i] = qh[i];
            threadgroup_barrier(mem_flags::mem_threadgroup);
            tg_apply_signs(s_q_tmp, d, p.rot_seed, tid, 128u);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            tg_fwht(s_q_tmp, d, tid, 128u);
            for (uint i = tid; i < d; i += 128u) s_q_tmp[i] *= inv_sqrt_d;
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (sg == qi) for (uint e = 0u; e < n_ep; ++e) qr_reg[e] = s_q_tmp[base_i + e];
            if (p.k_with_qjl) {
                threadgroup_barrier(mem_flags::mem_threadgroup);
                tg_apply_signs(s_q_tmp, d, p.jl_seed, tid, 128u);
                threadgroup_barrier(mem_flags::mem_threadgroup);
                tg_fwht(s_q_tmp, d, tid, 128u);
                if (sg == qi) for (uint e = 0u; e < n_ep; ++e) qjl_reg[e] = s_q_tmp[base_i + e];
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }
        if (sg_active) {
            for (uint t = t_beg; t < t_end; ++t) {
                device const uchar* kp = kh_base + ulong(t) * ulong(stride);
                const float norm_x = read_fp16_le(kp);
                float dot_v = 0.0f;
                if (norm_x > 0.0f) {
                    device const uchar* idx_src = kp + meta_b;
                    float mp = 0.0f;
                    for (uint e = 0u; e < n_ep; ++e) {
                        uint idx = base_i + e;
                        float cv;
                        if (p.k_bits == 2u) cv = K_TQ_C2[(uint(idx_src[idx >> 2]) >> ((idx & 3u) * 2u)) & 3u];
                        else {
                            device const uchar* ip = idx_src + (idx >> 3) * 3u;
                            uint w = uint(ip[0]) | (uint(ip[1]) << 8) | (uint(ip[2]) << 16);
                            cv = K_TQ_C3[(w >> ((idx & 7u) * 3u)) & 7u];
                        }
                        mp = fma(qr_reg[e], cv, mp);
                    }
                    dot_v = norm_x * inv_sqrt_d * simd_sum(mp);
                    if (p.k_with_qjl) {
                        const float norm_r = read_fp16_le(kp + 2u);
                        if (norm_r > 0.0f) {
                            device const uchar* qjl_src = kp + 4u + idx_b;
                            float qp = 0.0f;
                            for (uint e = 0u; e < n_ep; ++e) {
                                uint idx = base_i + e;
                                qp = fma(qjl_reg[e], ((qjl_src[idx >> 3] >> (idx & 7u)) & 1u) ? 1.0f : -1.0f, qp);
                            }
                            dot_v = fma(norm_x * norm_r * qjl_coeff, simd_sum(qp), dot_v);
                        }
                    }
                }
                const float logit = dot_v * p.scale;
                const float m_new = max(m_max, logit);
                const float alpha = isfinite(m_max) ? exp(m_max - m_new) : 0.0f;
                const float w     = exp(logit - m_new);
                l_sum = fma(l_sum, alpha, w);
                m_max = m_new;
                device const half* vp = vh_base + ulong(t) * ulong(d) + base_i;
                for (uint e = 0u; e < n_ep; ++e) acc[e] = fma(acc[e], alpha, w * float(vp[e]));
            }
            const ulong slot = ulong(my_hq) * ulong(p.n_splits) + ulong(split);
            if (lane == 0u) part_ml[slot] = float2(m_max, l_sum);
            for (uint e = 0u; e < n_ep; ++e) part_acc[slot * ulong(d) + base_i + e] = acc[e];
        }
    }
}

kernel void tq_qjl_attn_reduce(
    device const float2* part_ml  [[buffer(0)]],
    device const float*  part_acc [[buffer(1)]],
    device float*        out      [[buffer(2)]],
    constant TqDecodeParams& p    [[buffer(3)]],
    uint tid  [[thread_index_in_threadgroup]],
    uint tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s_w[64];
    threadgroup float s_meta[1];

    const uint hq = tgid;
    if (hq >= p.n_head_q) return;
    const uint d  = p.d;
    if (d != 64u && d != 128u && d != 256u) return;
    const uint ns = p.n_splits;
    const ulong base_slot = ulong(hq) * ulong(ns);

    if (tid == 0u) {
        float g_max = -INFINITY;
        for (uint s = 0u; s < ns; ++s) {
            float2 ml = part_ml[base_slot + s];
            if (ml.y > 0.0f && isfinite(ml.x)) g_max = max(g_max, ml.x);
        }
        float g_l = 0.0f;
        for (uint s = 0u; s < ns; ++s) {
            float2 ml = part_ml[base_slot + s];
            float ws = (ml.y > 0.0f && isfinite(ml.x)) ? exp(ml.x - g_max) : 0.0f;
            s_w[s] = ws;
            g_l = fma(ml.y, ws, g_l);
        }
        s_meta[0] = (g_l > 0.0f) ? (1.0f / g_l) : 0.0f;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const float inv_l = s_meta[0];
    device float* oh = out + ulong(hq) * ulong(d);
    for (uint i = tid; i < d; i += 128u) {
        float a = 0.0f;
        for (uint s = 0u; s < ns; ++s) a = fma(part_acc[(base_slot + s) * ulong(d) + i], s_w[s], a);
        oh[i] = a * inv_l;
    }
}

// ============================================================================
// 8. Peak FP16 Metal 4 TensorOps GEMM Reference (M5 Pro Neural Accelerators)
// ============================================================================

kernel void fp16_gemm_mpp(
    device half*  A [[buffer(0)]],
    device half*  B [[buffer(1)]],
    device float* C [[buffer(2)]],
    constant MatmulParams& p [[buffer(3)]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    auto tA = tensor<device half,  dextents<int32_t, 2>, tensor_inline>(
        A, dextents<int32_t, 2>(int(p.K), int(p.M)));
    auto tB = tensor<device half,  dextents<int32_t, 2>, tensor_inline>(
        B, dextents<int32_t, 2>(int(p.K), int(p.N)));
    auto tC = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        C, dextents<int32_t, 2>(int(p.N), int(p.M)));

    constexpr auto desc = matmul2d_descriptor(
        64, 64, static_cast<int>(dynamic_extent), false, true, false);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto sA = tA.slice(0, int(tgid.y) * 64);
    auto sB = tB.slice(0, int(tgid.x) * 64);
    auto sC = tC.slice(int(tgid.x) * 64, int(tgid.y) * 64);
    op.run(sA, sB, sC);
}

// ============================================================================
// 9. Salamander PQ4_2 Octo-16 (144 B / 256 elems, H_128 * D Rademacher FWHT)
// ============================================================================

constant char K_PQ4_2_SIGNED_LUT[16][16] = {
    {  1,  1,  2,  3,  4,  5,  6,   8, -1,  -1,  -2,  -3,  -4,  -5,  -6,   -8 },
    {  1,  3,  6,  8, 11, 14, 18,  23, -1,  -3,  -6,  -8, -11, -14, -18,  -23 },
    {  2,  5,  8, 12, 16, 21, 26,  35, -2,  -5,  -8, -12, -16, -21, -26,  -35 },
    {  2,  7, 11, 16, 21, 27, 35,  47, -2,  -7, -11, -16, -21, -27, -35,  -47 },
    {  3,  8, 13, 19, 25, 32, 41,  54, -3,  -8, -13, -19, -25, -32, -41,  -54 },
    {  3,  9, 15, 22, 29, 37, 47,  62, -3,  -9, -15, -22, -29, -37, -47,  -62 },
    {  3, 10, 16, 23, 30, 39, 50,  66, -3, -10, -16, -23, -30, -39, -50,  -66 },
    {  3, 10, 17, 24, 32, 41, 53,  70, -3, -10, -17, -24, -32, -41, -53,  -70 },
    {  4, 11, 18, 26, 34, 43, 56,  74, -4, -11, -18, -26, -34, -43, -56,  -74 },
    {  4, 11, 19, 27, 36, 46, 59,  78, -4, -11, -19, -27, -36, -46, -59,  -78 },
    {  4, 12, 21, 30, 39, 50, 65,  85, -4, -12, -21, -30, -39, -50, -65,  -85 },
    {  5, 14, 23, 32, 43, 55, 71,  93, -5, -14, -23, -32, -43, -55, -71,  -93 },
    {  5, 15, 24, 35, 46, 59, 76, 101, -5, -15, -24, -35, -46, -59, -76, -101 },
    {  5, 16, 26, 38, 50, 64, 82, 109, -5, -16, -26, -38, -50, -64, -82, -109 },
    {  6, 17, 28, 40, 53, 68, 88, 116, -6, -17, -28, -40, -53, -68, -88, -116 },
    {  6, 18, 30, 43, 57, 73, 94, 124, -6, -18, -30, -43, -57, -73, -94, -124 },
};

kernel void fwht_rademacher_128_f32(
    device const float* x [[buffer(0)]],
    device float*       y [[buffer(1)]],
    constant FwhtParams& p [[buffer(2)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup float s[128];
    const uint blk = tgid.x;
    const uint row = tgid.y;
    const ulong base = ulong(row) * ulong(p.K) + ulong(blk) * 128UL;
    float v = x[base + tid];
    const ulong sgn = (tid < 64u) ? 0xD23F7632D5A3CC0CUL : 0xF06A95C1AD97C152UL;
    if (((sgn >> (tid & 63u)) & 1UL) != 0UL) v = -v;
    s[tid] = v;
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint stride = 1u; stride < 128u; stride <<= 1u) {
        if (tid < 64u) {
            const uint block = tid / stride;
            const uint j     = tid - block * stride;
            const uint idx   = block * (stride << 1) + j;
            const float a = s[idx], b = s[idx + stride];
            s[idx]          = a + b;
            s[idx + stride] = a - b;
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    y[base + tid] = s[tid] * 0.08838834764831844f; // 1 / sqrt(128)
}

kernel void pq4_2_octo16_gemv_f32(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint lane [[thread_index_in_simdgroup]],
    uint sg   [[simdgroup_index_in_threadgroup]],
    uint tgid [[threadgroup_position_in_grid]])
{
    const uint row_base = tgid * 16u + sg * 4u;
    if (row_base >= p.N) return;

    const uint  n_blocks  = p.K >> 8;
    const ulong row_bytes = ulong(n_blocks) * 144UL;
    const bool v1 = (row_base + 1u < p.N);
    const bool v2 = (row_base + 2u < p.N);
    const bool v3 = (row_base + 3u < p.N);

    device const uchar* r0 = w_pq4 + ulong(row_base) * row_bytes;
    device const uchar* r1 = v1 ? (r0 + row_bytes) : r0;
    device const uchar* r2 = v2 ? (r0 + row_bytes * 2UL) : r0;
    device const uchar* r3 = v3 ? (r0 + row_bytes * 3UL) : r0;

    const uint s  = lane >> 2;          // micro-block 0..7
    const uint j2 = (lane & 3u) << 1;   // byte offset 0,2,4,6 inside 8B micro-block

    float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;

    for (uint ib = 0u; ib < n_blocks; ++ib) {
        const ulong boff = ulong(ib) * 144UL;
        #pragma unroll
        for (uint h = 0u; h < 2u; ++h) {
            const uint k_base = (ib << 8) + (h << 7) + (s << 4);
            const float2 xl = *(device const float2*)(x_rot + k_base + j2);
            const float2 xh = *(device const float2*)(x_rot + k_base + 8u + j2);
            const uint q_off = 16u + (h << 6) + (s << 3) + j2;
            {
                device const uchar* bp = r0 + boff;
                const float d = *(device const float*)(bp + (h << 2));
                const uint sc = (*(device const uint*)(bp + 8u + (h << 2)) >> (s << 2)) & 0xFu;
                const ushort q2 = *(device const ushort*)(bp + q_off);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc0 = fma(fma(float(K_PQ4_2_SIGNED_LUT[sc][qa & 0xFu]), xl.x,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qb & 0xFu]), xl.y,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qa >> 4]),   xh.x,
                               float(K_PQ4_2_SIGNED_LUT[sc][qb >> 4])  * xh.y))), d, acc0);
            }
            if (v1) {
                device const uchar* bp = r1 + boff;
                const float d = *(device const float*)(bp + (h << 2));
                const uint sc = (*(device const uint*)(bp + 8u + (h << 2)) >> (s << 2)) & 0xFu;
                const ushort q2 = *(device const ushort*)(bp + q_off);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc1 = fma(fma(float(K_PQ4_2_SIGNED_LUT[sc][qa & 0xFu]), xl.x,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qb & 0xFu]), xl.y,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qa >> 4]),   xh.x,
                               float(K_PQ4_2_SIGNED_LUT[sc][qb >> 4])  * xh.y))), d, acc1);
            }
            if (v2) {
                device const uchar* bp = r2 + boff;
                const float d = *(device const float*)(bp + (h << 2));
                const uint sc = (*(device const uint*)(bp + 8u + (h << 2)) >> (s << 2)) & 0xFu;
                const ushort q2 = *(device const ushort*)(bp + q_off);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc2 = fma(fma(float(K_PQ4_2_SIGNED_LUT[sc][qa & 0xFu]), xl.x,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qb & 0xFu]), xl.y,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qa >> 4]),   xh.x,
                               float(K_PQ4_2_SIGNED_LUT[sc][qb >> 4])  * xh.y))), d, acc2);
            }
            if (v3) {
                device const uchar* bp = r3 + boff;
                const float d = *(device const float*)(bp + (h << 2));
                const uint sc = (*(device const uint*)(bp + 8u + (h << 2)) >> (s << 2)) & 0xFu;
                const ushort q2 = *(device const ushort*)(bp + q_off);
                const uchar qa = uchar(q2 & 0xFFu), qb = uchar(q2 >> 8);
                acc3 = fma(fma(float(K_PQ4_2_SIGNED_LUT[sc][qa & 0xFu]), xl.x,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qb & 0xFu]), xl.y,
                           fma(float(K_PQ4_2_SIGNED_LUT[sc][qa >> 4]),   xh.x,
                               float(K_PQ4_2_SIGNED_LUT[sc][qb >> 4])  * xh.y))), d, acc3);
            }
        }
    }

    acc0 = simd_sum(acc0);
    if (v1) acc1 = simd_sum(acc1);
    if (v2) acc2 = simd_sum(acc2);
    if (v3) acc3 = simd_sum(acc3);

    if (lane == 0u) {
        y[row_base + 0u] = acc0;
        if (v1) y[row_base + 1u] = acc1;
        if (v2) y[row_base + 2u] = acc2;
        if (v3) y[row_base + 3u] = acc3;
    }
}

kernel void pq4_2_octo16_gemm_mpp(
    device const uchar* w_pq4 [[buffer(0)]],
    device const float* x_rot [[buffer(1)]],
    device float*       y     [[buffer(2)]],
    constant MatmulParams& p  [[buffer(3)]],
    uint tid   [[thread_index_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]])
{
    threadgroup half sX[64 * 32]; // 4 KiB
    threadgroup half sW[64 * 32]; // 4 KiB -> 8 KiB total (peak occupancy on M5 Pro!)

    const uint m0 = tgid.y * 64u;
    const uint n0 = tgid.x * 64u;
    const uint n_blocks = p.K >> 8;
    const ulong row_bytes = ulong(n_blocks) * 144UL;

    auto tX = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sX, extents<int32_t, 32, 64>());
    auto tW = tensor<threadgroup half, extents<int32_t, 32, 64>, tensor_inline>(
        sW, extents<int32_t, 32, 64>());

    constexpr auto desc = matmul2d_descriptor(
        64, 64, 32, false, true, false, matmul2d_descriptor::mode::multiply_accumulate);
    matmul2d<desc, execution_simdgroups<4>> op;

    auto c_tile = op.get_destination_cooperative_tensor<decltype(tX), decltype(tW), float>();
    for (ushort i = 0; i < c_tile.get_capacity(); ++i) {
        if (c_tile.is_valid_element(i)) c_tile[i] = 0.0f;
    }

    const uint r_local = tid >> 1;          // 0..63
    const uint c_base  = (tid & 1u) * 16u;  // 0 or 16 -> exact 16-elem micro-block!

    for (uint k0 = 0u; k0 < p.K; k0 += 32u) {
        const uint gm = m0 + r_local;
        threadgroup half4* dst_x4 = (threadgroup half4*)(sX + r_local * 32u + c_base);
        if (gm < p.M) {
            device const float4* xp4 = (device const float4*)(x_rot + ulong(gm) * ulong(p.K) + ulong(k0 + c_base));
            dst_x4[0] = half4(xp4[0]); dst_x4[1] = half4(xp4[1]);
            dst_x4[2] = half4(xp4[2]); dst_x4[3] = half4(xp4[3]);
        } else {
            dst_x4[0] = half4(0.0h); dst_x4[1] = half4(0.0h);
            dst_x4[2] = half4(0.0h); dst_x4[3] = half4(0.0h);
        }

        const uint gn = n0 + r_local;
        threadgroup half* dst_w = sW + r_local * 32u + c_base;
        if (gn < p.N) {
            const uint kk = k0 + c_base;
            const uint ib = kk >> 8;
            const uint h  = (kk >> 7) & 1u;
            const uint s  = (kk >> 4) & 7u;
            device const uchar* bp = w_pq4 + ulong(gn) * row_bytes + ulong(ib) * 144UL;
            const float d  = *(device const float*)(bp + (h << 2));
            const uint  sc = (*(device const uint*)(bp + 8u + (h << 2)) >> (s << 2)) & 0xFu;
            const uint2 q8 = *(device const uint2*)(bp + 16u + (h << 6) + (s << 3));
            #pragma unroll
            for (uint j = 0u; j < 4u; ++j) {
                uchar b = uchar((q8.x >> (j << 3)) & 0xFFu);
                dst_w[j]      = half(float(K_PQ4_2_SIGNED_LUT[sc][b & 0xFu]) * d);
                dst_w[j + 8u] = half(float(K_PQ4_2_SIGNED_LUT[sc][b >> 4])   * d);
            }
            #pragma unroll
            for (uint j = 0u; j < 4u; ++j) {
                uchar b = uchar((q8.y >> (j << 3)) & 0xFFu);
                dst_w[j + 4u]  = half(float(K_PQ4_2_SIGNED_LUT[sc][b & 0xFu]) * d);
                dst_w[j + 12u] = half(float(K_PQ4_2_SIGNED_LUT[sc][b >> 4])   * d);
            }
        } else {
            threadgroup half4* dw4 = (threadgroup half4*)dst_w;
            dw4[0] = half4(0.0h); dw4[1] = half4(0.0h);
            dw4[2] = half4(0.0h); dw4[3] = half4(0.0h);
        }

        threadgroup_barrier(mem_flags::mem_threadgroup);
        op.run(tX, tW, c_tile);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    auto tY = tensor<device float, dextents<int32_t, 2>, tensor_inline>(
        y, dextents<int32_t, 2>(int(p.N), int(p.M)));
    auto sY = tY.slice(int(n0), int(m0));
    c_tile.store(sY);
}
