#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

#include "xil_cache.h"
#include "xparameters.h"
#include "xtime_l.h"
#include "xgemm_hls.h"

template <typename T>
inline void do_not_optimize(const T& val) {
    asm volatile("" : : "r,m"(val) : "memory");
}

// Mirrors PyTorch torch.nn.functional.linear(input, weight_t, bias):
//   input:    [M, K] row-major (e.g. num_tokens x in_features)
//   weight_t: [N, K] row-major (PyTorch nn.Linear.weight has shape [out_features=N, in_features=K])
//   bias:     [N] optional vector; pass nullptr if bias=None in Python
//   output:   [M, N] row-major
void linear_gemm_sw(const float* input,
                    const float* weight_t,
                    const float* bias,
                    float* output,
                    int M, int N, int K) {
    for (int i = 0; i < M; ++i) {
        const float* x_row = input + static_cast<size_t>(i) * K;
        float* y_row = output + static_cast<size_t>(i) * N;

        for (int j = 0; j < N; ++j) {
            const float* w_row = weight_t + static_cast<size_t>(j) * K;
            float acc = (bias != nullptr) ? bias[j] : 0.0f;

            for (int k = 0; k < K; ++k) {
                acc += x_row[k] * w_row[k];
            }
            y_row[j] = acc;
        }
    }
}

void transpose_nk_to_kn(const float* weight_t, float* weight_kn, int N, int K) {
    for (int j = 0; j < N; ++j) {
        for (int k = 0; k < K; ++k) {
            weight_kn[static_cast<size_t>(k) * N + j] =
                weight_t[static_cast<size_t>(j) * K + k];
        }
    }
}

bool init_gemm_hw(XGemm_hls& gemm_inst) {
#ifdef XPAR_XGEMM_HLS_0_DEVICE_ID
    XGemm_hls_Config* cfg = XGemm_hls_LookupConfig(XPAR_XGEMM_HLS_0_DEVICE_ID);
#else
    XGemm_hls_Config* cfg = XGemm_hls_LookupConfig(0);
#endif
    if (cfg == nullptr) {
        std::cerr << "ERROR: XGemm_hls_LookupConfig failed.\n";
        return false;
    }
    if (XGemm_hls_CfgInitialize(&gemm_inst, cfg) != XST_SUCCESS) {
        std::cerr << "ERROR: XGemm_hls_CfgInitialize failed.\n";
        return false;
    }
    return true;
}

// gemm_hls expects w in [K, N] row-major layout: w[k * N + j]
bool linear_gemm_hw(XGemm_hls& gemm_inst,
                    const float* input,
                    const float* weight_kn,
                    const float* bias,
                    float* output,
                    int M, int N, int K) {
    if (!XGemm_hls_IsReady(&gemm_inst)) {
        std::cerr << "ERROR: gemm_hls IP not ready.\n";
        return false;
    }

    const size_t in_bytes  = static_cast<size_t>(M) * K * sizeof(float);
    const size_t w_bytes   = static_cast<size_t>(K) * N * sizeof(float);
    const size_t b_bytes   = (bias != nullptr) ? (static_cast<size_t>(N) * sizeof(float)) : sizeof(float);
    const size_t out_bytes = static_cast<size_t>(M) * N * sizeof(float);

    Xil_DCacheFlushRange(static_cast<INTPTR>(reinterpret_cast<UINTPTR>(input)), in_bytes);
    Xil_DCacheFlushRange(static_cast<INTPTR>(reinterpret_cast<UINTPTR>(weight_kn)), w_bytes);
    if (bias != nullptr) {
        Xil_DCacheFlushRange(static_cast<INTPTR>(reinterpret_cast<UINTPTR>(bias)), b_bytes);
    }
    Xil_DCacheFlushRange(static_cast<INTPTR>(reinterpret_cast<UINTPTR>(output)), out_bytes);

    const u32 x_addr    = static_cast<u32>(reinterpret_cast<UINTPTR>(input));
    const u32 w_addr    = static_cast<u32>(reinterpret_cast<UINTPTR>(weight_kn));
    const u32 bias_addr = (bias != nullptr) ? static_cast<u32>(reinterpret_cast<UINTPTR>(bias)) : 0u;
    const u32 y_addr    = static_cast<u32>(reinterpret_cast<UINTPTR>(output));

    XGemm_hls_Set_x(&gemm_inst, x_addr);
    XGemm_hls_Set_w(&gemm_inst, w_addr);
    XGemm_hls_Set_bias(&gemm_inst, bias_addr);
    XGemm_hls_Set_y(&gemm_inst, y_addr);
    XGemm_hls_Set_M(&gemm_inst, static_cast<u32>(M));
    XGemm_hls_Set_K(&gemm_inst, static_cast<u32>(K));
    XGemm_hls_Set_N(&gemm_inst, static_cast<u32>(N));
    XGemm_hls_Set_has_bias(&gemm_inst, (bias != nullptr) ? 1u : 0u);

    XGemm_hls_Start(&gemm_inst);
    while (!XGemm_hls_IsDone(&gemm_inst)) {
        // Wait for HLS accelerator completion
    }

    Xil_DCacheInvalidateRange(static_cast<INTPTR>(reinterpret_cast<UINTPTR>(output)), out_bytes);
    return true;
}

double ticks_to_ms(XTime start_t, XTime end_t) {
    return (static_cast<double>(end_t - start_t) * 1000.0) /
           static_cast<double>(COUNTS_PER_SECOND);
}

double median_ms(std::vector<double> times) {
    std::sort(times.begin(), times.end());
    size_t n = times.size();
    if (n % 2 == 0) {
        return 0.5 * (times[n / 2 - 1] + times[n / 2]);
    }
    return times[n / 2];
}

float max_abs_diff(const std::vector<float>& a, const std::vector<float>& b) {
    float max_err = 0.0f;
    size_t count = std::min(a.size(), b.size());
    for (size_t i = 0; i < count; ++i) {
        float diff = std::fabs(a[i] - b[i]);
        if (diff > max_err) {
            max_err = diff;
        }
    }
    return max_err;
}

int main() {
    const int M = 256;
    const int K = 192;
    const int N = 192;
    const int runs = 10;
    const bool use_bias = true;

    std::vector<float> input(static_cast<size_t>(M) * K);
    std::vector<float> weight_t(static_cast<size_t>(N) * K);
    std::vector<float> weight_kn(static_cast<size_t>(K) * N);
    std::vector<float> bias(use_bias ? static_cast<size_t>(N) : 1, 0.0f);
    std::vector<float> output_sw(static_cast<size_t>(M) * N, 0.0f);
    std::vector<float> output_hw(static_cast<size_t>(M) * N, 0.0f);

    for (size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<float>(static_cast<int>(i % 97) - 48) * 0.02f;
    }
    for (size_t i = 0; i < weight_t.size(); ++i) {
        weight_t[i] = static_cast<float>(static_cast<int>(i % 89) - 44) * 0.015f;
    }
    for (size_t j = 0; j < bias.size(); ++j) {
        bias[j] = static_cast<float>(static_cast<int>(j % 31) - 15) * 0.005f;
    }

    transpose_nk_to_kn(weight_t.data(), weight_kn.data(), N, K);
    const float* bias_ptr = use_bias ? bias.data() : nullptr;

    // --- Software (ARM) Benchmark ---
    linear_gemm_sw(input.data(), weight_t.data(), bias_ptr, output_sw.data(), M, N, K);
    do_not_optimize(output_sw[0]);

    std::vector<double> sw_times;
    sw_times.reserve(runs);
    for (int r = 0; r < runs; ++r) {
        XTime t0, t1;
        XTime_GetTime(&t0);
        linear_gemm_sw(input.data(), weight_t.data(), bias_ptr, output_sw.data(), M, N, K);
        XTime_GetTime(&t1);
        do_not_optimize(output_sw[0]);

        double ms = ticks_to_ms(t0, t1);
        sw_times.push_back(ms);
        std::cout << "[SW] Run " << (r + 1) << ": "
                  << std::fixed << std::setprecision(3) << ms << " ms\n";
    }

    // --- Hardware (gemm_hls) Benchmark ---
    XGemm_hls gemm_inst;
    bool hw_ok = init_gemm_hw(gemm_inst);
    std::vector<double> hw_times;
    hw_times.reserve(runs);

    if (hw_ok) {
        hw_ok = linear_gemm_hw(gemm_inst, input.data(), weight_kn.data(),
                               bias_ptr, output_hw.data(), M, N, K);
        do_not_optimize(output_hw[0]);
    }

    if (hw_ok) {
        for (int r = 0; r < runs; ++r) {
            XTime t0, t1;
            XTime_GetTime(&t0);
            hw_ok = linear_gemm_hw(gemm_inst, input.data(), weight_kn.data(),
                                   bias_ptr, output_hw.data(), M, N, K);
            XTime_GetTime(&t1);
            do_not_optimize(output_hw[0]);

            if (!hw_ok) {
                break;
            }
            double ms = ticks_to_ms(t0, t1);
            hw_times.push_back(ms);
            std::cout << "[HW] Run " << (r + 1) << ": "
                      << std::fixed << std::setprecision(3) << ms << " ms\n";
        }
    }

    const size_t input_bytes  = input.size() * sizeof(float);
    const size_t weight_bytes = (use_bias ? (weight_kn.size() + bias.size()) : weight_kn.size()) * sizeof(float);
    const size_t output_bytes = output_sw.size() * sizeof(float);
    const size_t total_bytes  = input_bytes + weight_bytes + output_bytes;
    const size_t per_frame_stream_bytes = input_bytes + output_bytes;
    const uint64_t macs = static_cast<uint64_t>(M) * N * K;

    const double sw_med = median_ms(sw_times);

    std::cout << "\n=== GEMM Comparison (M=" << M << ", K=" << K << ", N=" << N
              << ", bias=" << (use_bias ? "true" : "false") << ") ===\n";
    std::cout << "  MACs:                     " << macs << "\n";
    std::cout << "  Total buffer footprint:   " << (total_bytes / 1024.0) << " KiB\n";
    std::cout << "  Per-frame I/O (w cached): " << (per_frame_stream_bytes / 1024.0) << " KiB\n";
    std::cout << "  SW median latency:        " << std::fixed << std::setprecision(3) << sw_med << " ms\n";
    std::cout << "  SW sample output[0]:      " << std::setprecision(6) << output_sw[0] << "\n";

    if (hw_ok && !hw_times.empty()) {
        const double hw_med = median_ms(hw_times);
        const double speedup = (hw_med > 0.0) ? (sw_med / hw_med) : 0.0;
        const float err = max_abs_diff(output_sw, output_hw);

        std::cout << "  HW median latency:        " << std::fixed << std::setprecision(3) << hw_med << " ms\n";
        std::cout << "  Speedup (SW / HW):        " << std::setprecision(2) << speedup << "x\n";
        std::cout << "  Max abs diff (SW vs HW):  " << std::scientific << std::setprecision(3) << err << "\n";
        std::cout << "  HW sample output[0]:      " << std::fixed << std::setprecision(6) << output_hw[0] << "\n";
    } else {
        std::cout << "  HW run skipped/incomplete.\n";
    }

    return 0;
}
