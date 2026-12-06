# `gemm_hls` Optimization Methodology (V0–V3)

**Target Platform:** Zybo Rev B (`xc7z010clg400-1`)  
**Resource & Timing Budgets:** `80` DSP48E, `60` BRAM_18K, `10.00 ns` target clock (`100 MHz`)  
**Target Workload:** RF-DETR Nano GEMM layers (`580×384×1536`, `580×1536×384`, `300×256×2048`, `300×2048×256`, `600×256×91`) + verification case (`32×32×64`)

---

## 1. Starting Point: V0 (Barebones Tiled Baseline)

**V0** establishes a functionally verified hardware reference before any throughput or parallelization pragmas are applied.

* **Architecture:** `gemm_hls` executes a single monolithic function with nested tile loops (`tm`, `tn`, `tk`) and inner element loops (`i`, `j`, `k`) operating on local arrays (`x_tile[TILE_M][TILE_K]`, `w_tile[TILE_K][TILE_N]`, `acc_tile[TILE_M][TILE_N]`). External matrices (`x`, `w`, `bias`, `y`) are accessed over `m_axi` bundles (`gmem0`, `gmem1`, `gmem2`) with explicit `depth` settings (`1048576` / `4096`) to support C/RTL co-simulation.
* **Performance & Resource Profile:**
  * **Synthesis:** Meets timing (`8.75 ns < 10.00 ns`) with minimal footprint (`9` `BRAM_18K`, `17` `DSP48E`).
  * **RTL Co-Simulation (`32×32×64`):** `955,830` clock cycles (`~9.56 ms` at `100 MHz`), passing functional checks (`max_err = 0`).
* **Primary Bottlenecks Identified in V0:**
  1. **Unpipelined inner loops:** Every iteration of initialization, tile load, MAC accumulation, and tile store executes sequentially, paying full multi-cycle scheduling latency per element.
  2. **Uncoalesced / suboptimal AXI transfers:** Without pipelined inner transfer loops, `m_axi` reads/writes suffer high per-access bus overhead.
  3. **Single-lane MAC execution & BRAM port contention:** Only one floating-point multiply-accumulate (`sum += x_tile[i][k] * w_tile[k][j]`) progresses at a time, and default BRAM mapping restricts simultaneous multi-element reads.

---

## 2. Progressive Optimization Plan (V1–V3)

### V1: Loop Pipelining & Burst-Friendly AXI Access

**Goal:** Eliminate sequential iteration overhead in V0 by overlapping loop iterations (`#pragma HLS PIPELINE`) and enabling contiguous `m_axi` bursts, while keeping BRAM and DSP usage close to V0.

* **Method:**
  * Apply `#pragma HLS PIPELINE` to the innermost loops across all four phases of `gemm_hls`:
    1. Bias/zero initialization of `acc_tile[i][j]`
    2. Loading `x_tile[i][k]` (stepping along contiguous `k` in row-major `x[global_i * K + global_k]`)
    3. Loading `w_tile[k][j]` (stepping along contiguous `j` in row-major `w[global_k * N + global_j]`)
    4. Inner MAC accumulation (`k` loop) and storing `acc_tile[i][j]` back to `y[global_i * N + global_j]`
  * Keep local array partitioning and loop unrolling disabled so the isolated impact of pipelining and burst inference can be measured cleanly against V0.
* **Expected Trade-offs vs. V0:**
  * **Latency:** Large reduction in cycle count compared to V0's `955,830` cycles as loop iterations overlap (limited primarily by floating-point addition `fadd` loop-carried dependency latency on `sum` in the `k` reduction loop).
  * **Resources:** `BRAM_18K` remains nearly identical to V0 (`~9`), while `FF`, `LUT`, and `DSP48E` increase moderately to support pipelined datapaths and burst address generation.

---

### V2: On-Chip Tiling Refinement & Array Partitioning

**Goal:** Remove memory-port bottlenecks exposed by V1's pipelined loops and maximize on-chip data reuse across `(M, K, N)` within the Zynq-7010's `60` `BRAM_18K` limit.

* **Method:**
  * Tune tile dimensions (`TILE_M`, `TILE_K`, `TILE_N`) so `x_tile`, `w_tile`, and `acc_tile` fit comfortably inside the `60` `BRAM_18K` budget while maximizing reuse of loaded `x` and `w` blocks across inner MAC iterations.
  * Apply `#pragma HLS ARRAY_PARTITION` (using `cyclic` or `block` factors aligned with planned compute parallelism, or `complete` on small dimensions) to `x_tile`, `w_tile`, and `acc_tile`.
  * *Why this matters after V1:* In V0/V1, each local tile array maps to standard single/dual-port BRAMs, allowing at most 1–2 reads/writes per clock cycle. Partitioning splits arrays across independent memory banks/registers so parallel MAC operations do not stall waiting on BRAM ports.
* **Expected Trade-offs vs. V1:**
  * **Latency & Memory Bandwidth:** Eliminates BRAM port stalls and cuts repeated external DDR (`m_axi`) traffic across large RF-DETR Nano layers (`580×1536`, `300×2048`).
  * **Resources:** `BRAM_18K` and `FF`/`LUT` multiplexer logic increase noticeably—must be bounded carefully so `BRAM_18K <= 60`.

---

### V3: Loop Unrolling & MAC Scaling Within Zybo Budgets

**Goal:** Scale compute throughput from a single MAC lane per cycle (V1/V2) to multiple parallel floating-point MACs per cycle using `#pragma HLS UNROLL`, bounded strictly by Zybo hardware limits.

* **Method:**
  * Apply controlled `#pragma HLS UNROLL factor=U` on the inner compute loop (`k` and/or `j`) matched directly to the `ARRAY_PARTITION` factors introduced in V2.
  * Address floating-point reduction dependencies (e.g., unrolling along `j` with partitioned `w_tile` and `acc_tile`, or using partial accumulation) so multiple independent `fmul` + `fadd` lanes execute concurrently without stalling on a single `sum` dependency chain.
* **Expected Trade-offs vs. V2:**
  * **Latency:** Substantial speedup on compute-bound RF-DETR Nano matrix multiplications (`342M` MACs on `580×384×1536`).
  * **Resources & Timing:** Directly constrained by the Zybo's **`80` `DSP48E`** ceiling (since V0 already uses `17` `DSP48E` for a single floating-point MAC path) and the **`10.00 ns`** clock period (`100 MHz`), as wider unrolling adds DSP instances and routing fan-out.

---

## 3. Summary Comparison Matrix (V0–V3)

| Version | Primary Directives / Techniques | Bottleneck Targeted | Key Zybo (`xc7z010clg400-1`) Watch-Out |
| :--- | :--- | :--- | :--- |
| **V0** | None (barebones tiled baseline + `m_axi`) | Functional reference (`955,830` cycles on `32×32×64`) | Baseline (`8.75 ns`, `9` BRAM, `17` DSP) |
| **V1** | `#pragma HLS PIPELINE` on inner loops + burst-aligned access | Sequential loop execution & single-beat AXI overhead | `fadd` loop-carried `II` & `10.00 ns` clock |
| **V2** | Tile sizing (`TM, TK, TN`) + `#pragma HLS ARRAY_PARTITION` | BRAM port contention & repeated DDR fetches | `60` `BRAM_18K` cap & LUT/FF mux growth |
| **V3** | `#pragma HLS UNROLL` (matched to partition factors) | Single-lane MAC compute throughput | `80` `DSP48E` cap & timing closure |

---

## 4. Relevance of `TRIPCOUNT` and `INLINE` to `gemm_hls`

In standard Vivado HLS performance labs (such as streaming image pipelines), `TRIPCOUNT` and `INLINE` directives are frequently demonstrated alongside `PIPELINE`. Their role in `gemm_hls` relative to **V0** is distinct:

### `TRIPCOUNT` (`#pragma HLS loop_tripcount min=... max=...`)

* **What it does:** Provides Vivado HLS with expected minimum and maximum iteration counts for loops whose bounds are determined at runtime rather than compile time. Without `TRIPCOUNT`, HLS reports `?` for total latency in synthesis reports because it cannot statically compute trip counts.
* **Impact on hardware:** **None.** `TRIPCOUNT` is strictly a reporting/estimation hint; it does not alter generated RTL, resource utilization, or actual cycle counts in co-simulation.
* **Relevance to `gemm_hls`:**
  * Inner loops (`i`, `j`, `k`) use compile-time constants (`TILE_M`, `TILE_K`, `TILE_N`), so their trip counts are already known statically.
  * Outer tile loops (`tm`, `tn`, `tk`) depend on runtime arguments `M`, `N`, and `K`. Adding `loop_tripcount` on `tm`, `tn`, and `tk` (matching the RF-DETR Nano layer bounds) is **optional and helpful only for cleaner synthesis latency estimates**, not for improving V1–V3 hardware speed.

### `INLINE` (`#pragma HLS INLINE` / `#pragma HLS INLINE off`)

* **What it does:** Controls whether Vivado HLS merges (inlines) a sub-function into its caller or preserves it as a separate RTL module instance. By default, HLS automatically inlines small sub-functions.
* **Relevance to `gemm_hls`:**
  * **Not relevant in the current V0–V3 architecture.** In V0, the entire kernel is implemented inside a single top-level `gemm_hls` function using inline `for` loops—there are no helper sub-functions to inline or keep separate.
  * `INLINE off` would only become relevant if `gemm_hls` were refactored into separate sub-functions (e.g., `load_tiles()`, `compute_tile()`, `store_tile()`) to isolate module hierarchies or apply function-level `DATAFLOW`.