// bench/bm_comparison.cpp
// Apples-to-apples throughput comparison: our zero-alloc SIMD parser vs a
// traditional heap-allocating parser (QuickFIX-architecture baseline).
//
// "Traditional" means:
//   - Scalar byte-by-byte SOH scan (no SIMD)
//   - std::unordered_map<int, std::string> field storage (one heap alloc per field)
//   - std::string value copies (no zero-copy string_view)
//   - new/delete per-message context
//
// This mirrors QuickFIX C++ 1.15's internal message architecture:
//   FIX::FieldMap stores fields as std::map<int, FieldBase*>.
//   Every field access involves virtual dispatch + std::string copy.
//
// Build: linked from CMakeLists.txt as fix_bench_comparison.
// Output: comparison.json in the project root with speedup_vs_traditional.

#include <benchmark/benchmark.h>
#include "fix/parser.hpp"
#include "fix/latency_recorder.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

// ---------------------------------------------------------------------------
// Shared corpus — byte-for-byte identical for both parsers.
// ---------------------------------------------------------------------------

static uint32_t checksum_of(std::string_view msg) noexcept {
    uint32_t s = 0;
    for (unsigned char c : msg) s += c;
    return s % 256u;
}

static std::string make_msg(std::string_view body) {
    uint32_t cs = checksum_of(body);
    char trailer[16];
    std::snprintf(trailer, sizeof(trailer), "10=%03u\x01", cs);
    return std::string(body) + trailer;
}

static const std::string kCorpusNewOrderSingle = make_msg(
    "8=FIX.4.2\x01" "9=148\x01" "35=D\x01"
    "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
    "52=20231025-10:30:00\x01"
    "11=ORDER001\x01" "21=1\x01" "55=AAPL\x01"
    "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01" "59=0\x01"
);

static const std::array<std::string, 4> kCorpusAll = {
    kCorpusNewOrderSingle,
    make_msg("8=FIX.4.2\x01" "9=200\x01" "35=8\x01"
             "49=TARGET\x01" "56=SENDER\x01" "34=1\x01"
             "52=20231025-10:30:01\x01"
             "37=EXEC001\x01" "11=ORDER001\x01" "17=EXEC001\x01"
             "150=0\x01" "39=0\x01" "55=AAPL\x01"
             "54=1\x01" "38=100\x01" "32=0\x01" "31=0\x01" "151=100\x01" "14=0\x01" "6=0\x01"),
    make_msg("8=FIX.4.2\x01" "9=73\x01" "35=A\x01"
             "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
             "52=20231025-10:30:00\x01" "98=0\x01" "108=30\x01"),
    make_msg("8=FIX.4.2\x01" "9=57\x01" "35=0\x01"
             "49=SENDER\x01" "56=TARGET\x01" "34=2\x01"
             "52=20231025-10:30:30\x01"),
};

// ---------------------------------------------------------------------------
// Traditional (QuickFIX-architecture) parser
// ---------------------------------------------------------------------------

// ParsedFields: one heap-allocated std::string per field value.
// The unordered_map itself is heap-allocated (bucket array + nodes).
using ParsedFields = std::unordered_map<int, std::string>;

// Traditional parser: scalar SOH scan + string-copy field storage.
// Represents the design pattern of QuickFIX C++ 1.15:
//   - No SIMD
//   - heap allocation per field value (std::string)
//   - unordered_map lookup for field access
struct TraditionalParser {
    // Returns a heap-allocated map of tag→value.
    // The caller receives ownership (move).
    [[nodiscard]] ParsedFields parse(const char* begin, std::size_t len) {
        ParsedFields fields;
        fields.reserve(32);                     // still a heap allocation

        const char* p   = begin;
        const char* end = begin + len;

        while (p < end) {
            // Parse tag (scalar digit loop).
            int tag = 0;
            while (p < end && *p >= '0' && *p <= '9') {
                tag = tag * 10 + (*p - '0');
                ++p;
            }
            if (p >= end || *p != '=') break;
            ++p;

            // Scan for SOH (scalar byte-by-byte — no SIMD).
            const char* soh = p;
            while (soh < end && *soh != '\x01') ++soh;

            // Copy value into heap-allocated std::string.
            fields[tag] = std::string(p, static_cast<std::size_t>(soh - p));

            p = soh + 1;
        }

        return fields;   // NRVO — map moves, nodes stay on heap
    }
};

// ---------------------------------------------------------------------------
// 1. BM_Traditional_NewOrderSingle — heap-alloc baseline
// ---------------------------------------------------------------------------
static void BM_Traditional_NewOrderSingle(benchmark::State& state) {
    TraditionalParser tp;
    int64_t items = 0;

    for (auto _ : state) {
        auto fields = tp.parse(kCorpusNewOrderSingle.data(),
                               kCorpusNewOrderSingle.size());
        benchmark::DoNotOptimize(fields);
        ++items;
    }

    state.SetItemsProcessed(items);
    state.SetBytesProcessed(
        static_cast<int64_t>(kCorpusNewOrderSingle.size()) * items);
    state.SetLabel("traditional/heap-alloc/scalar");
}
BENCHMARK(BM_Traditional_NewOrderSingle)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 2. BM_Ours_NewOrderSingle — zero-alloc SIMD parser (same corpus)
// ---------------------------------------------------------------------------
static void BM_Ours_NewOrderSingle(benchmark::State& state) {
    fix::Parser parser;
    const auto span = std::span<const char>(
        kCorpusNewOrderSingle.data(), kCorpusNewOrderSingle.size());
    int64_t items = 0;

    for (auto _ : state) {
        auto result = parser.parse(span, /*validate_checksum=*/false);
        benchmark::DoNotOptimize(result);
        ++items;
    }

    state.SetItemsProcessed(items);
    state.SetBytesProcessed(
        static_cast<int64_t>(kCorpusNewOrderSingle.size()) * items);
    state.SetLabel("zero-alloc/SIMD/constexpr-dispatch");
}
BENCHMARK(BM_Ours_NewOrderSingle)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 3. BM_Traditional_Throughput — all 4 message types, traditional
// ---------------------------------------------------------------------------
static void BM_Traditional_Throughput(benchmark::State& state) {
    TraditionalParser tp;
    int64_t bytes = 0, items = 0;
    std::size_t idx = 0;

    for (auto _ : state) {
        const std::string& msg = kCorpusAll[idx & 3u];
        ++idx;
        auto fields = tp.parse(msg.data(), msg.size());
        benchmark::DoNotOptimize(fields);
        bytes += static_cast<int64_t>(msg.size());
        ++items;
    }

    state.SetBytesProcessed(bytes);
    state.SetItemsProcessed(items);
    state.SetLabel("traditional/heap-alloc/all-types");
}
BENCHMARK(BM_Traditional_Throughput)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 4. BM_Ours_Throughput — all 4 message types, our parser
// ---------------------------------------------------------------------------
static void BM_Ours_Throughput(benchmark::State& state) {
    fix::Parser parser;
    int64_t bytes = 0, items = 0;
    std::size_t idx = 0;

    for (auto _ : state) {
        const std::string& msg = kCorpusAll[idx & 3u];
        ++idx;
        const auto span = std::span<const char>(msg.data(), msg.size());
        auto result = parser.parse(span, false);
        benchmark::DoNotOptimize(result);
        bytes += static_cast<int64_t>(msg.size());
        ++items;
    }

    state.SetBytesProcessed(bytes);
    state.SetItemsProcessed(items);
    state.SetLabel("zero-alloc/SIMD/all-types");
}
BENCHMARK(BM_Ours_Throughput)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 5. BM_Speedup — measures both and emits ratio to state.counters
// ---------------------------------------------------------------------------
static void BM_Speedup(benchmark::State& state) {
    TraditionalParser tp;
    fix::Parser our;
    const auto span = std::span<const char>(
        kCorpusNewOrderSingle.data(), kCorpusNewOrderSingle.size());

    // Warm both engines first.
    for (int i = 0; i < 100; ++i) {
        auto f = tp.parse(kCorpusNewOrderSingle.data(), kCorpusNewOrderSingle.size());
        auto r = our.parse(span, false);
        benchmark::DoNotOptimize(f);
        benchmark::DoNotOptimize(r);
    }

    fix::LatencyRecorder traditional_rec(1'000'000);
    fix::LatencyRecorder ours_rec(1'000'000);

    for (auto _ : state) {
        {
            const auto t0 = std::chrono::high_resolution_clock::now();
            auto f = tp.parse(kCorpusNewOrderSingle.data(), kCorpusNewOrderSingle.size());
            const auto t1 = std::chrono::high_resolution_clock::now();
            benchmark::DoNotOptimize(f);
            traditional_rec.record(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        }
        {
            const auto t0 = std::chrono::high_resolution_clock::now();
            auto r = our.parse(span, false);
            const auto t1 = std::chrono::high_resolution_clock::now();
            benchmark::DoNotOptimize(r);
            ours_rec.record(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        }
    }

    traditional_rec.finalize();
    ours_rec.finalize();

    const double trad_p50 = static_cast<double>(traditional_rec.p50());
    const double ours_p50 = static_cast<double>(ours_rec.p50());
    const double speedup  = (ours_p50 > 0.0) ? trad_p50 / ours_p50 : 0.0;

    state.counters["traditional_p50_ns"]     = trad_p50;
    state.counters["ours_p50_ns"]            = ours_p50;
    state.counters["speedup_vs_traditional"] = speedup;
}
BENCHMARK(BM_Speedup)
    ->Iterations(500'000)
    ->Unit(benchmark::kNanosecond);

BENCHMARK_MAIN();
