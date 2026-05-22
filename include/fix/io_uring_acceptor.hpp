#pragma once
#include <atomic>
#include <cstdint>
#include "fix/spsc_ring.hpp"

namespace fix {

#ifdef FIX_HAS_URING

// io_uring-based TCP acceptor.
//
// Design goals:
//   - Zero heap allocations after init().
//   - Fixed, pre-registered buffers (IORING_OP_READ_FIXED) for zero-copy reads.
//   - SQPOLL mode (IORING_SETUP_SQPOLL) keeps the kernel submission thread
//     spinning so the application never needs to call io_uring_enter().
//   - Complete FIX messages are pushed to an SPSCRing for the parser thread.
//
// Thread model:
//   run() blocks the calling thread in the io_uring completion loop.
//   stop() may be called from any other thread.
struct IOUringAcceptor {
    // ------------------------------------------------------------------ //
    //  Constants                                                           //
    // ------------------------------------------------------------------ //
    static constexpr int kNumBuffers = 64;      // registered buffer slots
    static constexpr int kBufSize    = 65536;   // 64 KB — fits any FIX message
    static constexpr int kSQDepth    = 256;     // SQ/CQ ring depth

    // ------------------------------------------------------------------ //
    //  Lifecycle                                                           //
    // ------------------------------------------------------------------ //

    // Create server socket, register fixed buffers with io_uring,
    // submit the first IORING_OP_ACCEPT SQE.
    // Returns true on success, false on any system error.
    [[nodiscard]] bool init(uint16_t port) noexcept;

    // Block in the io_uring CQE loop until stop() is called.
    // Pushes complete FIX messages to output_ring.
    void run(SPSCRing<65536, 64>& output_ring) noexcept;

    // Signal the event loop to exit.  Thread-safe.
    void stop() noexcept;

    // Release io_uring resources and close the server socket.
    // Must be called after run() returns.
    void cleanup() noexcept;

    // ------------------------------------------------------------------ //
    //  Statistics (lock-free reads for monitoring / dashboards)           //
    // ------------------------------------------------------------------ //
    struct Stats {
        std::atomic<uint64_t> bytes_read{0};
        std::atomic<uint64_t> messages_pushed{0};
        std::atomic<uint64_t> ring_full_drops{0};
    } stats;

private:
    // io_uring ring handle.  Stored as void* to avoid pulling liburing.h
    // into every translation unit that includes this header.  The .cpp
    // file casts it back to struct io_uring* after including liburing.h.
    void* ring_ptr_{nullptr};   // owns: struct io_uring

    int server_fd_{-1};

    std::atomic<bool> running_{false};

    // Fixed buffer storage registered with io_uring.
    // Aligned to page size so the kernel can map them without copies.
    alignas(4096) char bufs_[kNumBuffers][kBufSize];

    // Per-connection receive state (partial message accumulation).
    // Index matches the buffer index used for IORING_OP_READ_FIXED.
    struct ConnState {
        int      fd{-1};
        uint32_t pending{0};   // bytes accumulated in bufs_[i] so far
    };
    ConnState conn_[kNumBuffers]{};

    // ------------------------------------------------------------------ //
    //  Private helpers (implemented in io_uring_acceptor.cpp)             //
    // ------------------------------------------------------------------ //

    // Arm a new IORING_OP_ACCEPT SQE.
    void submit_accept() noexcept;

    // Arm IORING_OP_READ_FIXED for connection fd using buffer slot buf_idx.
    void submit_read(int fd, int buf_idx, uint32_t offset) noexcept;

    // Scan bufs_[buf_idx][0..len) for complete FIX messages and push each
    // one to output_ring.  Returns number of bytes consumed.
    uint32_t push_messages(int buf_idx, uint32_t len,
                           SPSCRing<65536, 64>& ring) noexcept;
};

#else // !FIX_HAS_URING

// Stub for non-Linux / non-io_uring builds.
// All methods are no-ops so the rest of the codebase compiles unchanged.
struct IOUringAcceptor {
    [[nodiscard]] bool init(uint16_t) noexcept { return false; }
    template<typename R> void run(R&)  noexcept {}
    void stop()    noexcept {}
    void cleanup() noexcept {}

    struct Stats {
        // Provide the same field names so generic monitoring code compiles.
        unsigned long long bytes_read{0};
        unsigned long long messages_pushed{0};
        unsigned long long ring_full_drops{0};
    } stats;
};

#endif // FIX_HAS_URING

} // namespace fix
