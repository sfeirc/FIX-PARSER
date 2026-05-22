#pragma once
#include <cstdint>
#include <string_view>

namespace fix {

// Zero-copy view of a tag=value pair pointing into the original network buffer.
struct FieldView {
    uint32_t         tag{};
    std::string_view value;
};

// Fast decimal parse — FIX tags are 1-4 digits, values up to 10 digits.
// No UB on empty input; returns 0.
[[nodiscard]] inline constexpr uint32_t parse_uint32(std::string_view s) noexcept {
    uint32_t n = 0;
    for (char c : s) {
        if (__builtin_expect(static_cast<unsigned>(c - '0') > 9u, 0)) break;
        n = n * 10u + static_cast<uint32_t>(c - '0');
    }
    return n;
}

// Fast decimal parse for values up to 20 digits (e.g. seq nums, timestamps).
// No UB on empty input; returns 0.
[[nodiscard]] inline constexpr uint64_t parse_uint64(std::string_view s) noexcept {
    uint64_t n = 0;
    for (char c : s) {
        if (__builtin_expect(static_cast<unsigned>(c - '0') > 9u, 0)) break;
        n = n * 10u + static_cast<uint64_t>(c - '0');
    }
    return n;
}

} // namespace fix
