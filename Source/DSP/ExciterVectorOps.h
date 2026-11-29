#pragma once

// Optional wide kernels on x86. The rest of the plugin keeps its configured
// minimum instruction set; non-AVX2 systems use the portable JUCE/scalar path.
#if JUCE_USE_SIMD && (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
 #include <immintrin.h>
 #define OXYGEN_EXCITER_AVX2 1
 namespace oxygen::dsp::exciterWide
 {
    inline bool available() noexcept { return __builtin_cpu_supports("avx2"); }

    __attribute__((target("avx2")))
    inline int convolve(const float* x, float* output, int count, int halfOrder,
                        const float* coefficients, int taps) noexcept
    {
        int n = 0;
        for (; n + 32 <= count; n += 32)
        {
            __m256 s0 = _mm256_setzero_ps(), s1 = s0, s2 = s0, s3 = s0;
            const float* left = x + n;
            const float* right = left + halfOrder;
            for (int k = 0; k < taps; ++k, ++left, --right)
            {
                const __m256 h = _mm256_set1_ps(coefficients[k]);
                s0 = _mm256_add_ps(s0, _mm256_mul_ps(h, _mm256_add_ps(_mm256_loadu_ps(left), _mm256_loadu_ps(right))));
                s1 = _mm256_add_ps(s1, _mm256_mul_ps(h, _mm256_add_ps(_mm256_loadu_ps(left + 8), _mm256_loadu_ps(right + 8))));
                s2 = _mm256_add_ps(s2, _mm256_mul_ps(h, _mm256_add_ps(_mm256_loadu_ps(left + 16), _mm256_loadu_ps(right + 16))));
                s3 = _mm256_add_ps(s3, _mm256_mul_ps(h, _mm256_add_ps(_mm256_loadu_ps(left + 24), _mm256_loadu_ps(right + 24))));
            }
            _mm256_storeu_ps(output + n, s0);
            _mm256_storeu_ps(output + n + 8, s1);
            _mm256_storeu_ps(output + n + 16, s2);
            _mm256_storeu_ps(output + n + 24, s3);
        }
        return n;
    }

    __attribute__((target("avx2")))
    inline int lookup(const float* table, int steps, float scale, const float* input, float* output, int count) noexcept
    {
        const auto highest = _mm256_set1_epi32(steps - 1);
        int i = 0;
        for (; i + 8 <= count; i += 8)
        {
            const auto scaled = _mm256_mul_ps(_mm256_add_ps(_mm256_loadu_ps(input+i), _mm256_set1_ps(2.0f)),
                                               _mm256_set1_ps(scale));
            const auto p = _mm256_max_ps(_mm256_setzero_ps(), _mm256_min_ps(scaled, _mm256_set1_ps((float) steps)));
            const auto ix = _mm256_min_epi32(_mm256_cvttps_epi32(p), highest);
            const auto frac = _mm256_sub_ps(p, _mm256_cvtepi32_ps(ix));
            const auto a = _mm256_i32gather_ps(table, ix, 4);
            const auto b = _mm256_i32gather_ps(table+1, ix, 4);
            _mm256_storeu_ps(output+i, _mm256_add_ps(a, _mm256_mul_ps(frac, _mm256_sub_ps(b, a))));
        }
        return i;
    }
 }
#else
 #define OXYGEN_EXCITER_AVX2 0
#endif
