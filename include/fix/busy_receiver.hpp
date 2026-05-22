#pragma once
// busy_receiver.hpp — SO_BUSY_POLL receive loop for ultra-low-latency FIX ingestion.
//
// Design:
//   1. Single UDP/TCP socket with SO_BUSY_POLL=50µs (kernel busy-polls NIC queues
//      without sleeping, avoiding the scheduler wakeup cost of ~10–30µs).
//   2. SO_RCVBUF = 16 MB to absorb bursts without loss.
//   3. recvmmsg() reads up to kBatchSize datagrams per syscall — amortises syscall
//      overhead across messages.
//   4. Caller pins the thread with fix::pin_thread_to_core() before calling run().
//
// Lifetime note:
//   BusyReceiver does not own the parser or the callback.  The caller is
//   responsible for keeping them alive while run() is executing.

#include "fix/affinity.hpp"
#include <cstdint>
#include <cstddef>
#include <functional>

#ifdef __linux__
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace fix {

struct BusyReceiverConfig {
    int      core_id{-1};           // -1 = don't pin
    bool     realtime_priority{false};
    int      busy_poll_us{50};      // SO_BUSY_POLL value (microseconds)
    int      rcvbuf_bytes{16 << 20}; // 16 MB receive buffer
    uint32_t batch_size{32};         // recvmmsg batch
};

#ifdef __linux__

class BusyReceiver {
public:
    static constexpr std::size_t kMsgBufSize = 4096;
    static constexpr uint32_t    kBatchSize  = 32;

    explicit BusyReceiver(int fd, BusyReceiverConfig cfg = {}) noexcept
        : fd_(fd), cfg_(cfg) {}

    // Apply socket options.  Call once after socket creation.
    bool configure() noexcept {
        // SO_BUSY_POLL: kernel spins on the NIC for up to busy_poll_us µs before
        // returning EAGAIN.  Eliminates interrupt/wakeup latency on the common case.
        int bp = cfg_.busy_poll_us;
        setsockopt(fd_, SOL_SOCKET, SO_BUSY_POLL, &bp, sizeof(bp));

        // Enlarge receive buffer to absorb micro-bursts.
        int rb = cfg_.rcvbuf_bytes;
        setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &rb, sizeof(rb));

        return true;
    }

    // Spin-receive loop.  Calls process_fn for every received datagram.
    // Stops when process_fn returns false or stop() is called.
    void run(std::function<bool(const char*, std::size_t)> process_fn) noexcept {
        if (cfg_.core_id >= 0) pin_thread_to_core(cfg_.core_id);
        if (cfg_.realtime_priority) set_realtime_priority();

        char   bufs[kBatchSize][kMsgBufSize];
        iovec  iovecs[kBatchSize];
        mmsghdr msgs[kBatchSize]{};

        for (uint32_t i = 0; i < kBatchSize; ++i) {
            iovecs[i].iov_base       = bufs[i];
            iovecs[i].iov_len        = kMsgBufSize;
            msgs[i].msg_hdr.msg_iov  = &iovecs[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
        }

        running_.store(true, std::memory_order_relaxed);
        while (running_.load(std::memory_order_relaxed)) {
            // Non-blocking recvmmsg — returns immediately with whatever is
            // buffered (or EAGAIN).  SO_BUSY_POLL keeps the kernel spinning
            // so EAGAIN is rare in a loaded system.
            int n = recvmmsg(fd_, msgs, kBatchSize, MSG_DONTWAIT, nullptr);
            if (n <= 0) continue; // EAGAIN or error → keep spinning

            for (int i = 0; i < n; ++i) {
                if (!process_fn(bufs[i], msgs[i].msg_len)) {
                    running_.store(false, std::memory_order_relaxed);
                    break;
                }
            }
        }
    }

    void stop() noexcept { running_.store(false, std::memory_order_relaxed); }

private:
    int                      fd_;
    BusyReceiverConfig       cfg_;
    std::atomic<bool>        running_{false};
};

#else // non-Linux stub

class BusyReceiver {
public:
    explicit BusyReceiver(int, BusyReceiverConfig = {}) noexcept {}
    bool configure() noexcept { return false; }
    void run(std::function<bool(const char*, std::size_t)>) noexcept {}
    void stop() noexcept {}
};

#endif // __linux__

} // namespace fix
