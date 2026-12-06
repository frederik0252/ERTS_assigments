#include "gemm.h"
#include <ap_int.h>

extern "C" {
void gemm_hls(
    const float* x,
    const float* w,
    const float* bias,
    float* y,
    int M,
    int K,
    int N,
    int has_bias
) {
#pragma HLS INTERFACE m_axi port=x    bundle=gmem0 offset=slave depth=1048576
#pragma HLS INTERFACE m_axi port=w    bundle=gmem1 offset=slave depth=1048576
#pragma HLS INTERFACE m_axi port=bias bundle=gmem0 offset=slave depth=4096
#pragma HLS INTERFACE m_axi port=y    bundle=gmem2 offset=slave depth=1048576

#pragma HLS INTERFACE s_axilite port=x        bundle=control
#pragma HLS INTERFACE s_axilite port=w        bundle=control
#pragma HLS INTERFACE s_axilite port=bias     bundle=control
#pragma HLS INTERFACE s_axilite port=y        bundle=control
#pragma HLS INTERFACE s_axilite port=M        bundle=control
#pragma HLS INTERFACE s_axilite port=K        bundle=control
#pragma HLS INTERFACE s_axilite port=N        bundle=control
#pragma HLS INTERFACE s_axilite port=has_bias bundle=control
#pragma HLS INTERFACE s_axilite port=return   bundle=control

    float x_tile[TILE_M][TILE_K];
    float w_tile[TILE_K][TILE_N];
    float acc_tile[TILE_M][TILE_N];

#pragma HLS ARRAY_PARTITION variable=x_tile cyclic factor=2 dim=2
#pragma HLS ARRAY_PARTITION variable=w_tile cyclic factor=2 dim=1

    if (M <= 0 || K <= 0 || N <= 0) {
        return;
    }

    int num_m_tiles = (M + TILE_M - 1) / TILE_M;
    int num_n_tiles = (N + TILE_N - 1) / TILE_N;
    int num_k_tiles = (K + TILE_K - 1) / TILE_K;

    tile_m_loop: for (int tm = 0; tm < num_m_tiles; ++tm) {
        int m_base = tm * TILE_M;
        int rem_m = M - m_base;
        int valid_m = (rem_m < TILE_M) ? rem_m : TILE_M;

        tile_n_loop: for (int tn = 0; tn < num_n_tiles; ++tn) {
            int n_base = tn * TILE_N;
            int rem_n = N - n_base;
            int valid_n = (rem_n < TILE_N) ? rem_n : TILE_N;

            bias_init_i: for (int i = 0; i < TILE_M; ++i) {
                bias_init_j: for (int j = 0; j < TILE_N; ++j) {
#pragma HLS PIPELINE II=1
                    if (has_bias && j < valid_n) {
                        acc_tile[i][j] = bias[n_base + j];
                    } else {
                        acc_tile[i][j] = 0.0f;
                    }
                }
            }

            tile_k_loop: for (int tk = 0; tk < num_k_tiles; ++tk) {
                int k_base = tk * TILE_K;
                int rem_k = K - k_base;
                int valid_k = (rem_k < TILE_K) ? rem_k : TILE_K;

                load_x_i: for (int i = 0; i < TILE_M; ++i) {
                    load_x_k: for (int k = 0; k < TILE_K; ++k) {
#pragma HLS PIPELINE II=1
                        if (i < valid_m && k < valid_k) {
                            x_tile[i][k] = x[(m_base + i) * K + (k_base + k)];
                        } else {
                            x_tile[i][k] = 0.0f;
                        }
                    }
                }

                load_w_k: for (int k = 0; k < TILE_K; ++k) {
                    load_w_j: for (int j = 0; j < TILE_N; ++j) {
#pragma HLS PIPELINE II=1
                        if (k < valid_k && j < valid_n) {
                            w_tile[k][j] = w[(k_base + k) * N + (n_base + j)];
                        } else {
                            w_tile[k][j] = 0.0f;
                        }
                    }
                }

                mac_i: for (int i = 0; i < TILE_M; ++i) {
                    mac_j: for (int j = 0; j < TILE_N; ++j) {
#pragma HLS PIPELINE II=1
                        float sum = acc_tile[i][j];
                        mac_k: for (int k = 0; k < TILE_K; ++k) {
#pragma HLS UNROLL factor=2
                            sum += x_tile[i][k] * w_tile[k][j];
                        }
                        acc_tile[i][j] = sum;
                    }
                }
            }

            store_y_i: for (int i = 0; i < TILE_M; ++i) {
                store_y_j: for (int j = 0; j < TILE_N; ++j) {
#pragma HLS PIPELINE II=1
                    if (i < valid_m && j < valid_n) {
                        y[(m_base + i) * N + (n_base + j)] = acc_tile[i][j];
                    }
                }
            }
        }
    }
}
}
