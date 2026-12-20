// The arithmetic the speech models spend their time in, and the threads that share it.
#pragma once
#include <cstddef>
#include <functional>

namespace nn {

// work(from, to) over 0..n, shared between threads when n is above grain
void parallel(size_t n, size_t grain, const std::function<void(size_t, size_t)>& work);

// C(m x n) += A(m x k) * B(k x n); lda, ldb, ldc are the distances between rows
void gemm(size_t m, size_t n, size_t k, const float* a, size_t lda, const float* b, size_t ldb, float* c, size_t ldc);

// y += s * x
void axpy(size_t n, float s, const float* x, float* y);

}  // namespace nn
