# CDNA3 Training, QAT, and RLVR Primitives (`libkiln_coll` & `libkiln_ops`)

`kiln` ships two pure ISO C11 primitive libraries with zero ROCm, HIP, or LLVM runtime dependencies targeting AMD Instinct CDNA3 (`gfx942`) and multi-GPU XGMI systems:

- **`libkiln_coll` (`kiln::coll`, [include/kiln/coll.h](../include/kiln/coll.h)):** Direct GPU-to-GPU XGMI P2P collectives over peer-mapped HBM staging buffers (both single-process `kiln_coll_group` and cross-process KFD dma-buf IPC `kiln_coll_ipc`), full-duplex asynchronous KFD `SDMA_XGMI` queues (`kiln_kfd_sdma_copy_async` / `kiln_kfd_sdma_wait_idle`), and deterministic rank-order CDNA3 reduction kernels.
- **`libkiln_ops` (`kiln::ops`, [include/kiln/ops.h](../include/kiln/ops.h)):** 67 cleanroom CDNA3 (`gfx942`) kernels covering dense/2:4-sparse FP8/BF16 GEMM (BF16 & F32 outputs, `NT`/`NN`/`TN` MFMA), zero-CPU-sync MoE + fused LoRA Fwd+Bwd, Cut-Cross-Entropy + Top-K distillation + Rho-1 selective backprop, FlashAttention Fwd+Bwd, Embedding/Norm/RoPE/SwiGLU/ReLU²/Transpose/GradClip autograd primitives, bit-exact stochastic-rounding and quantized optimizers (including FP32-MFMA Polar Express Muon/Dion3), QuEST/GSQ QAT, and in-VRAM RLVR rollout kernels.

Every `libkiln_ops` operation submits through `kiln_gpu_launch_kernel_async()`, so complete training steps and autoregressive rollout loops capture transparently into single-packet `kiln_gpu_graph` (`PM4_IB`) replays.

## 1. Linking & Offline Verification

### CMake
```cmake
find_package(kiln REQUIRED)
target_link_libraries(my_trainer PRIVATE kiln::ops kiln::coll kiln::gpu)
```

### `pkg-config`
```bash
cc -O2 trainer.c $(pkg-config --cflags --libs kiln) -o trainer
```

### Offline Kernel Verification (No GPU Required)
All 70 embedded CDNA3 kernels (`3` in `libkiln_coll` + `67` in `libkiln_ops`) can be assembled and statically checked by `kiln_gfx9_check_hazards()` on any CPU host:

```c
uint32_t coll_k = 0, coll_h = 0;
kiln_coll_verify_kernels(&coll_k, &coll_h); /* 3 kernels, 0 hazards */

struct kiln_ops_verify_report rep;
kiln_ops_verify_all_kernels(&rep); /* 67/67 assembled, 0 hazards */
```

## 2. `libkiln_coll` — Direct XGMI P2P Collectives

Replaces host-bounced TCP/IPC collectives for multi-GPU Data Parallel (DP), ZeRO 1–3, Tensor Parallel (TP), and Expert Parallel (EP):

| Primitive | Purpose | Execution Path (2×–8× XGMI) |
| --- | --- | --- |
| `kiln_coll_group_create` / `info` | Discover XGMI hive & full-mesh topology, allocate per-rank peer-mapped HBM staging, create `SDMA_XGMI` queues | Direct XGMI full-mesh on CDNA3; clean host-staged fallback on non-XGMI systems |
| `kiln_coll_buffer_alloc` / `address` | Allocate rank-owned HBM peer-mapped into all ranks | Zero-copy P2P virtual addresses across all peers |
| `kiln_coll_allreduce_f32` / `bf16` | Deterministic rank-order `SUM` / `MEAN` (`0 + 1 + ... + (W-1)`) | Bit-identical across all ranks; FP32 accumulation for BF16 |
| `kiln_coll_allreduce_f32_p2p` | Zero-copy AllReduce directly over `kiln_coll_buffer` | Peer-load CDNA3 reduction kernel directly over XGMI |
| `kiln_coll_reduce_scatter_f32` | Deterministic rank-order shard reduction for ZeRO-2/3 | Sharded P2P reduction with zero extra copies |
| `kiln_coll_allgather` | Parameter / activation gathering for ZeRO-3 & TP | Full-duplex parallel `kiln_kfd_sdma_copy_async()` |
| `kiln_coll_ep_alltoall_v` | Variable-length token dispatch & combine for MoE EP | Full-duplex XGMI SDMA with zero host-RAM bounce |
| `kiln_coll_ipc_*` | Cross-process multi-GPU `AllReduce`, `ReduceScatter`, `AllGather`, `Broadcast`, `AllToAll-v` | KFD dma-buf export/import over Unix sockets (`SCM_RIGHTS`) with SHM fallback |

## 3. `libkiln_ops` — Training, QAT & RLVR Primitives

### Module 1: Dense BF16, Dense FP8, 2:4 Sparse FP8 (`v_smfmac`) & Zero-Sync MoE + LoRA
- **`kiln_ops_gemm_bf16`:** Supports `NT`, `NN`, `TN` (Fwd, `dX`, `dW`) with `v_mfma_f32_16x16x16bf16_1k` fast path and optional bias / SiLU / ReLU² epilogues.
- **`kiln_ops_gemm_fp8`:** 8-wave `256×256×128` `v_mfma_f32_16x16x32_fp8_fp8` fast path (BF16 output, optional fused Bias+SiLU) plus arbitrary-shape general kernel.
- **`kiln_ops_prune_2to4_fp8` & `kiln_ops_gemm_sparse_fp8`:** On-GPU 2:4 structured magnitude pruner + 2-bit index metadata packer paired with 8-wave `v_smfmac_f32_16x16x64_fp8_fp8` weight-sparse GEMM (activations stay 100% dense).
- **`kiln_ops_moe_plan`:** Zero-CPU-sync 3-stage GPU Token-to-Expert Planner (atomic histogram -> exclusive prefix sum + zero-scratch counter reset -> atomic scatter) that eliminates host synchronizations from `torch.nonzero` / `argsort` routing loops.
- **`kiln_ops_grouped_moe_gemm` & `kiln_ops_grouped_moe_bwd`:** Executes grouped expert projections plus optional fused LoRA `A`/`B` adapters Fwd (`y = x @ W[e]^T + scale * ((x @ A[e]^T) @ B[e]^T)`) and deterministic Bwd (`dX`, `dW`, `dLoRA_A`, `dLoRA_B`) directly from GPU `expert_offsets` and optional `sorted_tokens` (`NULL` uses identity slot indexing for zero-sync Down projections).
- **`kiln_ops_moe_combine_fwd` / `bwd`:** Deterministic top-K weighted combine and scatter-gradient (zero atomics).

### Module 2: Cut-Cross-Entropy (CCE), Top-K Distillation & Rho-1 Selective Backprop
- **`kiln_ops_cut_cross_entropy_fb`:** Tiled vocabulary Fwd+Bwd with **zero `[T, V]` HBM logits materialization** (supports `262k+` vocabularies with `O(T)` scratch), fused Top-K teacher KL/JSD distillation, and Rho-1 token-weight early-out skipping.
- **`kiln_ops_cross_entropy_bf16_fb`:** Single-pass fused BF16 Cross-Entropy Fwd+Bwd for materialized logits with optional Rho-1 mask.
- **`kiln_ops_rho1_mask`:** Excess-loss selective token gradient weighting (`loss - ref_loss >= threshold`).

### Module 3: FlashAttention, Norms, RoPE, Activations & Mixture-of-Depths (MoD)
- **`kiln_ops_flash_attn_fwd` / `bwd`:** Online-softmax FlashAttention Fwd + zero-atomic deterministic Bwd (`dQ`, `dK`, `dV`) with GQA, causal masking, sliding-window attention (YaRN), and packed-sequence document-ID block-diagonal masking.
- **`kiln_ops_rmsnorm_fwd` / `bwd`:** Fused RMSNorm Fwd + 2-stage `dx` + `dw` Bwd.
- **`kiln_ops_rope_fwd` / `bwd`**, **`kiln_ops_swiglu_fwd` / `bwd`**, **`kiln_ops_relu2_fwd` / `bwd`**.
- **`kiln_ops_mod_compact` / `scatter_add`:** Mixture-of-Depths token compaction and router-weighted residual scatter-add.
- **Autograd & Tensor Glue:** `kiln_ops_embedding_fwd` / `bwd` (deterministic scatter-add), `kiln_ops_add` (residual / grad accumulation), `kiln_ops_cast` (`F32` ↔ `BF16` RNE), `kiln_ops_grad_norm_sq` & `kiln_ops_scale` (GPU L2 gradient clipping), and `kiln_ops_transpose_bshd` (`[B, S, H, D]` ↔ `[B, H, S, D]`).

### Module 4: Quantized & Polar Express Optimizers (`kiln_ops_opt_step_ex`)
Exports inline CPU reference helpers (`SplitMix64` stateless RNG, `BF16+SR`, 8-bit sqrt-companded SR, NF4, 4-bit ZIP-SR, Polar Express 5-step + asymptotic coefficients, Cautious Weight Decay) and executes them bit-identically on CDNA3:

- `KILN_OPT_ADAMW` (FP32 / BF16+SR, Cautious, CWD)
- `KILN_OPT_ADAMW8BIT` (8-bit blockwise sqrt-companded SR)
- `KILN_OPT_ADAMW4BIT` (4-bit NF4 `m` + 4-bit `ZIP-SR` `v`)
- `KILN_OPT_LION8BIT` / `KILN_OPT_LION4BIT` (single-state blockwise quantized Lion)
- `KILN_OPT_MEQMUON` / `KILN_OPT_NORMUON` / `KILN_OPT_DION3` (on-GPU 5/7-step Polar Express Gram Newton-Schulz orthogonalization + Dion3 error-feedback momentum)

All elementwise kernels accept `elem_offset`, `seed`, `salt`, and `step` so ZeRO-sharded updates produce bit-identical `SplitMix64` stochastic rounding streams regardless of world size.

### Module 5: QuEST / GSQ QAT & RLVR Rollout Turbocharger
- **`kiln_ops_hadamard_fht`:** Self-inverse normalized Fast Walsh-Hadamard Transform (block 64/128 via `ds_bpermute_b32`, zero LDS).
- **`kiln_ops_quest_gsq_fwd` / `bwd`:** QuEST 1.58-bit ternary / INT4 fake-quantize + trust-region STE and GSQ temperature-annealed SmoothSign (`sech^2`) STE.
- **`kiln_ops_repack_bf16_to_q4` / `bf16_to_fp8`:** Zero-copy in-VRAM post-step weight repackers so RLVR rollout generation starts immediately without checkpoint save/reload or CPU staging.
- **`kiln_ops_cispo_kl_loss`:** Tiled vocabulary Fused CISPO / DAPO / GRPO policy-gradient + Schulman K3-KL objective with **zero `[G*T, V]` HBM logits materialization**, writing `d_hidden` directly.
- **`kiln_ops_decode_q4_gemv`**, **`kiln_ops_decode_ffn_q4_swiglu`**, **`kiln_ops_decode_gqa_flash`:** `PM4_IB`-capturable Q4 decode and cooperative Split-K GQA FlashDecoding primitives for fast on-policy rollouts.

## 4. Mapping to Training & Post-Training Pipelines

| Training Pipeline Component | `kiln` Primitive |
| --- | --- |
| Multi-GPU DP / ZeRO-1..3 / EP collectives | `kiln_coll_allreduce_{f32,bf16,f32_p2p}`, `reduce_scatter_f32`, `allgather`, `ep_alltoall_v`, `kiln_coll_ipc_*` |
| Quantized / orthogonalized optimizers | `kiln_ops_opt_step_ex` (`ADAMW`, `8BIT`, `4BIT`, `LION*`, `MEQMUON`, `NORMUON`, `DION3`) |
| Grouped MoE + fused LoRA adapters | `kiln_ops_moe_plan` + `kiln_ops_grouped_moe_gemm` / `bwd` (zero CPU sync) |
| Large vocab (`262k+`) CE + Top-K KL / JSD | `kiln_ops_cut_cross_entropy_fb` + `kiln_ops_rho1_mask` |
| Sliding-window / packed docs / MoD | `kiln_ops_flash_attn_{fwd,bwd}` + `kiln_ops_mod_{compact,scatter_add}` |
| 1.58-bit & INT4 QAT | `kiln_ops_hadamard_fht` + `kiln_ops_quest_gsq_{fwd,bwd}` |
| On-policy RLVR (CISPO/DAPO/GRPO) | `kiln_ops_repack_bf16_to_q4` + `decode_*` (`PM4_IB`) + `kiln_ops_cispo_kl_loss` |

See [Benchmarks](benchmarks.md#3-frontier-training-qat--rlvr-primitives-libkiln_coll--libkiln_ops) for measured 2× MI325X performance numbers.
