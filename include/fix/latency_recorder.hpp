#pragma once
// latency_recorder.hpp — HDR-histogram-backed latency tracker.
//
// Design: Uses HdrHistogram_c (O(1) record, bounded memory) when available.
// When FIX_HAS_HDR_HISTOGRAM is not defined, falls back to a sorted-vector
// implementation suitable for benchmark-scale sample counts.
//
// Usage:
//   fix::LatencyRecorder rec;
//   for (auto t0 = clock(); ...; ) { rec.record(clock() - t0); }
//   rec.finalize();   // must be called before reading percentiles
//   printf("p99 = %ldns\n", rec.p99());

#include <cstdint>
#include <cstddef>

#ifdef FIX_HAS_HDR_HISTOGRAM
#include "hdr/hdr_histogram.h"
#endif

#ifndef FIX_HAS_HDR_HISTOGRAM
#include <vector>
#include <algorithm>
#include <cmath>
#endif

namespace fix {

#ifdef FIX_HAS_HDR_HISTOGRAM

// ---------------------------------------------------------------------------
// HDR Histogram implementation (O(1) per record, O(1) space).
// ---------------------------------------------------------------------------
class LatencyRecorder {
public:
    // Track values from 1 ns to 10 s, 3 significant digits.
    // The reserve arg is accepted for API compatibility with the fallback
    // implementation and is ignored (HDR histogram is bounded by bucket count).
    explicit LatencyRecorder(std::size_t /*reserve*/ = 0) {
        hdr_init(1, 10'000'000'000LL, 3, &hist_);
    }
    ~LatencyRecorder() { if (hist_) hdr_close(hist_); }

    LatencyRecorder(const LatencyRecorder&)            = delete;
    LatencyRecorder& operator=(const LatencyRecorder&) = delete;

    void record(int64_t ns) noexcept { hdr_record_value(hist_, ns); }
    void finalize() noexcept {}  // HDR is always ready

    int64_t p50()  const noexcept { return hdr_value_at_percentile(hist_, 50.0); }
    int64_t p95()  const noexcept { return hdr_value_at_percentile(hist_, 95.0); }
    int64_t p99()  const noexcept { return hdr_value_at_percentile(hist_, 99.0); }
    int64_t p999() const noexcept { return hdr_value_at_percentile(hist_, 99.9); }
    int64_t p9999()const noexcept { return hdr_value_at_percentile(hist_, 99.99); }
    int64_t max()  const noexcept { return hdr_max(hist_); }
    double  mean() const noexcept { return hdr_mean(hist_); }
    double  stddev()const noexcept{ return hdr_stddev(hist_); }
    int64_t count()const noexcept { return hist_ ? hist_->total_count : 0; }

private:
    hdr_histogram* hist_{nullptr};
};

#else // --------------------------------------------------------------------
// Vector fallback — pre-sorts on finalize(), accurate for ≤10M samples.
// ---------------------------------------------------------------------------

class LatencyRecorder {
public:
    explicit LatencyRecorder(std::size_t reserve = 10'000'000) {
        samples_.reserve(reserve);
    }

    void record(int64_t ns) {
        samples_.push_back(ns);
        sum_ += static_cast<double>(ns);
        if (ns > max_) max_ = ns;
    }

    // Must be called once before reading percentiles.
    void finalize() {
        if (!sorted_) {
            std::sort(samples_.begin(), samples_.end());
            sorted_ = true;
        }
    }

    int64_t p50()  const noexcept { return percentile(50.0); }
    int64_t p95()  const noexcept { return percentile(95.0); }
    int64_t p99()  const noexcept { return percentile(99.0); }
    int64_t p999() const noexcept { return percentile(99.9); }
    int64_t p9999()const noexcept { return percentile(99.99); }
    int64_t max()  const noexcept { return max_; }
    double  mean() const noexcept {
        return samples_.empty() ? 0.0 : sum_ / static_cast<double>(samples_.size());
    }
    double stddev() const noexcept {
        if (samples_.size() < 2u) return 0.0;
        const double m = mean();
        double var = 0.0;
        for (int64_t s : samples_) {
            const double d = static_cast<double>(s) - m;
            var += d * d;
        }
        return std::sqrt(var / static_cast<double>(samples_.size()));
    }
    int64_t count() const noexcept {
        return static_cast<int64_t>(samples_.size());
    }

private:
    int64_t percentile(double pct) const noexcept {
        if (samples_.empty()) return 0;
        const std::size_t idx = static_cast<std::size_t>(
            pct / 100.0 * static_cast<double>(samples_.size()));
        return samples_[std::min(idx, samples_.size() - 1u)];
    }

    std::vector<int64_t> samples_;
    double  sum_{0.0};
    int64_t max_{0};
    bool    sorted_{false};
};

#endif // FIX_HAS_HDR_HISTOGRAM

} // namespace fix
