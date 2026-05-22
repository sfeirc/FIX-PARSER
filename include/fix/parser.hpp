#pragma once

// parser.hpp — Zero-copy, zero-heap FIX Protocol parser.
//
// Design goals:
//   - Zero heap allocations: all state is on the stack (ParseContext).
//   - O(1) tag dispatch via kDispatchTable array lookup — no switch-case.
//   - Tight inner loop: only find_soh() + table dispatch per field.
//   - Tag digit parsing manually unrolled for 1-4 digit tags.
//
// Compiler support: clang-17, gcc-12 — C++20, -O3 -march=native

#include "fix/dispatch_table.hpp"
#include "fix/simd_scanner.hpp"
#include "fix/simd_checksum.hpp"
#include "fix/message.hpp"
#include <span>
#include <variant>
#include <cstdint>
#include <cstddef>

namespace fix {

// ---------------------------------------------------------------------------
// Error types
// ---------------------------------------------------------------------------

enum class ParseErrorCode : uint8_t {
    kTruncated,
    kBadChecksum,
    kUnknownMsgType,
    kMissingRequiredField,
    kMalformedTag,
};

struct ParseError {
    ParseErrorCode code;
    uint32_t       offset{};  // byte offset where error was detected
};

// Tagged union: success → AnyMessage, failure → ParseError.
// std::variant has no heap allocation.
using ParseResult = std::variant<AnyMessage, ParseError>;

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------

class Parser {
public:
    // Parse ONE complete FIX message from a raw byte buffer.
    //
    // raw              — span into the I/O buffer (zero-copy; caller owns lifetime).
    // validate_checksum — set false for max-throughput benchmarking.
    //
    // Returns AnyMessage on success, ParseError otherwise.
    // No heap allocation; ParseContext lives on the stack.
    [[nodiscard]] ParseResult parse(std::span<const char> raw,
                                    bool validate_checksum = true) noexcept {
        const char* begin = raw.data();
        const char* end   = begin + raw.size();

        if (raw.size() < 12u) [[unlikely]] {
            // Minimum viable FIX message is "8=FIX.4.2\x01..." — reject early.
            return ParseError{ParseErrorCode::kTruncated, 0u};
        }

        ParseContext ctx{};
        const char*  consumed = parse_fields(begin, end, ctx);

        if (consumed == nullptr) [[unlikely]] {
            return ParseError{ParseErrorCode::kMalformedTag, 0u};
        }

        if (validate_checksum) {
            // Tag 10 (checksum) is always the last field.
            // verify_checksum computes over bytes [begin, checksum_field_start).
            // The checksum value was already populated by the dispatch table (tag 10).
            // We need to verify against the raw value string stored in trailer.
            // Use the raw string_view of the last tag=value for the expected string.
            // verify_checksum(msg_start, body_end, expected_sv)
            // Find "10=" scanning backwards from consumed.
            // Walk back to find start of the checksum field (tag 10 = SOH before "10=")
            // consumed points one past the SOH that terminates tag 10.
            // Structure: ... <SOH> 1 0 = X X X <SOH>
            // consumed - 1 == the terminating SOH of tag 10
            const char* cs_soh = consumed - 1;   // SOH terminating tag 10
            // Find the SOH before "10="
            const char* cs_val_start = nullptr;
            for (const char* q = cs_soh - 1; q >= begin; --q) {
                if (*q == '=') {
                    cs_val_start = q + 1;
                    break;
                }
            }
            if (cs_val_start == nullptr) [[unlikely]] {
                return ParseError{ParseErrorCode::kBadChecksum,
                                  static_cast<uint32_t>(consumed - begin)};
            }
            const std::string_view expected_sv{cs_val_start,
                static_cast<std::size_t>(cs_soh - cs_val_start)};

            if (!fix::verify_checksum(begin, cs_val_start - 3 /* before "10=" */,
                                      expected_sv)) [[unlikely]] {
                return ParseError{ParseErrorCode::kBadChecksum,
                                  static_cast<uint32_t>(cs_val_start - begin)};
            }
        }

        if (ctx.msg_type_char == '\0') [[unlikely]] {
            return ParseError{ParseErrorCode::kMissingRequiredField, 0u};
        }

        return ctx.materialize();
    }

    // Streaming variant: parse fields into an externally provided ParseContext.
    // Returns number of bytes consumed; returns 0 if the message is incomplete.
    [[nodiscard]] size_t parse_streaming(const char* begin, const char* end,
                                          ParseContext& ctx) noexcept {
        const char* consumed = parse_fields(begin, end, ctx);
        if (consumed == nullptr || consumed == begin) {
            return 0u;
        }
        return static_cast<size_t>(consumed - begin);
    }

private:
    // -----------------------------------------------------------------------
    // parse_fields — inner loop
    //
    // Iterates over every "TAG=VALUE<SOH>" triplet in [begin, end).
    // Returns pointer one-past the last consumed byte, or nullptr on error.
    //
    // Hot path budget per field:
    //   1. Manually-unrolled tag digit parse (no call overhead).
    //   2. Single find_soh() call (SIMD-accelerated).
    //   3. One array load + indirect call through kDispatchTable.
    // -----------------------------------------------------------------------
    [[nodiscard]] static const char* parse_fields(const char* begin,
                                                   const char* end,
                                                   ParseContext& ctx) noexcept {
        const char* p = begin;

        while (p < end) {
            // ------------------------------------------------------------------
            // Step 1: parse tag digits (manually unrolled, 1-4 digits assumed).
            //
            // FIX tags are 1-5 decimal digits; all known tags ≤ 9999 fit in 4.
            // We parse up to 4 digits without a digit-loop to avoid branch
            // misprediction overhead in the hot path.
            // ------------------------------------------------------------------
            if (p >= end) [[unlikely]] break;

            const unsigned char d0 = static_cast<unsigned char>(*p);
            if (d0 < '1' || d0 > '9') [[unlikely]] {
                // Empty or non-digit: malformed or end-of-message padding.
                break;
            }
            uint32_t tag = static_cast<uint32_t>(d0 - '0');
            ++p;

            // Digit 2
            if (p < end) {
                const unsigned char d1 = static_cast<unsigned char>(*p);
                if (d1 >= '0' && d1 <= '9') {
                    tag = tag * 10u + static_cast<uint32_t>(d1 - '0');
                    ++p;
                    // Digit 3
                    if (p < end) {
                        const unsigned char d2 = static_cast<unsigned char>(*p);
                        if (d2 >= '0' && d2 <= '9') {
                            tag = tag * 10u + static_cast<uint32_t>(d2 - '0');
                            ++p;
                            // Digit 4
                            if (p < end) {
                                const unsigned char d3 = static_cast<unsigned char>(*p);
                                if (d3 >= '0' && d3 <= '9') {
                                    tag = tag * 10u + static_cast<uint32_t>(d3 - '0');
                                    ++p;
                                }
                            }
                        }
                    }
                }
            }

            // Expect '=' separator.
            if (p >= end || *p != '=') [[unlikely]] {
                return nullptr;  // malformed
            }
            ++p;  // skip '='

            // ------------------------------------------------------------------
            // Step 2: find value end (SOH = 0x01).
            // find_soh is SIMD-accelerated; returns pointer to SOH or end.
            // ------------------------------------------------------------------
            const char* soh = fix::find_soh(p, end);
            if (soh == end) [[unlikely]] {
                // No SOH found → message truncated.
                return nullptr;
            }

            const std::string_view value{p, static_cast<std::size_t>(soh - p)};

            // ------------------------------------------------------------------
            // Step 3: dispatch via O(1) table lookup.
            // ------------------------------------------------------------------
            if (tag < kDispatchTableSize) [[likely]] {
                const TagHandler handler = kDispatchTable[tag];
                if (handler != nullptr) [[likely]] {
                    handler(value, ctx);
                }
            }

            p = soh + 1;  // advance past SOH
        }

        return p;
    }
};

} // namespace fix
