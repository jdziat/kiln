# Benchmarks

All numbers on this page were measured directly on live silicon:

- **AMD Ryzen AI Max+ 395 (Strix Halo):** Radeon 8060S (`1002:1586`, `gfx1151`, 40 CUs @ 2900 MHz, 32 MiB MALL), AMD XDNA2 (`1022:17f0`, 8×6 AIE2P array, 50 TOPS), 16C/32T Zen 5, 128 GB unified LPDDR5X-8000, Linux `6.17.0-14-generic`
- **2× AMD Instinct MI325X (CDNA3):** `2× 1002:74a5` (`gfx942`, 304 CUs / 8 XCCs @ 2100 MHz each), `512 GiB` total HBM3E (`256 GiB` CPU-visible large-BAR per GPU), `64 GB/s` direct XGMI P2P interconnect, Linux DRM `3.64`
- **NVIDIA DGX Spark (GB10 Grace Blackwell):** `10de:2e12` (`sm_121`, 48 SMs / 4 GPCs), 20-core `aarch64` Grace CPU, 128 GB unified LPDDR5X, Driver `595.99.02` (zero `libcuda.so`, zero CUDA Toolkit)
- **1× & 2× NVIDIA RTX PRO 6000 Blackwell:** Workstation (`10de:2bb1`, Driver `610.43.02`) & 2× Server (`10de:2bb5`, Driver `610.57.04`), `sm_120`, 188 SMs / 12 GPCs, `96 GiB` GDDR7 VRAM each, UVM PCIe P2P (zero `libcuda.so`, zero NCCL)

## 1. Runtime & Compiler Microbenchmarks (`kiln-bench`)

### Strix Halo (`gfx1151` + XDNA2)

Measured with `./build/kiln-bench --iters 1000 --fixtures build/fixtures`:

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX11 assemble + ELF64 code object | **42.55 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **4.51 µs** mean (p50 `4.48 µs`, p99 `4.92 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.15 µs / kernel** (**465,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU synchronous dispatch (DRM PM4 CS) | **15.28 µs** mean | Cached persistent DRM context + mapped IB |
| GPU SDMA 64 MiB linear copy (batched IB) | **73.98 GB/s** (`0.91 ms`) | Multi-packet single IB |
| NPU 16 MiB DMA passthrough (1 column) | **8.66 GB/s** (`1.94 ms`) | Zero-copy GPU↔NPU DMA-BUF |
| NPU 8-column bf16 GEMM (`512³`) | **1.41 TFLOPS** (`190.03 µs`) | Built entirely from in-repo AIE2P toolchain |

### 2× AMD Instinct MI325X (`gfx942`, CDNA3)

Measured with `./build/kiln-bench` and `./build/kiln-gpu-xgmi-p2p-test`:

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX942 assemble + ELF64 code object | **46.08 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **8.74 µs** mean (p50 `8.65 µs`, p99 `10.99 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.33 µs / kernel** (**429,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU SDMA 4.4.2 64 MiB HBM3E copy (batched IB) | **56.67 GB/s** (`1.18 ms`) | Single-engine SDMA linear copy |
| 2× GPU XGMI SDMA P2P 64 MiB HBM3E→HBM3E copy | **49.03 GB/s** | Direct GPU0→GPU1 peer-mapped HBM over `KFD_IOC_QUEUE_TYPE_SDMA_XGMI` |

### NVIDIA DGX Spark (`GB10`, `sm_121`, `aarch64`) & RTX PRO 6000 Blackwell (`sm_120`)

Measured with `./build/kiln-bench --iters 1000` and `./build/kiln-coll-live-test` (zero `libcuda.so`, zero CUDA Toolkit, zero NCCL):

| Benchmark | DGX Spark GB10 (`sm_121`, R595) | RTX PRO 6000 WS (`sm_120`, R610) | 2× RTX PRO 6000 Server (`sm_120`, R610) |
| --- | ---: | ---: | ---: |
| Cleanroom IR → PTX (`806 B`, 0 external tools) | **157.58–161.08 µs** | **30.87 µs** | **102.03 µs** |
| GPU sync dispatch (QMDv5 BAR0 doorbell) | **6.21 µs** (`p50 6.21`, `p99 6.42`) | **5.01 µs** (BAR1 WC VRAM) | **20.90 µs** (`p50 20.74`, `p99 22.86`) |
| GPU chained async dispatch (512 kernels) | **2.21 µs/k** (**452k/s**) | **1.16 µs/k** (**862k/s**) | **16.00 µs/k** (63k/s) |
| GPU QMDv5 hardware-chained graph (512 kernels) | **1.100 µs/k** (`563.40 µs`) | **0.438 µs/k** (`224.2 µs` noop / `288.8 µs` add1) | **2.324 µs/k** (`1189.71 µs`) |
| Copy Engine 64 MiB copy | **17.78–20.42 GB/s** (unified) | **74.15 GB/s** (VRAM) | **67.73 GB/s** (VRAM) |
| Persistent CUBIN disk cache (`kiln-nv-shootout cache`) | — | **`5.42 ms → 84.5 µs`** (**64.10×** startup) | — |
| 2× UVM PCIe P2P 16 MiB AllReduce (`coll-live`) | — (single GB10) | — (1× GPU) | **2.20 GB/s** (`xgmi_mesh=1`, `gpu_reduce=1`) |

### Head-to-Head NVIDIA Blackwell Shootout: `kiln` (Zero `libcuda.so`) vs PyTorch `2.10.0+cu128` (RTX PRO 6000 `sm_120`)

Measured back-to-back on the same **NVIDIA RTX PRO 6000 Blackwell Workstation Edition** (`sm_120`, 188 SMs, 96 GiB GDDR7 @ `~1.79 TB/s`, 128 MB L2, Driver `610.43.02`) using `./build/kiln-nv-shootout` vs stock **PyTorch `2.10.0+cu128`** (`cuBLASLt`, `F.scaled_dot_product_attention`, `torch.bmm`, `CUDA Graphs`). All fast kernels are numerically verified against CPU references (`verify` mode: **19/19 PASS** including `max_err = 0.00000` on GQA Decode, Batched MTP GQA M=4/5, FP8 Small-M M=1/4/5, BF16 MoE, and MXFP4 MoE; `0.00006–0.00023` on Fused BF16 FFN Small-M/MMA; `0.00113` on BF16 FlashAttention; `0.00781` on BF16-I/O MXFP4 MoE), alongside **127/127 live CTests** including `ops-live` (29/29), `ops-v3-live` (9/9), `ops-train-e2e` (Phase 1 pre-training 14.33× loss drop + Phase 2 QuEST/GSQ QAT + Phase 3 in-VRAM Q4/CISPO RLVR, 3/3 bit-identical), and `coll-ipc`.

#### `pp1024` & `tg128` Shootout — Without vs With MTP-3 / MTP-4 Speculative Decoding (`kiln` QMDv5 Graph vs PyTorch CUDA Graph)

Measured back-to-back with `./build/kiln-nv-shootout mtp` vs PyTorch `2.10.0+cu128` CUDA Graphs (`S_kv = 1024` causal for `pp1024`; `S_kv = 1088` midpoint of `1024..1152` for `tg128`; birthday-problem active experts `E_act = round(E · (1 - ((E - k)/E)^T))`; MTP-3 verifies `M=4` tokens + 3 draft layers with `α = 0.80 → 2.952 tok/step`; MTP-4 verifies `M=5` tokens + 4 draft layers with `α = 0.80 → 3.362 tok/step`):

| Model | Mode | PyTorch 2.10 CUDA Graph | `kiln` QMDv5 Graph (Zero CUDA) | Speedup |
| --- | --- | ---: | ---: | ---: |
| **Muse-1.5-30B** (52L Dense, BF16) | `pp1024` | `149.31 ms` (`6,858.0 tok/s`) | **`117.80 ms`** (**`8,692.8 tok/s`**) | **1.27×** |
| **Muse-1.5-30B** (52L Dense, BF16) | `tg128` (no MTP) | `4,619.59 ms` (`27.7 tok/s`) | **`3,816.54 ms`** (**`33.5 tok/s`**) | **1.21×** |
| **Muse-1.5-30B** (52L Dense, BF16) | `tg128` (MTP-3, `M=4`) | `1,615.55 ms` (`79.2 tok/s`) | **`1,417.52 ms`** (**`90.3 tok/s`**) | **1.14×** |
| **Muse-1.5-30B** (52L Dense, BF16) | `tg128` (MTP-4, `M=5`) | `1,462.82 ms` (`87.5 tok/s`) | **`1,278.85 ms`** (**`100.1 tok/s`**) | **1.14×** |
| **Qwen4-35B-A3B** (40L, 256E k=8, BF16) | `pp1024` (`E_act=256`) | `32.81 ms` (`31,207.2 tok/s`) | **`31.97 ms`** (**`32,034.9 tok/s`**) | **1.03×** |
| **Qwen4-35B-A3B** (40L, 256E k=8, BF16) | `tg128` (no MTP, `E_act=8`) | `377.64 ms` (`338.9 tok/s`) | **`188.03 ms`** (**`680.7 tok/s`**) | **2.01×** |
| **Qwen4-35B-A3B** (40L, 256E k=8, BF16) | `tg128` (MTP-3, `E_act=31`) | `346.38 ms` (`369.5 tok/s`) | **`127.17 ms`** (**`1,006.6 tok/s`**) | **2.72×** |
| **Qwen4-35B-A3B** (40L, 256E k=8, BF16) | `tg128` (MTP-4, `E_act=38`) | `339.53 ms` (`377.0 tok/s`) | **`238.42 ms`** (**`536.9 tok/s`**) | **1.42×** |
| **NemoChonk-95B-A7B** (40L, 512E k=10, BF16) | `pp1024` (`E_act=512`) | `178.56 ms` (`5,734.8 tok/s`) | **`172.32 ms`** (**`5,942.6 tok/s`**) | **1.04×** |
| **NemoChonk-95B-A7B** (40L, 512E k=10, BF16) | `tg128` (no MTP, `E_act=10`) | `614.61 ms` (`208.3 tok/s`) | **`354.66 ms`** (**`360.9 tok/s`**) | **1.73×** |
| **NemoChonk-95B-A7B** (40L, 512E k=10, BF16) | `tg128` (MTP-3, `E_act=39`) | `760.66 ms` (`168.3 tok/s`) | **`649.57 ms`** (**`197.1 tok/s`**) | **1.17×** |
| **NemoChonk-95B-A7B** (40L, 512E k=10, BF16) | `tg128` (MTP-4, `E_act=48`) | `811.80 ms` (`157.7 tok/s`) | **`715.34 ms`** (**`178.9 tok/s`**) | **1.13×** |
| **NemoChonk-95B-A7B** (Native Blackwell **MXFP4**) | `pp1024` (`E_act=512`) | `178.56 ms` (`5,734.8 tok/s`, BF16) | **`120.55 ms`** (**`8,494.2 tok/s`**) | **1.48×** |
| **NemoChonk-95B-A7B** (Native Blackwell **MXFP4**) | `tg128` (no MTP, `E_act=10`) | `614.61 ms` (`208.3 tok/s`, BF16) | **`446.98 ms`** (**`286.4 tok/s`**) | **1.37×** |
| **NemoChonk-95B-A7B** (Native Blackwell **MXFP4**) | `tg128` (MTP-3, `E_act=39`) | `760.66 ms` (`168.3 tok/s`, BF16) | **`378.06 ms`** (**`338.6 tok/s`**) | **2.01×** |
| **NemoChonk-95B-A7B** (Native Blackwell **MXFP4**) | `tg128` (MTP-4, `E_act=48`) | `811.80 ms` (`157.7 tok/s`, BF16) | **`424.35 ms`** (**`301.6 tok/s`**) | **1.91×** |
| **Inkling-2-Mini** (48L, 128E k=8, BF16) | `pp1024` (`E_act=128`) | `38.31 ms` (`26,730.7 tok/s`) | **`34.46 ms`** (**`29,719.2 tok/s`**) | **1.11×** |
| **Inkling-2-Mini** (48L, 128E k=8, BF16) | `tg128` (no MTP, `E_act=8`) | `617.87 ms` (`207.2 tok/s`) | **`250.02 ms`** (**`512.0 tok/s`**) | **2.47×** |
| **Inkling-2-Mini** (48L, 128E k=8, BF16) | `tg128` (MTP-3, `E_act=29`) | `526.17 ms` (`243.3 tok/s`) | **`374.53 ms`** (**`341.8 tok/s`**) | **1.40×** |
| **Inkling-2-Mini** (48L, 128E k=8, BF16) | `tg128` (MTP-4, `E_act=35`) | `542.23 ms` (`236.1 tok/s`) | **`386.93 ms`** (**`330.8 tok/s`**) | **1.40×** |

*Key MTP/Spec architectural insights on RTX PRO 6000 Blackwell (`128 MB` L2, `~1.65 TB/s` sustained GDDR7):*
- **Dense models (Muse-1.5-30B)** scale almost linearly with MTP: verifying 4–5 tokens reads the exact same weight bytes as 1 token, lifting `kiln` from **`33.5 → 100.1 tok/s`** (`2.99×` MTP-4 gain, **1.14×** faster than PyTorch CUDA Graphs).
- **L2 cache cliff on fine-grained MoE (Qwen4-35B-A3B):** At MTP-3 (`E_act = 31`, `124 MB` active expert weights), Qwen4 stays inside Blackwell's `128 MB` L2 cache and hits **`1,006.6 tok/s`** (**2.72×** faster than PyTorch!). At MTP-4 (`E_act = 38`, `152 MB`), active weights spill to GDDR7, dropping to `536.9 tok/s` — proving MTP-3 is the sweet spot for Qwen4 on 128 MB L2 GPUs.
- **Large-expert MoE (NemoChonk-95B-A7B, 512E k=10):** In BF16, verifying 4–5 tokens activates `39–48` unique `12.6 MB` experts (`490–604 MB`/layer, `3.9–4.8×` more bytes than `tg1`), causing naive BF16 MTP to *regress* vs no-MTP in both PyTorch (`208 → 158 tok/s`) and Kiln (`361 → 179 tok/s`). Switching to **`kiln` Native Blackwell MXFP4** cuts expert weights `4×` and flips MTP-3 into a **net speedup** (`286.4 → 338.6 tok/s`, **2.01×** faster than PyTorch BF16 MTP-3) while pushing `pp1024` to **`8,494.2 tok/s`** (**1.48×** PyTorch BF16).

#### End-to-End 4-Model Layer Shootout (`S_kv = 8192` Long-Context Decode & `pp256`/`pp1024` Prefill)

| Model & Mode (Full Transformer/MoE Layer) | PyTorch 2.10 CUDA Graph | `kiln` QMDv5 Graph (Zero CUDA) | Speedup |
| --- | ---: | ---: | ---: |
| **Muse-Glimmer-1.5-30B** Prefill (`pp1024`, 52L) | `2,847.1 µs/L` (`148.1 ms`) | **`2,267.7 µs/L`** (`117.9 ms`) | **1.26×** |
| **Muse-Glimmer-1.5-30B** Decode (`tg1, S=8192`) | `705.4 µs/L` (`27.3 tok/s`) | **`581.5 µs/L`** (**`33.1 tok/s`**) | **1.21×** |
| **Qwen4-35B-A3B** Prefill (`pp256`, 256E k=8) | `739.9 µs/L` (`29.6 ms/40L`) | **`725.6 µs/L`** (`29.0 ms/40L`) | **1.02×** |
| **Qwen4-35B-A3B** Decode (`tg1, S=8192`, 40L) | `81.9 µs/L` (`305.2 tok/s`) | **`40.6 µs/L`** (**`615.1 tok/s`**) | **2.02×** |
| **NemoChonk-Nano-95B-A7B** Prefill (`pp256`, 512E k=10) | `4,085.6 µs/L` (`163.4 ms/40L`) | **`4,058.0 µs/L`** (`162.3 ms/40L`) | **1.01×** |
| **NemoChonk-Nano-95B-A7B** Decode (`tg1, S=8192`, 40L) | `132.9 µs/L` (`188.1 tok/s`) | **`91.4 µs/L`** (**`273.7 tok/s`**) | **1.46×** |
| **Inkling-2-Mini** Prefill (`pp256`, 128E k=8, 18Q:2KV) | `660.5 µs/L` (`31.7 ms/48L`) | **`635.3 µs/L`** (`30.5 ms/48L`) | **1.04×** |
| **Inkling-2-Mini** Decode (`tg1, S=8192`, 48 looped L) | `108.8 µs/L` (`191.6 tok/s`) | **`48.8 µs/L`** (**`427.1 tok/s`**) | **2.23×** |

#### Per-Operator Microbenchmarks (`kiln-nv-shootout` vs PyTorch `2.10.0+cu128`)

| Workload (`sm_120`, RTX PRO 6000) | PyTorch 2.10 / CUDA | `kiln` (Zero `libcuda.so`) | Speedup |
| --- | ---: | ---: | ---: |
| **Graph 512× tiny kernel** | `363.4 µs` (`0.710 µs/k`, CUDA Graph) | **`288.8 µs`** (`0.564 µs/k`, QMDv5) | **1.26×** |
| **BF16 GEMM — Muse-1.5 FFN Up (`1024×19968×6656`)** | `726.1 µs` (`374.9 TF/s`, cuBLASLt) | **`581.3 µs`** (**`468.3 TF/s`**) | **1.25×** |
| **BF16 GEMM — Muse-1.5 FFN Down (`1024×6656×19968`)** | `703.1 µs` (`387.2 TF/s`, cuBLASLt) | **`633.4 µs`** (**`429.7 TF/s`**, Split-K=3) | **1.11×** |
| **BF16 GEMM — Muse-1.5 LM Head (`512×202048×6656`)** | `3,910.1 µs` (`352.2 TF/s`, cuBLASLt) | **`3,447.1 µs`** (**`399.5 TF/s`**) | **1.13×** |
| **BF16 GEMM — NemoChonk / Qwen4 / Inkling2 (`pp1024`)** | `291.7` / `106.9` / `129.2 µs` | **`200.1`** / **`84.5`** / **`95.1 µs`** | **1.27×–1.46×** |
| **BF16 Decode GEMM (`tg1`/`tg8`: Muse, Nemo, Inkling2)** | `164.9` / `171.4` / `21.4` / `12.3 µs` | **`163.7`** / **`166.5`** / **`11.6`** / **`6.6 µs`** | **1.01×–1.85×** |
| **FP8 E4M3 GEMM — Muse Up / Down (`pp1024`)** | `419.4` / `461.8 µs` (`_scaled_mm`) | **`304.1`** (**`895.0 TF/s`**) / **`342.0 µs`** (**`795.9 TF/s`**) | **1.35×–1.38×** |
| **FP8 E4M3 GEMM — Nemo / Qwen4 / Inkling2 (`pp1024`)** | `146.9` / `49.1` / `67.1 µs` | **`105.5`** / **`45.6`** / **`51.2 µs`** | **1.08×–1.39×** |
| **FlashAttention Prefill (`pp2048`, D=128, all 4 models)** | `154.2` / `99.4` / `92.0` / `102.0 µs` | **`116.3`** / **`73.8`** / **`70.1`** / **`75.9 µs`** (`295 TF/s`) | **1.31×–1.35×** |
| **Split-K GQA FlashDecoding (`tg1, S=8192`, Muse/Nemo/Qwen4)** | `16.1` / `15.2` / `15.3 µs` (BF16 SDPA) | **`14.6`** / **`10.2`** / **`10.2 µs`** (F32 KV!) | **1.10×–1.50×** |
| **RMSNorm BF16 (Muse / Inkling2 / NemoChonk)** | `6.88` / `4.00` / `4.01 µs` | **`6.54`** / **`3.47`** / **`3.90 µs`** (`4.17 TB/s`) | **1.03×–1.15×** |
| **SwiGLU BF16 (Muse `1024×19968` / Nemo `1024×12288`)** | `71.53` / `15.26 µs` | **`12.29`** / **`8.20 µs`** (**`9.98 TB/s` L2**) | **1.86×–5.82×** |
| **Grouped MoE BF16 (`pp256`, Qwen4 / Nemo / Inkling2)** | `336.0` / `1,979.1` / `290.6 µs` (`bmm`) | **`331.8`** / **`1,979.0`** / **`282.4 µs`** (`16×64×64` MMA) | **1.00×–1.03×** |
| **Native Blackwell MXFP4 MoE (`NemoChonk 512E k=10`)** | `1,979.1 µs` (BF16 `bmm`) | **`554.7 µs`** (`64×64×64` `cvt.rn.f16x2.e2m1x2` + MMA) | **3.57×** |

## 2. Head-to-Head CDNA3 Benchmark: `kiln` vs Stock ROCm 7.14 / PyTorch 2.12 (MI325X)

Measured back-to-back on the exact same **AMD Instinct MI325X** (`gfx942`, 304 CUs / 8 XCCs, 256 GiB HBM3E, 256 MiB Infinity Cache / MALL) against stock **ROCm `7.14.60850` / PyTorch `2.12.0+rocm7.14.0` / `hipcc` (AMD Clang 23) / `torch.compile` (Triton) / `rocBLAS` / `hipGraph` / `CUDAGraph`**. Every `kiln` kernel is assembled and static hazard-checked in-memory by `libkiln_asm` / `libkiln_ir` with zero LLVM/ROCm/HIP runtime dependencies and verified against CPU references on live silicon.

### Runtime, Compiler & Graph Replay (`kiln_gpu_graph` AQL `PM4_IB`)

| Workload (`gfx942`, MI325X) | Stock ROCm / PyTorch Best | `kiln` (Pure C11) | Speedup |
| --- | ---: | ---: | ---: |
| **Cold JIT compile (`RMSNorm`)** | `345,503 µs` (`hipcc -O3 --genco`, 10,128 B) | **`161.65 µs`** (2,384 B ELF64) | **2,137×** |
| **Sync kernel launch (`noop`)** | `11.35 µs` (`hipLaunchKernel`) | **`9.01 µs`** (KFD AQL) | **1.26×** |
| **512-kernel graph (cached `barrier=1`)** | `789.27 µs` (`hipGraph`) / `874.41 µs` (`CUDAGraph`) | **`334.54 µs`** (`0.653 µs/k`, AQL `PM4_IB` + L1/L2 `ACQUIRE_MEM`) | **2.36× vs `hipGraph`** (`2.61×` `CUDAGraph`) |
| **512-kernel graph (serialized `barrier=3`)** | `789.27 µs` (`hipGraph`) / `874.41 µs` (`CUDAGraph`) | **`97.88 µs`** (`0.191 µs/k`, AQL `PM4_IB` + `CS_PARTIAL_FLUSH`) | **8.06× vs `hipGraph`** (`8.93×` `CUDAGraph`) |
| **512-kernel graph (concurrent `barrier=0`)** | `789.27 µs` (`hipGraph`) / `874.41 µs` (`CUDAGraph`) | **`57.44 µs`** (`0.112 µs/k`, AQL `PM4_IB` concurrent) | **13.74× vs `hipGraph`** (`15.22×` `CUDAGraph`) |
| **256 MiB HBM3E STREAM copy** | `130.44 µs` `hipMemcpyAsync` / `119.86 µs` PyTorch `.copy_()` | **`104.69 µs`** (**5,128 GB/s**) | **1.14× vs PyTorch** (`1.25×` `hipMemcpyAsync`) |

### Inference Workloads (Transformer Layers, Decode GEMV & Fused FFN)

| Workload (`gfx942`, MI325X) | Stock ROCm / PyTorch Best | `kiln` (Pure C11) | Speedup |
| --- | ---: | ---: | ---: |
| **RMSNorm `[4096, 4096]` f32** | `121.39 µs` eager / `44.86 µs` `F.rms_norm` / `31.26 µs` `torch.compile` | **`29.22 µs`** (**4,594 GB/s**) | **1.07× vs `torch.compile`** (`4.15×` eager, `1.54×` `F.rms_norm`) |
| **RMSNorm `[8192, 4096]` f32** | `219.39 µs` eager / `87.83 µs` `F.rms_norm` / `59.97 µs` `torch.compile` | **`59.66 µs`** (**4,500 GB/s**) | **1.01× vs `torch.compile`** (`3.68×` eager, `1.47×` `F.rms_norm`) |
| **Fused Residual + RMSNorm `[4096, 4096]` f32** | `159.45 µs` eager / `76.40 µs` `torch.compile` | **`62.02 µs`** (**4,328 GB/s**) | **1.23× vs `torch.compile`** (`2.57×` eager) |
| **Fused Residual + RMSNorm `[8192, 4096]` f32** | `303.76 µs` eager / `147.00 µs` `torch.compile` | **`120.17 µs`** (**4,468 GB/s**) | **1.22× vs `torch.compile`** (`2.53×` eager) |
| **Softmax `[4096, 4096]` f32** | `40.93 µs` `F.softmax` / `52.18 µs` `torch.compile` | **`28.20 µs`** (**4,759 GB/s**) | **1.45× vs `F.softmax`** (`1.85×` `torch.compile`) |
| **Softmax `[8192, 4096]` f32** | `71.13 µs` `F.softmax` / `100.40 µs` `torch.compile` | **`58.89 µs`** (**4,559 GB/s**) | **1.21× vs `F.softmax`** (`1.70×` `torch.compile`) |
| **Fused SwiGLU `[4096, 14336]` f32** | `238.50 µs` eager / `173.85 µs` `torch.compile` | **`145.16 µs`** (**4,854 GB/s**) | **1.20× vs `torch.compile`** (`1.64×` eager) |
| **Fused SwiGLU `[8192, 14336]` f32** | `525.79 µs` eager / `338.48 µs` `torch.compile` | **`283.03 µs`** (**4,979 GB/s**) | **1.20× vs `torch.compile`** (`1.86×` eager) |
| **FP16 GEMV `8192×8192`** | `38.95 µs` `F.linear` (rocBLAS) | **`29.43 µs`** (**4,563 GB/s**) | **1.32× vs rocBLAS** |
| **FP16 GEMV `4096×14336`** | `28.13 µs` `F.linear` (rocBLAS) | **`26.11 µs`** (**4,501 GB/s**) | **1.08× vs rocBLAS** |
| **Q8 Int8 GEMV `8192×8192`** | `38.95 µs` (FP16 rocBLAS) | **`10.08 µs`** (**6,662 GB/s**) | **3.86× vs FP16 rocBLAS** |
| **Q8 Int8 GEMV `4096×14336`** | `28.13 µs` (FP16 rocBLAS) | **`8.62 µs`** (**6,817 GB/s**) | **3.26× vs FP16 rocBLAS** |
| **Q4 (W4A8) GEMV `8192×8192`** | `38.95 µs` (FP16 rocBLAS) | **`6.88 µs`** (**4,877 GB/s**, `v_dot4_i32_i8`) | **5.66× vs FP16 rocBLAS** |
| **Q4 (W4A8) GEMV `4096×14336`** | `28.13 µs` (FP16 rocBLAS) | **`6.45 µs`** (**4,549 GB/s**, `v_dot4_i32_i8`) | **4.36× vs FP16 rocBLAS** |
| **Fused FFN Gate+Up+SwiGLU `14336×4096` (FP16)** | `69.51 µs` eager / `63.99 µs` cat-`Wgu` / `61.49 µs` `torch.compile` | **`44.81 µs`** (**5,243 GB/s**) | **1.37× vs `torch.compile`** (`1.55×` eager) |
| **Fused FFN Gate+Up+SwiGLU `14336×4096` (Q8)** | `61.49 µs` (FP16 `torch.compile`/rocBLAS) | **`20.43 µs`** (**5,752 GB/s**) | **3.01× vs FP16 `torch.compile`** (`3.40×` eager) |
| **Fused FFN Gate+Up+SwiGLU `14336×4096` (Q4 W4A8)** | `69.51 µs` eager / `61.49 µs` `torch.compile` (FP16) | **`11.05 µs`** (**5,315 GB/s**, ~100% HBM3E peak) | **5.56× vs `torch.compile`** (`6.29×` eager) |
| **End-to-End Llama-3 8B Decoder Layer (FP16, cold-8L)** | `308.18 µs` eager (`101.4 t/s`) / `306.69 µs` `CUDAGraph` / `247.93 µs` `torch.compile` (`126.0 t/s`) | **`106.34 µs`** (**293.9 tok/s**, 72-k `PM4_IB`, `3.49 GB` cold HBM3E) | **2.33× vs `torch.compile`** (`2.90×` eager, same FP16!) |
| **End-to-End Llama-3 8B Decoder Layer (Q8, cold-8L)** | `308.18 µs` eager / `247.93 µs` `torch.compile` (FP16) | **`84.02 µs`** (**371.9 tok/s**, 88-k `PM4_IB`, `1.74 GB` cold HBM3E) | **2.95× vs `torch.compile`** (`3.67×` eager) |
| **End-to-End Llama-3 8B Decoder Layer (Q4, cold-8L)** | `308.18 µs` eager / `306.69 µs` `CUDAGraph` / `247.93 µs` `torch.compile` (FP16) | **`58.02 µs`** (**538.6 tok/s**, 88-k `PM4_IB`, `872 MB` cold HBM3E) | **4.27× vs `torch.compile`** (`5.29×` `CUDAGraph`, `5.31×` eager) |

*End-to-end Llama-3 8B decoder layer configuration: `batch=1`, `dim=4096`, `ffn=14336`, `heads=32`, `kv_heads=8`, `head_dim=128`, `ctx=2048` (RMSNorm + QKV + RoPE + KV-cache append + 4-wave cooperative Split-K=64 GQA FlashDecoding + OutProj+Residual + RMSNorm + Fused FFN Gate+Up+SwiGLU + 7-wave DownProj+Residual). Cold-8L rotates 8 distinct layer weight sets (`872 MB`–`3.49 GB`, exceeding MI325X's `256 MiB` Infinity Cache by `3.4×–13.6×`) so weights always stream from HBM3E; Layer 0 output is verified against an exact CPU reference (`max_err = 0.00000` Q4/Q8, `0.00958` FP16).*

### Training Workloads (BF16 / FP8 / 2:4 Sparse FP8 Matrix Cores, Backward Passes, Fused Optimizers & E2E Step)

| Workload (`gfx942`, MI325X) | Stock ROCm / PyTorch Best | `kiln` (Pure C11) | Speedup |
| --- | ---: | ---: | ---: |
| **BF16 GEMM `4096×14336×4096` (Llama-3 8B FFN)** | `656.65 µs` (`732.6 TF/s`, rocBLAS) | **`590.83 µs`** (**814.2 TF/s**, 8-wave `256×256×64` MFMA) | **1.11× vs rocBLAS** (`+81.6 TF/s`) |
| **BF16 GEMM + Bias + SiLU `4096×14336×4096`** | `711.14 µs` (`676.4 TF/s`, PyTorch/rocBLAS) | **`595.90 µs`** (**807.3 TF/s**, fused epilogue) | **1.19× vs PyTorch/rocBLAS** (`+130.9 TF/s`) |
| **BF16 GEMM `4096×4096×4096`** | `227.63 µs` (`603.8 TF/s`, rocBLAS) | **`208.54 µs`** (**659.0 TF/s**, 8-wave `256×256×64` MFMA) | **1.09× vs rocBLAS** (`+55.2 TF/s`) |
| **BF16 GEMM + Bias + SiLU `4096×4096×4096`** | `246.32 µs` (`558.0 TF/s`, PyTorch/rocBLAS) | **`213.59 µs`** (**643.5 TF/s**, fused epilogue) | **1.15× vs PyTorch/rocBLAS** (`+85.5 TF/s`) |
| **BF16 GEMM + Bias + SiLU `8192×8192×8192`** | `1,606.64 µs` (`684.4 TF/s`, PyTorch/rocBLAS) | **`1,482.84 µs`** (**741.5 TF/s**, fused epilogue) | **1.08× vs PyTorch/rocBLAS** (`+57.1 TF/s`) |
| **Dense FP8 GEMM `4096×14336×4096`** | `386.24 µs` (`1,245.4 TF/s`, `hipBLASLt` FP8) / `656.65 µs` (BF16) | **`332.74 µs`** (**1,445.7 TF/s**, `16x16x32_fp8`) | **1.16× vs `hipBLASLt` FP8** (`1.97×` BF16; `+Bias+SiLU`: `341.1 µs` / `2.09×`) |
| **Dense FP8 GEMM `4096×4096×4096`** | `147.59 µs` (`931.2 TF/s`, `hipBLASLt` FP8) / `227.63 µs` (BF16) | **`117.35 µs`** (**1,171.1 TF/s**, `16x16x32_fp8`) | **1.26× vs `hipBLASLt` FP8** (`1.94×` BF16) |
| **2:4 Sparse FP8 GEMM `4096×14336×4096`** | `386.24 µs` (`hipBLASLt` FP8) / `656.65 µs` (BF16) | **`319.40 µs`** (**1,506.1 eff TF/s**, `v_smfmac_16x16x64_fp8`) | **1.21× vs `hipBLASLt` FP8** (`2.06×` BF16 rocBLAS) |
| **2:4 Sparse FP8 GEMM `4096×4096×4096`** | `147.59 µs` (`hipBLASLt` FP8) / `227.63 µs` (BF16) | **`102.00 µs`** (**1,347.4 eff TF/s**, `v_smfmac_16x16x64_fp8`) | **1.45× vs `hipBLASLt` FP8** (`2.23×` BF16 rocBLAS) |
| **2:4 Sparse FP8 GEMM `8192×8192×8192`** | `771.32 µs` (`1,425.5 TF/s`, `hipBLASLt` FP8) / `1,422 µs` (BF16) | **`666.84 µs`** (**1,648.8 eff TF/s**, `v_smfmac_16x16x64_fp8`) | **1.16× vs `hipBLASLt` FP8** (`2.13×` BF16 rocBLAS) |
| **RMSNorm Backward (`dx` only) `[4096, 4096]`** | `73.64 µs` (PyTorch autograd) | **`43.78 µs`** (**4,599 GB/s**, 1-pass dual DPP) | **1.68×** |
| **RMSNorm Backward (`dx` only) `[8192, 4096]`** | `135.05 µs` (PyTorch autograd) | **`88.24 µs`** (**4,563 GB/s**, 1-pass dual DPP) | **1.53×** |
| **RMSNorm Backward (full `dx + dw`) `[4096, 4096]`** | `110.19 µs` (`1,827 GB/s`, PyTorch autograd) | **`62.75 µs`** (**3,208 GB/s**, 256-wave Stage 2) | **1.76×** |
| **RMSNorm Backward (full `dx + dw`) `[8192, 4096]`** | `243.15 µs` (`1,656 GB/s`, PyTorch autograd) | **`114.85 µs`** (**3,506 GB/s**, 256-wave Stage 2) | **2.12×** |
| **CrossEntropy Fwd+Bwd `[4096, 4096]` f32** | `135.63 µs` eager / `193.71 µs` `torch.compile` | **`29.52 µs`** (**4,546 GB/s**, 1-pass fused) | **4.59× vs eager** (`6.56×` `torch.compile`) |
| **CrossEntropy Fwd+Bwd `[8192, 4096]` f32** | `248.71 µs` eager / `205.05 µs` `torch.compile` | **`60.96 µs`** (**4,404 GB/s**, 1-pass fused) | **3.36× vs `torch.compile`** (`4.08×` eager) |
| **CrossEntropy Fwd+Bwd `[4096, 4096]` BF16** | `106.22 µs` eager / `92.85 µs` `torch.compile` (BF16) | **`12.68 µs`** (**5,293 GB/s**, ~100% HBM3E peak) | **7.32× vs `torch.compile`** (`8.38×` eager; `10.7×–15.3×` vs f32) |
| **CrossEntropy Fwd+Bwd `[8192, 4096]` BF16** | `157.55 µs` eager / `121.39 µs` `torch.compile` (BF16) | **`29.19 µs`** (**4,599 GB/s**, 1-pass fused) | **4.16× vs `torch.compile`** (`5.40×` eager) |
| **AdamW Optimizer Step `16M` params (f32)** | `358.22 µs` unfused / `220.78 µs` `fused=True` | **`97.20 µs`** (**4,833 GB/s**) | **2.27× vs `fused=True`** (`3.69×` unfused) |
| **AdamW Optimizer Step `64M` params (f32)** | `1,222.23 µs` unfused / `688.40 µs` `fused=True` | **`372.36 µs`** (**5,046 GB/s**) | **1.85× vs `fused=True`** (`3.28×` unfused) |
| **8-Bit Blockwise AdamW + BF16 `16M` params** | `220.78 µs` FP32 `fused=True` / `97.42 µs` BF16 `fused=True` | **`40.24 µs`** (**4,169 GB/s**, zero-LDS DPP) | **5.49× vs FP32 `fused=True`** (`8.90×` FP32 unfused, `2.42×` BF16 `fused=True`) |
| **8-Bit Blockwise AdamW + BF16 `64M` params** | `688.40 µs` FP32 `fused=True` / `447.45 µs` BF16 `fused=True` | **`149.99 µs`** (**4,488 GB/s**, 128-bit `dwordx4`) | **4.59× vs FP32 `fused=True`** (`8.15×` FP32 unfused, `2.98×` BF16 `fused=True`) |
| **End-to-End Training Step (Dense FP8 + 8-bit AdamW)** | `3,942.6 µs` AMP eager / `3,417.7 µs` AMP fused / `2,996.8 µs` `compile` AMP / `2,842.3 µs` `compile` BF16 | **`1,335.69 µs`** (8-kernel single-packet `PM4_IB`) | **2.95× vs AMP eager** (`2.56×` AMP fused, `2.24×` `compile` AMP) |
| **End-to-End Training Step (2:4 Sparse FP8 + 8-bit AdamW)** | `3,942.6 µs` AMP eager / `3,417.7 µs` AMP fused / `2,996.8 µs` `compile` AMP / `2,842.3 µs` `compile` BF16 | **`1,158.30 µs`** (8-kernel single-packet `PM4_IB`) | **3.40× vs AMP eager** (`2.95×` AMP fused, `2.59×` `compile` AMP, `2.45×` `compile` BF16) |

*End-to-end training step configuration: `M=4096`, `D=4096`, `FFN=14336`, `V=4096`, `64M` optimizer parameters — Residual+RMSNorm Fwd + Linear+Bias+SiLU Fwd + CrossEntropy Fwd+Bwd + RMSNorm Bwd (`dx+dw`) + Linear Bwd (`dX`+`dW`) + AdamW update in ONE `PM4_IB` graph. Same-precision single-op memory kernels (RMSNorm, SwiGLU, STREAM, FP16 FFN) already saturate 85–99% of MI325X's ~5.3 TB/s sustained HBM3E roofline (physically capping same-precision speedups over Triton/rocBLAS at `1.1–2.3×`), while multi-op fusion + low-precision CDNA3 engines (`FP8`, `2:4 SMFMAC`, `Q4 W4A8`, `BF16 CE`, `8-bit AdamW`) push end-to-end and fused workloads to `3.4×–8.9×`.*

### What Drove the CDNA3 Gains

1. **Single-Packet AQL `PM4_IB` Graph Replay (`src/kfd.c`, `src/gpu.c`):** On CDNA3 (`gfx942`), `kiln_gpu_graph_end()` compiles captured graphs into a state-deduplicated VRAM PM4 indirect buffer and replays the entire graph via a single 64-byte `AMD_AQL_FORMAT_PM4_IB` (`VENDOR_SPECIFIC`) packet on the existing KFD AQL queue. General cached graphs (`barrier=1`, minimal 8-XCC `CP_COHER_CNTL` bit-18 L2 writeback + L1/L2 `ACQUIRE_MEM`) replay at **`0.653 µs/kernel`** (**2.36×** faster than `hipGraphLaunch`), shader-coherent serialized graphs (`barrier=3`, `CS_PARTIAL_FLUSH`) replay at **`0.191 µs/kernel`** (**8.06×** faster than `hipGraphLaunch`, **8.93×** faster than PyTorch `CUDAGraph`), and concurrent fan-outs (`barrier=0`) replay at **`0.112 µs/kernel`** (**13.74×** faster).
2. **8-Wave `256×256` CDNA3 Matrix Core BF16, FP8 & 2:4 Structured Sparse FP8 GEMM (`src/asm_gfx9.c`):** Pairing 8 wave64s (`2 waves/SIMD`, 128 AccVGPRs + 120–128 ArchVGPRs = 248–256 unified VGPRs) with an XOR-swizzled bank-conflict-free LDS tile, exact 128-byte HBM3E/L2 cache-line loads, and interleaved `global_load_dwordx4` / `ds_read` inside the `v_mfma_*` / `v_smfmac_*` stream beats stock `rocBLAS` BF16 (**814.2 TF/s**, **+11.1%**, and **807.3 TF/s** fused `+Bias+SiLU`, **+19.4%**), beats stock `hipBLASLt` Dense FP8 (**1,445.7 TF/s** on `4096×14336×4096`, **+16.1%**, and **1,171.1 TF/s** on `4096³`, **+25.8%**), and unlocks CDNA3's 2:4 weight-sparse `v_smfmac_f32_16x16x64_fp8_fp8` engine (**1,648.8 eff TF/s** on `8192³`, **1,347.4 eff TF/s** on `4096³`, **+16%–45%** vs `hipBLASLt` FP8 and **2.06×–2.23×** vs BF16 `rocBLAS`) while keeping activations 100% dense.
3. **End-to-End `PM4_IB` Llama-3 8B Decode (`538.6 tok/s` Q4, `293.9 tok/s` FP16 cold-8L):** Combining 4-wave cooperative Split-K=64 GQA FlashDecoding (4 Q heads sharing K/V in 2 KiB LDS for 4× less KV traffic), single-pass register-resident dynamic quantizers (`4096` & `14336`), double-buffered Q4 FFN Gate+Up+SwiGLU (`11.05 µs`, **5,315 GB/s**), 7-wave single-shot `DownProj` (`block=448`, zero K-loop), and hybrid `barrier=3`/`barrier=1` `PM4_IB` replay achieves **`106.34 µs/layer`** in FP16 (**2.33×** vs `torch.compile`, **2.90×** vs eager at the exact same FP16 precision) and **`58.02 µs/layer`** in Q4 (**4.27×** vs `torch.compile`, **5.31×** vs eager) on cold multi-layer HBM3E weights (`872 MB`–`3.49 GB`).
4. **VRAM Kernarg Ring, Zero-LDS DPP Reductions & Single-Pass Training Fusions:** Placing `gpu->kernarg_ring`, `graph->ka_bo`, and `graph->ib_bo` in CPU-visible HBM3E (`KILN_GPU_HEAP_VRAM` with automatic `GTT` fallback) eliminated 8-XCC PCIe kernarg fan-out reads. Single-pass BF16 CrossEntropy Fwd+Bwd hits **`12.68 µs`** (**5,293 GB/s**, **7.32×** vs BF16 `torch.compile`, **8.38×** vs eager), zero-LDS 128-bit 8-bit blockwise AdamW hits **`40.24 µs`** (`16M`) / **`149.99 µs`** (`64M`, **4.59×–5.49×** vs FP32 `fused=True`), and 256-wave Stage-2 RMSNorm Backward (`dx+dw`) reaches **`62.75 µs`** / **`114.85 µs`** (**1.76×–2.12×** vs PyTorch autograd).

## 3. Frontier Training, QAT & RLVR Primitives (`libkiln_coll` & `libkiln_ops`)

Measured live on **2× AMD Instinct MI325X** (`gfx942`, `64,000 MB/s` direct XGMI mesh, `hive=0x9e850546694c991b`, `KFD_IOC_QUEUE_TYPE_SDMA_XGMI` + CDNA3 128-bit peer-load GPU reduction active). All 70 embedded CDNA3 kernels (`3` collective + `67` training/QAT/RLVR) assemble cleanly with `0` static hazards and pass the full CTest suite (including `512/512` bit-exact `SplitMix64` `BF16+SR` parity against the inline CPU reference math and `ops-train-e2e`).

### End-to-End 2× MI325X Training, QAT & RLVR Validation (`ops-train-e2e`)

Validates a complete GPU-resident Transformer-MoE+LoRA LM (`V=64, D=128, Hq=4, Hkv=2, Dh=32, E=4, top_k=2, LoRA r=8, S=32` packed 2-doc sequences, zero CPU syncs inside Fwd+Bwd) trained end-to-end across 2× MI325X GPUs using pure C11 `libkiln_ops` + `libkiln_coll` (`tests/ops_train_e2e.c`):

| Phase (`2× MI325X`, Pure C11) | Configuration | Measured Result |
| --- | --- | --- |
| **Phase 1: 2× DP Pre-Training (40 steps)** | CCE (zero `[T, V]` HBM logits), FlashAttn GQA+Window+DocID, Zero-Sync MoE+LoRA Fwd+Bwd, 128-bit XGMI P2P AllReduce (`MEAN`), FP32-MFMA Dion3 Polar Express + 4-bit ZIP-SR + 8-bit AdamW + CWD + BF16+SR | Loss **`4.2828 → 0.0945`** (**45.30× drop**) in **`538.2 ms`** (`13.5 ms/step`), **`18/18` params bit-identical** across both GPUs; trained `W_q` pruned 2:4 + `v_smfmac` verified finite |
| **Phase 2: QuEST + GSQ QAT (10 steps)** | Hadamard FHT-64 + QuEST INT4 & GSQ SmoothSign STE on `W_o` | Loss **`0.1027 → 0.0605`**, **`18/18` params bit-identical** across both GPUs |
| **Phase 3: In-VRAM RLVR (8 steps)** | In-VRAM `BF16→Q4` repack + `PM4_IB` Q4/GQA decode rollout + tiled CISPO + Schulman K3-KL policy-gradient updates | Rewarded `mean_logp` **`-0.0752 → -0.0608`**, **`18/18` params bit-identical** across both GPUs |

### 2× MI325X Direct XGMI P2P Collectives (`libkiln_coll`)

| Collective (`2× MI325X`, XGMI P2P) | Payload | Measured Latency (Median) | Bandwidth |
| --- | ---: | ---: | ---: |
| `kiln_coll_allreduce_f32_p2p` (128-bit `dwordx4` + 5 TB/s writeback) | `16 MiB` | **`391.8 µs`** | **`42.82 GB/s`** busbw |
| `kiln_coll_allreduce_f32_p2p` (128-bit `dwordx4` + 5 TB/s writeback) | `64 MiB` | **`1,407.2 µs`** | **`47.69 GB/s`** busbw (~97% of 48.9 GB/s link) |
| `kiln_coll_allreduce_f32` (standard VRAM + 5 TB/s compute staging) | `64 MiB` | **`1,408.9 µs`** | **`47.63 GB/s`** busbw |
| `kiln_coll_allgather` (parallel `SDMA_XGMI`) | `64 MiB / rank` | **`3,709.5 µs`** | **`18.09 GB/s`** peer bw |
| `kiln_coll_ep_alltoall_v` (32 MiB local + 32 MiB remote/rank) | `64 MiB / rank` | **`1,842.6 µs`** | **`36.42 GB/s`** algbw |
| `kiln_coll_ipc_allgather` (cross-process KFD dma-buf) | `64 MiB` / `128 MiB` | **`700 µs`** / **`1,410 µs`** | **`95.64 GB/s`** / **`95.18 GB/s`** |
| `kiln_coll_ipc_reduce_scatter_f32` (cross-process KFD dma-buf) | `16 MiB` | **`200 µs`** | **`82.48 GB/s`** |
| `kiln_coll_ipc_allreduce_f32` (cross-process KFD dma-buf) | `64 MiB` / `128 MiB` | **`1,430 µs`** / **`2,860 µs`** | **`47.00 GB/s`** algbw |
| `kiln_coll_ipc_broadcast` (cross-process KFD dma-buf) | `64 MiB` | **`1,580 µs`** | **`42.45 GB/s`** |

### CDNA3 Training, Optimizer, QAT & RLVR Primitives (`libkiln_ops`)

| Primitive (`gfx942`, MI325X) | Problem Shape | Measured Latency (Median) | Throughput / Notes |
| --- | --- | ---: | --- |
| `kiln_ops_gemm_fp8` (8-wave MFMA → F32 / BF16) | `4096 × 4096 × 4096` | **`124.5 µs`** / **`145.8 µs`** | **`1,103.7 TF/s`** (F32) / **`942.4 TF/s`** (BF16) |
| `kiln_ops_gemm_fp8` (fused `+Bias+SiLU` → BF16) | `4096 × 4096 × 4096` | **`123.1 µs`** | **`1,116.7 TFLOP/s`** |
| `kiln_ops_gemm_sparse_fp8` (2:4 `v_smfmac` → F32 / BF16) | `4096 × 4096 × 4096` | **`110.1 µs`** / **`110.5 µs`** | **`1,248.6 eff TF/s`** (F32) / **`1,243.8 eff TF/s`** (BF16) |
| `kiln_ops_gemm_sparse_fp8` (2:4 `+Bias+SiLU` → BF16) | `4096 × 4096 × 4096` | **`109.8 µs`** | **`1,251.2 eff TFLOP/s`** |
| `kiln_ops_gemm_bf16` (4-wave MFMA `NT` / `NN` dX / `TN` dW) | `4096 × 4096 × 4096` | **`907.5`** / **`1,425.7`** / **`2,257.6 µs`** | **`151.4`** / **`96.4`** / **`60.9 TFLOP/s`** |
| `kiln_ops_prune_2to4_fp8` (GPU 2:4 magnitude pruner) | `4096 × 4096` FP8 | **`29.3 µs`** | **`931.7 GB/s`** |
| `kiln_ops_moe_plan` (3-stage GPU planner) | `T=4096, k=8, E=128` (`32,768` slots) | **`83.2 µs`** | **Zero CPU sync**, zero scratch |
| `kiln_ops_hadamard_fht` (FHT-128, `ds_bpermute_b32`) | `4096 × 4096` BF16 (`16.8M`) | **`77.1 µs`** | **`870.0 GB/s`** (zero LDS, self-inverse) |
| `kiln_ops_repack_bf16_to_q4` (in-VRAM RLVR repack) | `4096 × 4096` (`16.8M` weights) | **`140.3 µs`** | **`313.9 GB/s`** (`~66.9 ms` extrap. for 8B) |
| `kiln_ops_opt_step_ex` (`ADAMW` F32 state + BF16+SR + CWD) | `16.8M` params | **`146.0 µs`** | **`2,528.5 GB/s`** eff (bit-exact `SplitMix64`) |
| `kiln_ops_opt_step_ex` (`ADAMW8BIT` + BF16+SR + CWD) | `16.8M` params | **`97.1 µs`** | **`1,728.1 GB/s`** eff |
| `kiln_ops_opt_step_ex` (`ADAMW4BIT` NF4 + ZIP-SR) | `16.8M` params | **`137.9 µs`** | **`973.3 GB/s`** eff |
| `kiln_ops_opt_step_ex` (`LION4BIT` NF4 + BF16+SR) | `16.8M` params | **`94.8 µs`** | **`1,238.9 GB/s`** eff |
| `kiln_ops_opt_step_ex` (`DION3` 7-step FP32-MFMA Polar Express) | `512 × 512` / `1024 × 1024` | **`2,811.8 µs`** / **`10.71 ms`** | On-GPU `v_mfma_f32_16x16x4_f32` Gram NS (`||UU^T-I||_∞=0.045`) |
| `kiln_ops_decode_q4_gemv` (`PM4_IB` graph replay) | `4096 × 4096` Q4 | **`25.5 µs`** | **`411.5 GB/s`** |
| `kiln_ops_decode_ffn_q4_swiglu` (`PM4_IB` graph replay) | `14336 × 4096` Q4 Gate+Up+SwiGLU | **`75.4 µs`** | **`973.1 GB/s`** |

See [Training Primitives](training-primitives.md) for the full API reference and pipeline integration mapping.

## 4. End-to-End LLM Inference (`KILN0` Backend in `llama.cpp`)

To validate `kiln` on real production workloads, the `KILN0` ggml backend builds its GFX11 kernels entirely through `libkiln_asm`, stores weights and KV cache zero-copy in `KILN_GPU_HEAP_GTT`, and replays decode graphs through `kiln_gpu_graph`.

Measured on Strix Halo (Radeon 8060S, 128 GB unified LPDDR5X-8000) with `llama-bench -fa 1 -ngl 99 -p 512 -n 32 -r 5` (standalone cold-KV `-p 0 -n 32` peak `tg32` in parentheses):

| Model | Size | Baseline `pp512` | Optimized `pp512` | Gain | Baseline `tg32` | Optimized `tg32` | Gain |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Qwen3.5-35B-A3B `Q8_0`** | 34.36 GiB | 560.0 t/s | **1,210.7 t/s** | **2.16×** | 46.6 t/s | **48.5 t/s** (`50.5`) | **1.04×–1.08×** |

### What Drove the Gains

1. **AQL Graph Capture & Replay (`kiln_gpu_graph`):** Capturing decode graphs (1,342 launches/token on Qwen3.5-35B-A3B) into a persistent GPU kernarg pool with immediate first-packet doorbell kick cut CPU enqueue overhead to `~120–330 µs/token`.
2. **GFX11 FP16 WMMA MoE Prefill (`t32`):** Parallel 256-thread hardware-LDS-atomic MoE planning paired with `64×32×64` FP16 WMMA kernels delivered a **2.16×** prompt-processing speedup on `Q8_0` MoE prefill.
3. **Zero-LDS Wave32 Decode Kernels & Fusions:** Replacing LDS LUTs with bank-conflict-free `ds_bpermute_b32` and fusing attention/norm epilogues drove `Q8_0` decode to **~182 GB/s** end-to-end effective LPDDR5X bandwidth.

### Unified Memory Findings on Strix Halo

- **Where zero-copy unified GTT wins:** Holding weights, KV cache, and activations directly in `KILN_GPU_HEAP_GTT` eliminates all host-device staging copies, PCIe transfers, and VRAM capacity walls (allowing 34+ GiB models to run natively on a single iGPU).
- **Where mid-graph CPU+GPU splitting loses:** We explicitly benchmarked splitting prefill tokens concurrently across the 16 Zen 5 AVX-512 CPU cores and GFX1151 GPU WMMA over coherent GTT. On Qwen3.5-35B-A3B `Q8_0` (`1,216 → 786 t/s`), mid-graph splitting regressed significantly because draining the async GPU queue per layer introduces idle bubbles and both engines contend for the same 256 GB/s LPDDR5X bus while GPU WMMA delivers ~25× higher compute throughput per layer. Keeping compute graphs purely on GPU over zero-copy GTT is strictly faster.

See [Hardware Validation](hardware-validation.md) for the complete device bring-up and test matrix across CTest targets.

## 5. NVIDIA Blackwell (`sm_120`, 2× RTX PRO 6000 Server Edition) Multi-GPU Collectives, Zero-Copy IPC & Idle-GPU Shootout

Measured live on an idle **2× NVIDIA RTX PRO 6000 Blackwell Server Edition** host (`sm_120`, 188 SMs, 96 GiB GDDR7 ECC per GPU, Driver `610.57.04`, PCIe Gen5 ×16 `NODE` topology, zero `libcuda.so`, zero NCCL) against raw CUDA `12.8` P2P ceilings and recorded RTX PRO 6000 PyTorch `2.10.0+cu128` baselines.

### 2× RTX PRO 6000 Blackwell Multi-GPU Collectives, Cross-Process Zero-Copy IPC & 2× DP Training

| Workload (`2× RTX PRO 6000 S`, Pure C11) | Payload / Config | Measured Result | Notes |
| --- | --- | ---: | --- |
| **Raw CUDA P2P Bidir ceiling** | `64 MiB` (`cudaMemcpyPeerAsync`) | `38.38 GB/s` / dir (`76.76 GB/s` agg) | Hardware PCIe Gen5 reference |
| **`kiln_coll_allreduce_f32_p2p` (CE-Push + Local Reduce)** | `16 MiB` (`coll-live`) | **`448.9 µs`** (**`37.38 GB/s`** busbw) | **97.4% of CUDA bidir ceiling** (up `17.0×` from `2.20 GB/s`) |
| **`kiln_coll_ipc_allreduce_f32` (2-proc cross-GPU VRAM)** | `4 MiB` (`coll-ipc`) | **`21.21 GB/s`** algbw / busbw | Zero-copy NVRM `EXPORT_OBJECTS_TO_FD` (`use_p2p=1`, `use_gpu_reduce=1`) |
| **`kiln_gpu_buffer_export_dmabuf` (GPUDirect RDMA)** | `VRAM_DEVICE` on both GPUs | **`ok`** (`NV_ESC_EXPORT_TO_DMABUF_FD`) | Genuine Linux `dma-buf` fd + `mlx5_1` HCA detected |
| **2× DP E2E Training + QAT + RLVR (`ops-train-e2e`)** | 40-step Transformer-MoE+LoRA + 10-step QAT + 8-step RLVR | **`2,575.9 ms`** (loss `4.28 → 0.35`, `12.11×` drop) | **`18/18` params bit-identical** across both Blackwell GPUs |

### Idle-GPU Blackwell Shootout (`kiln-nv-shootout`, Zero `libcuda.so`)

| Model / Benchmark (`RTX PRO 6000 S`, Idle) | Metric | `kiln` (QMDv5 Graph) | PyTorch `2.10+cu128` | Ratio |
| --- | --- | ---: | ---: | ---: |
| **CUBIN Disk Cache Startup** | Cold JIT → Warm Hit | `10.79 ms` → **`0.29 ms`** | — | **36.87×** |
| **Muse-1.5-30B** (52L Dense, Fused BF16 FFN) | `tg128` No-MTP / MTP-3 / MTP-4 | **`28.2`** / **`82.1`** / **`91.2` tok/s** | `27.7` / `79.2` / `87.5` | **1.02×–1.04×** |
| **Qwen4-35B-A3B** (40L, 256E k=8, BF16) | `tg128` No-MTP / MTP-3 / MTP-4 | **`461.6`** / **`829.1`** / **`491.8` tok/s** | `338.9` / `369.5` / `377.0` | **1.30×–2.24×** |
| **NemoChonk-95B-A7B** (40L, 512E k=10, BF16) | `tg128` No-MTP / MTP-3 / MTP-4 | **`233.9`** / **`170.4`** / **`156.1` tok/s** | `208.3` / `168.3` / `157.7` | **0.99×–1.12×** |
| **NemoChonk-95B-A7B** (Native Blackwell MXFP4 BF16-IO) | `pp1024` / MTP-3 / MTP-4 | **`8,947.3`** / **`252.6`** / **`263.3` tok/s** | `5,734.8` / `168.3` / `157.7` (BF16) | **1.50×–1.67×** |
| **Inkling-2-Mini** (48L, 128E k=8, BF16) | `tg128` No-MTP / MTP-3 / MTP-4 | **`354.3`** / **`306.7`** / **`301.4` tok/s** | `207.2` / `243.3` / `236.1` | **1.26×–1.71×** |
| **FP8 E4M3 Small-M Decode** (`NV_FAST_FP8_SMALL_M`) | NemoChonk `tg1` / Muse `tg4` | **`12.59 µs`** (**3,000 GB/s**) / **`92.26 µs`** (**1,443 GB/s**) | — | **19/19** verify PASS |
| **SwiGLU BF16** (`1024×19968`) | 128-bit vectorized | **`20.36 µs`** (**6,025 GB/s**) | `71.53 µs` | **3.51×** |
