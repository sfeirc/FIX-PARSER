#pragma once

// spsc_ring.hpp — Lock-free Single-Producer Single-Consumer ring buffer.
//
// Design goals:
//   - Power-of-2 capacity enforced via concept (compile-time).
//   - False sharing eliminated: write_pos_ and read_pos_ on separate cache lines.
//   - Each Slot is cache-line aligned to avoid internal false sharing between slots.
//   - Zero heap allocation: all storage is inline in the object.
//   - Correct memory ordering on x86-64 and ARM (acquire/release pairs).
//
// Compiler support: clang-17, gcc-12 — C++20, -O3 -march=native

#include <atomic>
#include <array>
#include <cstdint>
#include <cstring>

namespace fix {

// ---------------------------------------------------------------------------
// SPSCRing<SlotDataSize, NumSlots>
//
// SlotDataSize — bytes reserved per slot (default 4096; fits one FIX message).
// NumSlots     — number of slots; must be a power of two >= 2.
// ---------------------------------------------------------------------------

template<uint32_t SlotDataSize = 4096u, uint32_t NumSlots = 256u>
requires (NumSlots >= 2u && (NumSlots & (NumSlots - 1u)) == 0u)
class SPSCRing {
public:
    // ------------------------------------------------------------------
    // Slot — holds one raw FIX message.
    //
    // alignas(64) ensures no two slots share a cache line's worth of
    // metadata, and the data[] array starts at a cache-line boundary.
    // ------------------------------------------------------------------
    struct alignas(64) Slot {
        std::array<char, SlotDataSize> data{};
        uint32_t size{0};
    };

    // ------------------------------------------------------------------
    // Producer API
    // ------------------------------------------------------------------

    // Claim the next available write slot.
    // Returns nullptr if the ring is full (non-blocking).
    // Caller MUST call commit(size) after filling slot->data.
    [[nodiscard]] Slot* try_claim() noexcept {
        const uint64_t wp = write_pos_.load(std::memory_order_relaxed);
        const uint64_t rp = read_pos_.load(std::memory_order_acquire);

        // Full when we would overwrite an unconsumed slot.
        if (wp - rp >= static_cast<uint64_t>(NumSlots)) [[unlikely]] {
            return nullptr;
        }

        // Return the slot at write_pos_ % NumSlots (bitmask because power-of-2).
        return &slots_[wp & kMask];
    }

    // Publish the claimed slot: sets its size and bumps write_pos_.
    // Must be called exactly once per successful try_claim().
    void commit(uint32_t size) noexcept {
        const uint64_t wp = write_pos_.load(std::memory_order_relaxed);
        slots_[wp & kMask].size = size;
        // Release: all writes to slot->data must be visible before consumer
        // observes the updated write_pos_.
        write_pos_.store(wp + 1u, std::memory_order_release);
    }

    // ------------------------------------------------------------------
    // Consumer API
    // ------------------------------------------------------------------

    // Peek at the next available slot without consuming it.
    // Returns nullptr if the ring is empty (non-blocking).
    // Caller MUST call consume() after processing the slot.
    [[nodiscard]] const Slot* try_peek() const noexcept {
        const uint64_t rp = read_pos_.load(std::memory_order_relaxed);
        const uint64_t wp = write_pos_.load(std::memory_order_acquire);

        if (wp == rp) [[unlikely]] {
            return nullptr;  // empty
        }

        return &slots_[rp & kMask];
    }

    // Release the consumed slot and advance read_pos_.
    // Must be called exactly once per successful try_peek().
    void consume() noexcept {
        const uint64_t rp = read_pos_.load(std::memory_order_relaxed);
        // Release: slot data access must complete before producer can reclaim it.
        read_pos_.store(rp + 1u, std::memory_order_release);
    }

    // ------------------------------------------------------------------
    // Observers
    // ------------------------------------------------------------------

    [[nodiscard]] bool empty() const noexcept {
        const uint64_t rp = read_pos_.load(std::memory_order_relaxed);
        const uint64_t wp = write_pos_.load(std::memory_order_acquire);
        return wp == rp;
    }

    // Approximate: both positions are read independently, so the value
    // may be stale by the time the caller uses it.
    [[nodiscard]] uint64_t size() const noexcept {
        const uint64_t rp = read_pos_.load(std::memory_order_relaxed);
        const uint64_t wp = write_pos_.load(std::memory_order_relaxed);
        return wp - rp;  // unsigned subtraction wraps correctly
    }

private:
    static constexpr uint64_t kMask = static_cast<uint64_t>(NumSlots) - 1u;

    // write_pos_ and read_pos_ on separate cache lines to eliminate false
    // sharing between the producer and consumer threads.
    alignas(64) std::atomic<uint64_t> write_pos_{0};
    // Pad to fill remainder of the first cache line.
    char _pad0[64 - sizeof(std::atomic<uint64_t>)];

    alignas(64) std::atomic<uint64_t> read_pos_{0};
    // Pad to fill remainder of the second cache line.
    char _pad1[64 - sizeof(std::atomic<uint64_t>)];

    // The slot array follows: each Slot is 64-byte aligned so no two
    // slots' metadata words share a cache line.
    std::array<Slot, NumSlots> slots_{};
};

} // namespace fix
