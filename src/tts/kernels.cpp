#include "tts/kernels.h"
#include <immintrin.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace nn {
namespace {

// A few threads that wait for work. One job at a time: whoever finds them busy does its own work alone.
class Pool {
public:
    Pool() {
        const unsigned hw = std::thread::hardware_concurrency();
        const unsigned n = std::min(8u, hw > 2 ? hw / 2 : 1u);
        for (unsigned t = 1; t < n; t++) threads_.emplace_back([this] { serve(); }).detach();
    }
    void run(size_t n, size_t grain, const std::function<void(size_t, size_t)>& work) {
        std::unique_lock<std::mutex> only(user_, std::try_to_lock);
        if (!only.owns_lock() || threads_.empty()) { work(0, n); return; }
        {
            std::lock_guard<std::mutex> lock(m_);
            work_ = &work; n_ = n; step_ = std::max(grain, n / ((threads_.size() + 1) * 3) + 1);
            next_ = 0; left_ = threads_.size(); turn_++;
        }
        wake_.notify_all();
        share();
        std::unique_lock<std::mutex> lock(m_);
        done_.wait(lock, [this] { return left_ == 0; });
    }

private:
    void share() {
        for (;;) {
            const size_t from = next_.fetch_add(step_);
            if (from >= n_) return;
            (*work_)(from, std::min(n_, from + step_));
        }
    }
    void serve() {
        unsigned long long seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(m_);
                wake_.wait(lock, [&] { return turn_ != seen; });
                seen = turn_;
            }
            share();
            std::lock_guard<std::mutex> lock(m_);
            if (--left_ == 0) done_.notify_all();
        }
    }
    std::vector<std::thread> threads_;
    std::mutex user_, m_;
    std::condition_variable wake_, done_;
    const std::function<void(size_t, size_t)>* work_ = nullptr;
    size_t n_ = 0, step_ = 1, left_ = 0;
    std::atomic<size_t> next_{0};
    unsigned long long turn_ = 0;
};

Pool& pool() { static Pool* p = new Pool(); return *p; }     // never torn down: its threads run to the end

const bool kAvx2 = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");

// R rows of A at once against 16, then 8, then single columns of B
template <int R>
__attribute__((target("avx2,fma"), always_inline)) inline void rows(size_t n, size_t k, const float* a, size_t lda,
                                                                    const float* b, size_t ldb, float* c, size_t ldc) {
    size_t j = 0;
    for (; j + 16 <= n; j += 16) {
        __m256 s0[R], s1[R];
        for (int r = 0; r < R; r++) { s0[r] = _mm256_loadu_ps(c + r * ldc + j); s1[r] = _mm256_loadu_ps(c + r * ldc + j + 8); }
        for (size_t p = 0; p < k; p++) {
            const __m256 b0 = _mm256_loadu_ps(b + p * ldb + j), b1 = _mm256_loadu_ps(b + p * ldb + j + 8);
            for (int r = 0; r < R; r++) {
                const __m256 v = _mm256_broadcast_ss(a + r * lda + p);
                s0[r] = _mm256_fmadd_ps(v, b0, s0[r]);
                s1[r] = _mm256_fmadd_ps(v, b1, s1[r]);
            }
        }
        for (int r = 0; r < R; r++) { _mm256_storeu_ps(c + r * ldc + j, s0[r]); _mm256_storeu_ps(c + r * ldc + j + 8, s1[r]); }
    }
    for (; j + 8 <= n; j += 8) {
        __m256 s[R];
        for (int r = 0; r < R; r++) s[r] = _mm256_loadu_ps(c + r * ldc + j);
        for (size_t p = 0; p < k; p++) {
            const __m256 b0 = _mm256_loadu_ps(b + p * ldb + j);
            for (int r = 0; r < R; r++) s[r] = _mm256_fmadd_ps(_mm256_broadcast_ss(a + r * lda + p), b0, s[r]);
        }
        for (int r = 0; r < R; r++) _mm256_storeu_ps(c + r * ldc + j, s[r]);
    }
    for (; j < n; j++)
        for (int r = 0; r < R; r++) {
            float s = c[r * ldc + j];
            for (size_t p = 0; p < k; p++) s += a[r * lda + p] * b[p * ldb + j];
            c[r * ldc + j] = s;
        }
}

__attribute__((target("avx2,fma"))) void gemmAvx(size_t m, size_t n, size_t k, const float* a, size_t lda,
                                                 const float* b, size_t ldb, float* c, size_t ldc) {
    size_t i = 0;
    for (; i + 4 <= m; i += 4) rows<4>(n, k, a + i * lda, lda, b, ldb, c + i * ldc, ldc);
    for (; i < m; i++) rows<1>(n, k, a + i * lda, lda, b, ldb, c + i * ldc, ldc);
}

void gemmPlain(size_t m, size_t n, size_t k, const float* a, size_t lda, const float* b, size_t ldb, float* c, size_t ldc) {
    for (size_t i = 0; i < m; i++)
        for (size_t p = 0; p < k; p++) {
            const float v = a[i * lda + p];
            const float* row = b + p * ldb;
            float* out = c + i * ldc;
            for (size_t j = 0; j < n; j++) out[j] += v * row[j];
        }
}

__attribute__((target("avx2,fma"))) void axpyAvx(size_t n, float s, const float* x, float* y) {
    const __m256 v = _mm256_set1_ps(s);
    size_t j = 0;
    for (; j + 8 <= n; j += 8) _mm256_storeu_ps(y + j, _mm256_fmadd_ps(v, _mm256_loadu_ps(x + j), _mm256_loadu_ps(y + j)));
    for (; j < n; j++) y[j] += s * x[j];
}

}  // namespace

void parallel(size_t n, size_t grain, const std::function<void(size_t, size_t)>& work) {
    if (n <= grain) { if (n) work(0, n); return; }
    pool().run(n, grain, work);
}

void gemm(size_t m, size_t n, size_t k, const float* a, size_t lda, const float* b, size_t ldb, float* c, size_t ldc) {
    if (!m || !n || !k) return;
    const auto kernel = kAvx2 ? gemmAvx : gemmPlain;
    const size_t each = n * k;                          // multiplications in one row
    const size_t grain = std::max<size_t>(4, 200000 / each + 1);
    if (m > grain) parallel(m, grain, [&](size_t from, size_t to) { kernel(to - from, n, k, a + from * lda, lda, b, ldb, c + from * ldc, ldc); });
    else if (m * each > 800000 && n >= 64)              // few rows, many columns: the columns are shared
        parallel(n, 32, [&](size_t from, size_t to) { kernel(m, to - from, k, a, lda, b + from, ldb, c + from, ldc); });
    else kernel(m, n, k, a, lda, b, ldb, c, ldc);
}

void axpy(size_t n, float s, const float* x, float* y) {
    if (kAvx2) axpyAvx(n, s, x, y);
    else for (size_t j = 0; j < n; j++) y[j] += s * x[j];
}

}  // namespace nn
