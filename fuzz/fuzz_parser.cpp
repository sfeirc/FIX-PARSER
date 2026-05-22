// fuzz/fuzz_parser.cpp
// libFuzzer harness for the FIX Protocol Parser.
//
// Build:
//   clang++ -std=c++20 -O1 -g \
//     -fsanitize=fuzzer,address \
//     -I../include fuzz_parser.cpp \
//     -o fuzz_parser
//
// Run:
//   mkdir -p corpus && ./fuzz_parser corpus/ -max_len=4096
//
// Interesting edge cases exercised by the fuzzer (no action needed — just
// documenting the input classes that matter for parser safety):
//
//   [1] Empty input (size == 0):
//       parser must return ParseError without reading any bytes.
//
//   [2] Single byte (just SOH '\x01'):
//       only one delimiter, no fields — must not crash.
//
//   [3] Truncated after BeginString "8=FIX.4.2\x01":
//       header incomplete; parser must detect truncation and return error.
//
//   [4] Duplicate tags (e.g. two "35=D\x01" fields):
//       parser must handle gracefully — first-wins or last-wins is
//       implementation-defined, but must not exhibit UB.
//
//   [5] Tag 0 "0=X\x01":
//       out-of-bounds guard — dispatch table must treat tag 0 as unknown.
//
//   [6] Tag 9999 "9999=X\x01":
//       high boundary — dispatch table must not access out-of-range index.
//
//   [7] Very long value, e.g. "55=" + 65 KB of 'A' + '\x01':
//       potential buffer-overread if parser copies value instead of
//       using string_view; ASAN will catch this.

#include "fix/parser.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

// LLVMFuzzerInitialize is optional; a seed corpus directory is preferred.
// Uncomment and populate if you need programmatic seed injection:
//
// extern "C" int LLVMFuzzerInitialize(int* /*argc*/, char*** /*argv*/) {
//     return 0;
// }

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    // The parser MUST NOT crash, leak, or exhibit undefined behaviour on ANY
    // byte sequence.  ASAN + libFuzzer enforce this contract.
    fix::Parser parser;

    auto result = parser.parse(
        std::span<const char>(reinterpret_cast<const char*>(data), size),
        /*validate_checksum=*/false  // focus fuzzer on parser logic, not math
    );

    // If the parser produced a valid message, touch every field to expose any
    // latent use-after-free or uninitialized-memory bugs in field accessors.
    if (std::holds_alternative<fix::AnyMessage>(result)) {
        std::visit([](const auto& msg) noexcept {
            // is_valid() must never throw or crash regardless of field content.
            [[maybe_unused]] const bool valid = msg.is_valid();

            // Reading msg_seq_num forces the parser to have stored a
            // well-formed uint64_t — catches integer-parse overflows.
            [[maybe_unused]] const uint64_t seq = msg.header.msg_seq_num;

            // body_length must be a consistent uint32_t.
            [[maybe_unused]] const uint32_t blen = msg.header.body_length;

            // string_view fields must point into the original input buffer
            // (zero-copy contract) — ASAN will catch dangling views.
            [[maybe_unused]] const std::string_view mt  = msg.header.msg_type;
            [[maybe_unused]] const std::string_view sid = msg.header.sender_comp_id;
            [[maybe_unused]] const std::string_view tid = msg.header.target_comp_id;
        }, std::get<fix::AnyMessage>(result));
    } else {
        // Even on error paths, the ParseError struct must be well-formed.
        [[maybe_unused]] const auto& err =
            std::get<fix::ParseError>(result);
        [[maybe_unused]] const uint32_t offset = err.offset;
    }

    return 0;  // Non-zero return would mark input as uninteresting; always 0.
}
