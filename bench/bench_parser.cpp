// bench/bench_parser.cpp
// Google Benchmark suite for FIX Protocol Parser.
//
// Benchmarks:
//   BM_ParseNewOrderSingle  — hot-path throughput, no checksum
//   BM_ParseThroughput      — all 4 message types round-robin
//   BM_ParseLatency         — cold single-call p50/p95/p99 via Google Benchmark stats
//   BM_ParseLatencyHDR      — 10M iterations, HDR-histogram tail latency (Enhancement 4)
//   BM_ChecksumAVX2         — SIMD checksum GB/s
//   BM_ChecksumScalar       — scalar checksum baseline
//   BM_DispatchTableLookup  — O(1) table cost per tag
//   BM_SIMDScanner          — AVX2 SOH scan GB/s
//   BM_BusyWaitLatency      — CPU-pinned parse with per-iteration timing (Enhancement 2)
//
// Run with JSON output:
//   ./fix_bench --benchmark_format=json --benchmark_out=metrics.json

#include <benchmark/benchmark.h>
#include "fix/parser.hpp"
#include "fix/simd_scanner.hpp"
#include "fix/simd_checksum.hpp"
#include "fix/affinity.hpp"
#include "fix/latency_recorder.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

// ---------------------------------------------------------------------------
// Checksum helpers
// ---------------------------------------------------------------------------

/// Compute the FIX checksum (sum of all bytes mod 256) for a raw byte range.
static uint32_t compute_fix_checksum(std::string_view msg) noexcept {
    uint32_t sum = 0;
    for (unsigned char c : msg) {
        sum += c;
    }
    return sum % 256u;
}

/// Append a correctly-computed "10=NNN\x01" trailer to a partial FIX message.
/// The caller supplies everything up to (but not including) the checksum field.
static std::string make_fix_msg(std::string_view without_checksum) {
    const uint32_t cs = compute_fix_checksum(without_checksum);
    char trailer[16];
    std::snprintf(trailer, sizeof(trailer), "10=%03u\x01", cs);
    return std::string(without_checksum) + trailer;
}

// ---------------------------------------------------------------------------
// Static message buffers (built once at process start)
// ---------------------------------------------------------------------------

// Raw bodies without checksum field — checksum computed and appended by
// make_fix_msg() so every parse with validate_checksum=true succeeds.

static const std::string kNewOrderSingle = make_fix_msg(
    "8=FIX.4.2\x01" "9=148\x01" "35=D\x01"
    "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
    "52=20231025-10:30:00\x01"
    "11=ORDER001\x01" "21=1\x01" "55=AAPL\x01"
    "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01" "59=0\x01"
);

static const std::string kExecutionReport = make_fix_msg(
    "8=FIX.4.2\x01" "9=200\x01" "35=8\x01"
    "49=TARGET\x01" "56=SENDER\x01" "34=1\x01"
    "52=20231025-10:30:01\x01"
    "37=EXEC001\x01" "11=ORDER001\x01" "17=EXEC001\x01"
    "150=0\x01" "39=0\x01" "55=AAPL\x01"
    "54=1\x01" "38=100\x01" "32=0\x01" "31=0\x01" "151=100\x01" "14=0\x01" "6=0\x01"
);

static const std::string kLogon = make_fix_msg(
    "8=FIX.4.2\x01" "9=73\x01" "35=A\x01"
    "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
    "52=20231025-10:30:00\x01"
    "98=0\x01" "108=30\x01"
);

static const std::string kHeartbeat = make_fix_msg(
    "8=FIX.4.2\x01" "9=57\x01" "35=0\x01"
    "49=SENDER\x01" "56=TARGET\x01" "34=2\x01"
    "52=20231025-10:30:30\x01"
);

// Array of all messages used in the throughput benchmark.
static const std::array<const std::string*, 4> kAllMessages = {
    &kNewOrderSingle, &kExecutionReport, &kLogon, &kHeartbeat
};

// 1 MB buffer filled with repeated NewOrderSingle bytes for checksum benchmarks.
static std::string make_1mb_buffer() {
    std::string buf;
    buf.reserve(1u << 20u);
    while (buf.size() < (1u << 20u)) {
        buf.append(kNewOrderSingle);
    }
    buf.resize(1u << 20u);
    return buf;
}
static const std::string k1MBBuffer = make_1mb_buffer();

// ---------------------------------------------------------------------------
// 1. BM_ParseNewOrderSingle
//    1 M parses with validate_checksum=false for pure parser throughput.
// ---------------------------------------------------------------------------
static void BM_ParseNewOrderSingle(benchmark::State& state) {
    fix::Parser parser;
    const auto span = std::span<const char>(
        kNewOrderSingle.data(), kNewOrderSingle.size());

    int64_t items = 0;
    for (auto _ : state) {
        auto result = parser.parse(span, /*validate_checksum=*/false);
        benchmark::DoNotOptimize(result);
        ++items;
    }

    state.SetItemsProcessed(items);
    state.SetBytesProcessed(
        static_cast<int64_t>(kNewOrderSingle.size()) * items);
    state.SetLabel("NewOrderSingle");
}
BENCHMARK(BM_ParseNewOrderSingle)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 2. BM_ParseThroughput
//    Round-robins all 4 message types; reports msgs/s and bytes/s.
// ---------------------------------------------------------------------------
static void BM_ParseThroughput(benchmark::State& state) {
    fix::Parser parser;
    int64_t bytes = 0;
    int64_t items = 0;
    std::size_t idx = 0;

    for (auto _ : state) {
        const std::string& msg = *kAllMessages[idx & 3u];
        ++idx;
        const auto span = std::span<const char>(msg.data(), msg.size());
        auto result = parser.parse(span, /*validate_checksum=*/false);
        benchmark::DoNotOptimize(result);
        bytes += static_cast<int64_t>(msg.size());
        ++items;
    }

    state.SetBytesProcessed(bytes);
    state.SetItemsProcessed(items);
    state.SetLabel("all-types round-robin");
}
BENCHMARK(BM_ParseThroughput)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 3. BM_ParseLatency
//    Single-message parse with checksum validation on.
//    Iterations(1) per inner loop so benchmark framework captures per-call
//    distribution; use --benchmark_repetitions=N for percentile stats.
// ---------------------------------------------------------------------------
static void BM_ParseLatency(benchmark::State& state) {
    fix::Parser parser;
    const auto span = std::span<const char>(
        kNewOrderSingle.data(), kNewOrderSingle.size());

    for (auto _ : state) {
        auto result = parser.parse(span, /*validate_checksum=*/true);
        benchmark::DoNotOptimize(result);
    }

    state.SetBytesProcessed(
        static_cast<int64_t>(kNewOrderSingle.size())
        * static_cast<int64_t>(state.iterations()));
    state.SetLabel("validate_checksum=true");
}
// Register with statistics so --benchmark_repetitions gives p50/p95/p99.
BENCHMARK(BM_ParseLatency)
    ->Iterations(1)
    ->Repetitions(100)
    ->ReportAggregatesOnly(false)
    ->ComputeStatistics("p50", [](const std::vector<double>& v) -> double {
        auto s = v;
        std::sort(s.begin(), s.end());
        return s[s.size() / 2];
    })
    ->ComputeStatistics("p95", [](const std::vector<double>& v) -> double {
        auto s = v;
        std::sort(s.begin(), s.end());
        return s[static_cast<std::size_t>(s.size() * 0.95)];
    })
    ->ComputeStatistics("p99", [](const std::vector<double>& v) -> double {
        auto s = v;
        std::sort(s.begin(), s.end());
        return s[static_cast<std::size_t>(s.size() * 0.99)];
    })
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 4a. BM_ChecksumAVX2
//     SIMD accelerated checksum over 1 MB; reports GB/s via SetBytesProcessed.
// ---------------------------------------------------------------------------
static void BM_ChecksumAVX2(benchmark::State& state) {
    const char* data = k1MBBuffer.data();
    const std::size_t len = k1MBBuffer.size();
    uint32_t sink = 0;

    for (auto _ : state) {
        sink ^= fix::compute_checksum(data, len);
        benchmark::DoNotOptimize(sink);
    }

    state.SetBytesProcessed(
        static_cast<int64_t>(len) * static_cast<int64_t>(state.iterations()));
    state.SetLabel("SIMD/AVX2 1MB");
}
BENCHMARK(BM_ChecksumAVX2)
    ->Unit(benchmark::kMicrosecond);

// ---------------------------------------------------------------------------
// 4b. BM_ChecksumScalar
//     Baseline scalar checksum — same data, manual byte loop.
// ---------------------------------------------------------------------------
static void BM_ChecksumScalar(benchmark::State& state) {
    const char* data = k1MBBuffer.data();
    const std::size_t len = k1MBBuffer.size();
    uint32_t sink = 0;

    for (auto _ : state) {
        uint32_t sum = 0;
        for (std::size_t i = 0; i < len; ++i) {
            sum += static_cast<uint8_t>(data[i]);
        }
        sink ^= (sum % 256u);
        benchmark::DoNotOptimize(sink);
    }

    state.SetBytesProcessed(
        static_cast<int64_t>(len) * static_cast<int64_t>(state.iterations()));
    state.SetLabel("Scalar 1MB");
}
BENCHMARK(BM_ChecksumScalar)
    ->Unit(benchmark::kMicrosecond);

// ---------------------------------------------------------------------------
// 5. BM_DispatchTableLookup
//    Index kDispatchTable[tag] for the 7 hot FIX tags; shows O(1) table cost.
// ---------------------------------------------------------------------------
static void BM_DispatchTableLookup(benchmark::State& state) {
    // Tags exercised: BeginString, MsgType, ClOrdID, Symbol, Side, OrderQty,
    // Price — the seven most-accessed in a NewOrderSingle.
    static constexpr std::array<uint32_t, 7> kHotTags = {8, 35, 11, 55, 54, 38, 44};

    std::uintptr_t sink = 0;
    std::size_t idx = 0;

    for (auto _ : state) {
        const uint32_t tag = kHotTags[idx % kHotTags.size()];
        ++idx;
        const auto handler = fix::kDispatchTable[tag];
        sink ^= reinterpret_cast<std::uintptr_t>(handler);
        benchmark::DoNotOptimize(sink);
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()));
    state.SetLabel("7 hot tags O(1)");
}
BENCHMARK(BM_DispatchTableLookup)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 6. BM_SIMDScanner
//    Scan for SOH (0x01) in a 1 KB FIX message using the SIMD scanner.
//    Reports bytes/s.
// ---------------------------------------------------------------------------
static void BM_SIMDScanner(benchmark::State& state) {
    // Build a 1 KB buffer padded with printable data; contains embedded SOH
    // bytes at realistic FIX field boundaries.
    static const std::string k1KB = []() {
        std::string buf;
        buf.reserve(1024);
        const std::string_view chunk =
            "8=FIX.4.2\x01" "9=148\x01" "35=D\x01" "49=SENDER\x01";
        while (buf.size() < 1024u) {
            buf.append(chunk);
        }
        buf.resize(1024u);
        return buf;
    }();

    const char* data = k1KB.data();
    const std::size_t len = k1KB.size();
    int64_t bytes = 0;

    for (auto _ : state) {
        const char* pos = fix::find_soh(data, data + len);
        benchmark::DoNotOptimize(pos);
        bytes += static_cast<int64_t>(len);
    }

    state.SetBytesProcessed(bytes);
    state.SetLabel("SIMD SOH scan 1KB");
}
BENCHMARK(BM_SIMDScanner)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 7. BM_BusyWaitLatency — Enhancement 2: CPU-pinned parse with per-iteration
//    timing.  Pins to core 1 (leave core 0 for the OS), then measures the
//    per-call latency distribution for 1M iterations.  Percentiles are
//    reported via state.counters so they appear in metrics.json.
//
//    We record timings manually rather than relying on Google Benchmark's
//    aggregate to get p99.9 and max which are not available from
//    ComputeStatistics alone.
// ---------------------------------------------------------------------------
static void BM_BusyWaitLatency(benchmark::State& state) {
    fix::pin_thread_to_core(1); // leave core 0 for OS jitter

    fix::Parser parser;
    const auto span = std::span<const char>(
        kNewOrderSingle.data(), kNewOrderSingle.size());

    fix::LatencyRecorder rec(1'000'000);

    for (auto _ : state) {
        const auto t0 = std::chrono::high_resolution_clock::now();
        auto result   = parser.parse(span, /*validate_checksum=*/false);
        const auto t1 = std::chrono::high_resolution_clock::now();
        benchmark::DoNotOptimize(result);
        rec.record(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    }

    rec.finalize();

    state.counters["p50_ns"]  = static_cast<double>(rec.p50());
    state.counters["p95_ns"]  = static_cast<double>(rec.p95());
    state.counters["p99_ns"]  = static_cast<double>(rec.p99());
    state.counters["p999_ns"] = static_cast<double>(rec.p999());
    state.counters["max_ns"]  = static_cast<double>(rec.max());
    state.counters["mean_ns"] = rec.mean();
    state.SetLabel("pinned-core-1/no-checksum");
}
BENCHMARK(BM_BusyWaitLatency)
    ->Iterations(1'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// 8. BM_ParseLatencyHDR — Enhancement 4: 10M-iteration tail latency with
//    HDR histogram (or sorted-vector fallback).
//    Results populate metrics.json under the BM_ParseLatencyHDR counters.
// ---------------------------------------------------------------------------
static void BM_ParseLatencyHDR(benchmark::State& state) {
    fix::Parser parser;
    const auto span = std::span<const char>(
        kNewOrderSingle.data(), kNewOrderSingle.size());

    fix::LatencyRecorder rec(10'000'000);

    for (auto _ : state) {
        const auto t0 = std::chrono::high_resolution_clock::now();
        auto result   = parser.parse(span, /*validate_checksum=*/true);
        const auto t1 = std::chrono::high_resolution_clock::now();
        benchmark::DoNotOptimize(result);
        rec.record(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    }

    rec.finalize();

    state.counters["p50_ns"]    = static_cast<double>(rec.p50());
    state.counters["p95_ns"]    = static_cast<double>(rec.p95());
    state.counters["p99_ns"]    = static_cast<double>(rec.p99());
    state.counters["p999_ns"]   = static_cast<double>(rec.p999());
    state.counters["p9999_ns"]  = static_cast<double>(rec.p9999());
    state.counters["max_ns"]    = static_cast<double>(rec.max());
    state.counters["mean_ns"]   = rec.mean();
    state.counters["stddev_ns"] = rec.stddev();
    state.SetBytesProcessed(
        static_cast<int64_t>(kNewOrderSingle.size())
        * static_cast<int64_t>(state.iterations()));
    state.SetLabel("validate_checksum=true/10M-iters");
}
BENCHMARK(BM_ParseLatencyHDR)
    ->Iterations(10'000'000)
    ->Unit(benchmark::kNanosecond);

// ---------------------------------------------------------------------------
// Entry point — links against benchmark_main so --benchmark_format=json etc.
// are available from the command line without extra wiring.
// ---------------------------------------------------------------------------
BENCHMARK_MAIN();
