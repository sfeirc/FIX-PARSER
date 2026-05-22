#pragma once
#include <atomic>
#include <cstdint>

namespace fix {

class SequenceManager {
public:
    void reset(uint64_t next_in = 1, uint64_t next_out = 1) noexcept {
        next_inbound_.store(next_in,  std::memory_order_relaxed);
        next_outbound_.store(next_out, std::memory_order_relaxed);
    }

    [[nodiscard]] bool validate_inbound(uint64_t  seq_num,
                                        uint64_t* gap_begin = nullptr,
                                        uint64_t* gap_end   = nullptr) noexcept {
        uint64_t expected = next_inbound_.load(std::memory_order_acquire);

        // Loop condition exits when seq_num != expected (CAS reloads expected on failure).
        // This eliminates the goto that was used to handle the rare CAS-retry case.
        while (seq_num == expected) {
            if (next_inbound_.compare_exchange_weak(
                    expected, expected + 1u,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                return true;
            }
            // CAS failed: expected refreshed by CAS. Re-evaluate loop condition.
        }

        if (seq_num < expected) {
            if (gap_begin) *gap_begin = seq_num;
            if (gap_end)   *gap_end   = seq_num;
        } else {
            if (gap_begin) *gap_begin = expected;
            if (gap_end)   *gap_end   = seq_num;
        }
        return false;
    }

    [[nodiscard]] uint64_t get_next_outbound() noexcept {
        return next_outbound_.fetch_add(1u, std::memory_order_relaxed);
    }

    [[nodiscard]] uint64_t next_inbound()  const noexcept {
        return next_inbound_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] uint64_t next_outbound() const noexcept {
        return next_outbound_.load(std::memory_order_relaxed);
    }

private:
    alignas(64) std::atomic<uint64_t> next_inbound_{1};
    alignas(64) std::atomic<uint64_t> next_outbound_{1};
};

} // namespace fix
