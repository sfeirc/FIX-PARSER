#pragma once
#include <cstddef>
#include <cstring>

#ifdef __x86_64__
#  include <immintrin.h>
#  include <cpuid.h>
#endif

namespace fix {
namespace detail {

// ─── Scalar fallback ────────────────────────────────────────────────────────

[[nodiscard]] inline const char*
scalar_find_soh(const char* begin, const char* end) noexcept {
    for (; begin != end; ++begin) {
        if (*begin == '\x01') return begin;
    }
    return end;
}

// ─── SSE 4.2 implementation ──────────────────────────────────────────────────

#if defined(__x86_64__)
[[nodiscard, gnu::target("sse4.2")]] inline const char*
sse42_find_soh(const char* begin, const char* end) noexcept {
#  ifdef __SSE4_2__
    const __m128i soh = _mm_set1_epi8('\x01');
    const char*   p   = begin;
    const char*   fast_end = end - 15;
    for (; p < fast_end; p += 16) {
        __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        __m128i cmp   = _mm_cmpeq_epi8(chunk, soh);
        int     mask  = _mm_movemask_epi8(cmp);
        if (__builtin_expect(mask != 0, 0)) {
            return p + __builtin_ctz(static_cast<unsigned>(mask));
        }
    }
    return scalar_find_soh(p, end);
#  else
    return scalar_find_soh(begin, end);
#  endif
}
#endif // __x86_64__

// ─── AVX2 implementation ─────────────────────────────────────────────────────

#if defined(__x86_64__)
[[nodiscard, gnu::target("avx2")]] inline const char*
avx2_find_soh(const char* begin, const char* end) noexcept {
#  ifdef __AVX2__
    const __m256i soh = _mm256_set1_epi8('\x01');
    const char*   p   = begin;
    const char*   fast_end = end - 31;
    for (; p < fast_end; p += 32) {
        __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
        __m256i cmp   = _mm256_cmpeq_epi8(chunk, soh);
        int     mask  = _mm256_movemask_epi8(cmp);
        if (__builtin_expect(mask != 0, 0)) {
            return p + __builtin_ctz(static_cast<unsigned>(mask));
        }
    }
    // Handle the tail (< 32 remaining bytes) with the SSE4.2 path.
    return sse42_find_soh(p, end);
#  else
    return scalar_find_soh(begin, end);
#  endif
}
#endif // __x86_64__

// ─── Runtime dispatch ────────────────────────────────────────────────────────

// Global function pointer — set once at program startup by init_simd_scanner().
// Type: (const char*, const char*) -> const char*
using FindSohFn = const char* (*)(const char*, const char*) noexcept;

inline FindSohFn g_find_soh = nullptr;

inline void init_simd_scanner() noexcept {
    if (g_find_soh != nullptr) return; // idempotent

#if defined(__x86_64__)
    if (__builtin_cpu_supports("avx2")) {
        g_find_soh = avx2_find_soh;
    } else if (__builtin_cpu_supports("sse4.2")) {
        g_find_soh = sse42_find_soh;
    } else {
        g_find_soh = scalar_find_soh;
    }
#else
    g_find_soh = scalar_find_soh;
#endif
}

// Trigger initialisation before main() via a static constructor.
namespace {
struct SimdScannerInit {
    SimdScannerInit() noexcept { init_simd_scanner(); }
} g_simd_scanner_init;
} // anonymous namespace

} // namespace detail

// ─── Public API ──────────────────────────────────────────────────────────────

// Finds the next SOH (0x01) byte in [begin, end).
// Returns end if not found. Zero-copy: result points into the original buffer.
[[nodiscard]] inline const char*
find_soh(const char* begin, const char* end) noexcept {
    return detail::g_find_soh(begin, end);
}

} // namespace fix
