# Hardware Acceleration Conclusion: `gemm_hls` on Zybo (`xc7z010clg400-1`)

## Overview

This project integrated and benchmarked the `gemm_hls` high-level synthesis (HLS) IP core on a Xilinx Zybo (`xc7z010clg400-1`) Zynq-7000 SoC against a baseline ARM Cortex-A9 software implementation (`linear_gemm_sw`). The Vivado block design connected `gemm_hls_0` control registers over `ps7_0_axi_periph` (`S_AXI_GP0`) and memory master interfaces (`m_axi_gmem0`, `m_axi_gmem1`, `m_axi_gmem2`) through AXI SmartConnect into `S_AXI_HP0` for DDR access.

After resolving runtime allocation, compiler optimization, and weight matrix layout differences, the hardware accelerator achieved an exact numerical match (`Max abs diff: 0.000e+00`) and a **1.58x** speedup over optimized ARM software for `M=256, K=192, N=192` (`use_bias=true`).

## Final Benchmark Results

### Full-Scale Benchmark (`M=256, K=192, N=192`, `use_bias=true`, 10 timed runs)

* **MACs:** `9,437,184`

* **Total Buffer Footprint:** `528.750 KiB`

* **Per-Frame I/O (weights cached):** `384.000 KiB`

* **SW Median Latency (`-O2`):** `111.431 ms` (consistent `~111.41–111.49 ms` across runs)

* **HW Median Latency:** `70.467 ms` (consistent `~70.465–70.468 ms` across runs)

* **Speedup (SW / HW):** **1.58x**

* **Max Abs Diff (SW vs. HW):** `0.000e+00`

* **Sample `output[0]` (SW & HW):** `19.587595`

### Small-Scale Sanity Check (`M=4, K=4, N=4`, `use_bias=false`, 10 timed runs)

* **MACs:** `64`

* **SW Median Latency:** `0.001 ms`

* **HW Median Latency:** `0.133 ms` (**0.01x** speedup due to fixed AXI-Lite control setup and DMA/burst overhead)

* **Max Abs Diff (SW vs. HW):** `0.000e+00`

* **Sample `output[0]` (SW & HW):** `2.373000`

## Key Issues Encountered and Resolutions

### 1. `std::bad_alloc` on Bare-Metal Heap Allocation

* **Issue:** Running the `M=256, K=192, N=192` benchmark threw `std::bad_alloc` when allocating `std::vector<float>` buffers (`~528.75 KiB` total buffer footprint across input, weights, bias, and SW/HW output arrays) because the default standalone BSP/linker heap size was too small.

* **Resolution:** Increased the heap size in the BSP / linker script (`lscript.ld` / BSP settings) to accommodate the required DDR buffer allocations and rebuilt the BSP and application (`gemm_hardware_test`).

### 2. Slower Software Baseline Due to Compiler Optimization Flag

* **Issue:** An initial run in `gemm_hardware_test` showed a `[SW]` median latency of `393.509 ms` compared to the expected `~111.4 ms` baseline run.

* **Resolution:** Updated the compiler optimization setting in `gemm_hardware_test` (**Properties > C/C++ Build > Settings > ARM v7 gcc C++ compiler > Optimization**) to `-O2`, bringing the ARM software median latency down to `111.415 ms`–`111.431 ms`.

### 3. Numerical Mismatch from Weight Matrix Layout (`[N, K]` vs. `[K, N]`)

* **Issue:** Early hardware runs produced large numerical discrepancies—such as `Max abs diff: 3.642e+01` (`HW output[0]: -0.464400` vs. `SW output[0]: 19.587595`) at `256x192x192` and `Max abs diff: 2.556e-01` (`HW output[0]: 2.126400` vs. `SW output[0]: 2.373000`) even on a bias-free `4x4x4` test.

* **Root Cause:** `linear_gemm_sw` treated `weight_t` as `[N, K]` row-major (`j * K + k`), whereas `gemm_hls` indexed weights in `[K, N]` row-major order (`w[(k_base + k) * N + (n_base + j)]`).

* **Resolution:** Added `transpose_nk_to_kn` in `main.cc` to pack weights into `[K, N]` layout (`weight_kn`) and flushed `weight_kn` from the ARM data cache (`Xil_DCacheFlushRange`) prior to launching `gemm_hls_0`. This eliminated the discrepancy (`Max abs diff: 0.000e+00`) on both `4x4x4` and `256x192x192`.

### 4. Cache Coherency and Small-Matrix Overhead

* **Cache Coherency:** Because `gemm_hls_0` reads and writes DDR via `S_AXI_HP0`, `Xil_DCacheFlushRange` on input/weight/bias/output buffers before `XGemm_hls_Start` and `Xil_DCacheInvalidateRange` on the output buffer after `XGemm_hls_IsDone` were essential to prevent stale cached reads or writes.

* **Workload Scaling:** On tiny matrices (`4x4x4`), fixed control/transaction overhead (`~0.133 ms`) exceeds the `0.001 ms` ARM execution time, whereas larger compute workloads (`256x192x192`, `9.44M` MACs) amortize that overhead and yield a net **1.58x** speedup.

## Takeaways for Future Acceleration Work

* **Match memory layouts explicitly:** Always verify row/column strides and transpose conventions between host software and HLS `m_axi` burst indexing before debugging numerical mismatches.

* **Pre-transpose static weights offline:** Transposing weights on the ARM CPU adds runtime overhead; for static model weights, storing them pre-transposed in `[K, N]` layout avoids runtime rearrangement.

* **Target compute-bound layer sizes:** Offloading small layers incurs fixed AXI/control overhead, so hardware acceleration is most beneficial when matrix dimensions provide enough MACs to amortize setup and memory transfer latency.