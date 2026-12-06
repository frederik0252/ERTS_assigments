#ifndef GEMM_H
#define GEMM_H

static const int TILE_M = 32;
static const int TILE_K = 32;
static const int TILE_N = 32;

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
);
}

#endif
