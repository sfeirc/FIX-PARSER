#pragma once
#include "fix/field.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>

#ifdef __AVX2__
#  include <immintrin.h>
#endif

namespace fix {

// ─── AVX2 fast-path ──────────────────────────────────────────────────────────

#ifdef __AVX2__

// Compute the sum of all bytes in [data, data+len) modulo 256 using AVX2.
// _mm256_sad_epu8 against a zero vector produces four 64-bit horizontal sums
// of 8 bytes each (4 x 64-bit lanes, each lane sums 8 consecutive bytes).
// We accumulate those four 64-bit lane totals and reduce to uint8_t at the end.
[[nodiscard]] inline uint8_t
compute_checksum(const char* data, size_t len) noexcept {
    const auto*    p        = reinterpret_cast<const unsigned char*>(data);
    const auto*    end      = p + len;
    const __m256i  zero     = _mm256_setzero_si256();
    __m256i        acc      = _mm256_setzero_si256();

    // Process 32 bytes per iteration.
    const auto* fast_end = p + (len & ~static_cast<size_t>(31));
    for (; p < fast_end; p += 32) {
        __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
        // _mm256_sad_epu8: for each group of 8 bytes, compute sum of absolute
        // differences against 0 => just the sum of bytes in that 8-byte lane.
        acc = _mm256_add_epi64(acc, _mm256_sad_epu8(chunk, zero));
    }

    // Reduce the four 64-bit lanes to a single sum.
    // Lane layout in acc: [lane0_64, lane1_64, lane2_64, lane3_64]
    __m128i lo    = _mm256_castsi256_si128(acc);          // lanes 0,1
    __m128i hi    = _mm256_extracti128_si256(acc, 1);     // lanes 2,3
    __m128i sum16 = _mm_add_epi64(lo, hi);                // lanes (0+2), (1+3)
    // Horizontally add the two remaining 64-bit values.
    uint64_t total = static_cast<uint64_t>(_mm_cvtsi128_si64(sum16)) +
                     static_cast<uint64_t>(_mm_extract_epi64(sum16, 1));

    // Scalar tail for the remaining < 32 bytes.
    for (; p < end; ++p) {
        total += *p;
    }

    return static_cast<uint8_t>(total & 0xFFu);
}

#else // ─── Scalar fallback ─────────────────────────────────────────────────

[[nodiscard]] inline uint8_t
compute_checksum(const char* data, size_t len) noexcept {
    const auto* p   = reinterpret_cast<const unsigned char*>(data);
    const auto* end = p + len;
    uint32_t    sum = 0;
    for (; p != end; ++p) {
        sum += *p;
    }
    return static_cast<uint8_t>(sum & 0xFFu);
}

#endif // __AVX2__

// ─── Checksum verification ────────────────────────────────────────────────────

// Verify the FIX checksum field.
//
//   msg_start            — pointer to the very first byte of the message (e.g.
//                          the '8' of "8=FIX.4.2\x01").
//   checksum_field_start — pointer to the start of the "10=" field, i.e. one
//                          byte past the SOH that terminates the preceding field.
//   checksum_value       — the string_view of the three-digit value from tag 10,
//                          e.g. "127".
//
// The FIX spec defines the checksum as the sum of all bytes from the start of
// the message up to and including the SOH that precedes the "10=" tag field.
// That byte range is [msg_start, checksum_field_start).
[[nodiscard]] inline bool
verify_checksum(const char*      msg_start,
                const char*      checksum_field_start,
                std::string_view checksum_value) noexcept {
    if (checksum_field_start <= msg_start) return false;
    if (checksum_value.empty())            return false;

    const auto len = static_cast<size_t>(checksum_field_start - msg_start);
    const uint8_t computed = compute_checksum(msg_start, len);
    const uint32_t stated  = parse_uint32(checksum_value);
    if (stated > 255u) return false;
    return computed == static_cast<uint8_t>(stated);
}

} // namespace fix
