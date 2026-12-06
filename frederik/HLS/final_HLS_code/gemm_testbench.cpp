#include "gemm.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <vector>

static void gemm_sw_ref(
    const std::vector<float>& x,
    const std::vector<float>& w,
    const std::vector<float>& bias,
    std::vector<float>& y_ref,
    int M,
    int K,
    int N,
    bool has_bias
) {
    y_ref.assign(static_cast<std::size_t>(M) * static_cast<std::size_t>(N), 0.0f);
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < N; ++j) {
            float acc = has_bias ? bias[static_cast<std::size_t>(j)] : 0.0f;
            for (int k = 0; k < K; ++k) {
                acc += x[static_cast<std::size_t>(i) * static_cast<std::size_t>(K) + static_cast<std::size_t>(k)] *
                       w[static_cast<std::size_t>(k) * static_cast<std::size_t>(N) + static_cast<std::size_t>(j)];
            }
            y_ref[static_cast<std::size_t>(i) * static_cast<std::size_t>(N) + static_cast<std::size_t>(j)] = acc;
        }
    }
}

static bool run_case(int M, int K, int N, bool has_bias, unsigned int seed) {
    std::srand(seed);
    std::size_t x_size = static_cast<std::size_t>(M) * static_cast<std::size_t>(K);
    std::size_t w_size = static_cast<std::size_t>(K) * static_cast<std::size_t>(N);
    std::size_t y_size = static_cast<std::size_t>(M) * static_cast<std::size_t>(N);

    const std::size_t kAxiBufDepth = 1048576;
    const std::size_t kBiasDepth = 4096;

    std::vector<float> x(std::max(x_size, kAxiBufDepth), 0.0f);
    std::vector<float> w(std::max(w_size, kAxiBufDepth), 0.0f);
    std::vector<float> bias(std::max(static_cast<std::size_t>(N), kBiasDepth), 0.0f);
    std::vector<float> y_hw(std::max(y_size, kAxiBufDepth), 0.0f);
    std::vector<float> y_ref;

    for (std::size_t idx = 0; idx < x_size; ++idx) {
        x[idx] = static_cast<float>(std::rand() % 100) / 50.0f - 1.0f;
    }
    for (std::size_t idx = 0; idx < w_size; ++idx) {
        w[idx] = static_cast<float>(std::rand() % 100) / 50.0f - 1.0f;
    }
    if (has_bias) {
        for (int j = 0; j < N; ++j) {
            bias[static_cast<std::size_t>(j)] = static_cast<float>(std::rand() % 100) / 50.0f - 1.0f;
        }
    }

    gemm_sw_ref(x, w, bias, y_ref, M, K, N, has_bias);
    gemm_hls(
        &x[0],
        &w[0],
        &bias[0],
        &y_hw[0],
        M,
        K,
        N,
        has_bias ? 1 : 0
    );

    float max_err = 0.0f;
    for (std::size_t idx = 0; idx < y_size; ++idx) {
        float err = std::fabs(y_hw[idx] - y_ref[idx]);
        if (err > max_err) {
            max_err = err;
        }
    }

    bool ok = (max_err < 1e-3f);
    std::cout << "[Case M=" << M << ", K=" << K << ", N=" << N
              << ", bias=" << (has_bias ? 1 : 0) << "] "
              << "max_err=" << max_err
              << " -> " << (ok ? "PASS" : "FAIL") << "\n";
    return ok;
}

int main() {
    bool all_ok = true;
    all_ok &= run_case(32, 32, 64, true, 5);
    //all_ok &= run_case(20, 21, 19, false, 10);
    //all_ok &= run_case(20, 21, 19, true, 11);
    //all_ok &= run_case(32, 32, 64, true, 5);
    //all_ok &= run_case(580, 384, 1536, true, 5);
    //all_ok &= run_case(580, 1536, 384, true, 6);
    //all_ok &= run_case(300, 256, 2048, true, 7);
    //all_ok &= run_case(300, 2048, 256, true, 8);
    //all_ok &= run_case(600, 256, 91, true, 9);

    if (!all_ok) {
        std::cerr << "HLS testbench FAILED.\n";
        return 1;
    }
    std::cout << "All HLS testbench cases PASSED.\n";
    return 0;
}
