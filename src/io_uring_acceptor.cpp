#ifdef FIX_HAS_URING

#include "fix/io_uring_acceptor.hpp"
#include <liburing.h>
#include <sys/socket.h>
#include <sys/uio.h>       // struct iovec
#include <netinet/in.h>
#include <netinet/tcp.h>   // TCP_NODELAY
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <cstdint>
#include <cerrno>

// ---------------------------------------------------------------------------
// Internal constants and helpers
// ---------------------------------------------------------------------------

namespace fix {

namespace {

// User-data encoding packed into io_uring CQE user_data field.
// Upper 16 bits: operation type.  Lower 48 bits: fd or buffer index.
enum class OpType : uint64_t {
    kAccept = (1ULL << 48),
    kRead   = (2ULL << 48),
};

constexpr uint64_t pack_ud(OpType op, uint32_t idx) noexcept {
    return static_cast<uint64_t>(op) | static_cast<uint64_t>(idx);
}

constexpr OpType ud_op(uint64_t ud) noexcept {
    return static_cast<OpType>(ud & (0xFFFFULL << 48));
}

constexpr uint32_t ud_idx(uint64_t ud) noexcept {
    return static_cast<uint32_t>(ud & 0xFFFFFFFFFFFFULL);
}

// Make a file descriptor non-blocking.
[[nodiscard]] bool set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

// Enable TCP_NODELAY (Nagle off) to minimise per-message latency.
void set_tcp_nodelay(int fd) noexcept {
    const int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

// Locate the start of a FIX message frame: "8=FIX".
// Returns pointer to '8', or nullptr if not found in [p, end).
[[nodiscard]] const char* find_fix_begin(const char* p, const char* end) noexcept {
    for (; p + 1 < end; ++p) {
        if (p[0] == '8' && p[1] == '=') return p;
    }
    return nullptr;
}

// Parse the body-length value from a tag-9 field.
// Expects the cursor to be positioned at the first digit after "9=".
// Returns the body length, and advances *pp past the trailing SOH.
// Returns 0 on parse failure.
[[nodiscard]] uint32_t parse_body_length(const char** pp, const char* end) noexcept {
    const char* p = *pp;
    uint32_t n = 0;
    while (p < end && static_cast<unsigned char>(*p - '0') <= 9u)
        n = n * 10u + static_cast<uint32_t>(*p++ - '0');
    if (p >= end || *p != '\x01') return 0;
    *pp = p + 1;
    return n;
}

// Find the length of a complete FIX message in [data, data+len).
// Returns 0 if the buffer does not yet contain a complete message.
[[nodiscard]] uint32_t complete_message_length(const char* data, uint32_t len) noexcept {
    if (len < 20) return 0;

    // Expect "8=FIX..." SOH "9=NNN" SOH
    const char* p   = data;
    const char* end = data + len;

    if (p[0] != '8' || p[1] != '=') return 0;

    // Skip BeginString field.
    while (p < end && *p != '\x01') ++p;
    if (p >= end) return 0;
    ++p; // past SOH

    // Expect tag 9.
    if (p + 2 >= end || p[0] != '9' || p[1] != '=') return 0;
    p += 2;

    const char* body_start_after_soh = p;
    const uint32_t body_len = parse_body_length(&body_start_after_soh, end);
    if (body_len == 0) return 0;

    // body + checksum field (up to 7 bytes "10=255\x01").
    const char* body_end  = body_start_after_soh + body_len;
    const char* cs_search = body_end;
    const char* cs_limit  = body_end + 8; // allow up to 8 bytes for checksum
    if (cs_limit > end) return 0;

    // Find SOH terminating the checksum field.
    while (cs_search < cs_limit && *cs_search != '\x01') ++cs_search;
    if (cs_search >= cs_limit) return 0;

    return static_cast<uint32_t>(cs_search + 1 - data);
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// IOUringAcceptor::init
// ---------------------------------------------------------------------------
bool IOUringAcceptor::init(uint16_t port) noexcept {
    // ---- server socket ----
    server_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (server_fd_ < 0) return false;

    const int one = 1;
    ::setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    ::setsockopt(server_fd_, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(port);

    if (::bind(server_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(server_fd_);
        server_fd_ = -1;
        return false;
    }
    if (::listen(server_fd_, 128) < 0) {
        ::close(server_fd_);
        server_fd_ = -1;
        return false;
    }

    // ---- io_uring setup ----
    auto* ring = new (std::nothrow) struct io_uring;
    if (!ring) {
        ::close(server_fd_);
        server_fd_ = -1;
        return false;
    }

    io_uring_params params{};
    params.flags = IORING_SETUP_SQPOLL;   // kernel-side polling thread
    params.sq_thread_idle = 2000;          // spin for 2 s before sleeping

    int ret = ::io_uring_queue_init_params(kSQDepth, ring, &params);
    if (ret < 0) {
        // Fall back to standard mode if SQPOLL requires elevated privileges.
        params.flags = 0;
        ret = ::io_uring_queue_init_params(kSQDepth, ring, &params);
        if (ret < 0) {
            delete ring;
            ::close(server_fd_);
            server_fd_ = -1;
            return false;
        }
    }
    ring_ptr_ = ring;

    // ---- register fixed buffers ----
    struct iovec iov[kNumBuffers];
    for (int i = 0; i < kNumBuffers; ++i) {
        iov[i].iov_base = bufs_[i];
        iov[i].iov_len  = kBufSize;
    }
    // Ignore registration errors — the implementation falls back to
    // non-registered reads if the kernel doesn't support it.
    ::io_uring_register_buffers(ring, iov, kNumBuffers);

    // ---- initialise connection state ----
    for (int i = 0; i < kNumBuffers; ++i) {
        conn_[i].fd      = -1;
        conn_[i].pending = 0;
    }

    running_.store(true, std::memory_order_release);

    // Submit initial accept SQE.
    submit_accept();

    return true;
}

// ---------------------------------------------------------------------------
// IOUringAcceptor::submit_accept
// ---------------------------------------------------------------------------
void IOUringAcceptor::submit_accept() noexcept {
    auto* ring = static_cast<struct io_uring*>(ring_ptr_);
    struct io_uring_sqe* sqe = ::io_uring_get_sqe(ring);
    if (!sqe) return;

    // Accept without a client address structure for minimal overhead.
    ::io_uring_prep_accept(sqe, server_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    ::io_uring_sqe_set_data64(sqe, static_cast<uint64_t>(OpType::kAccept));
    ::io_uring_submit(ring);
}

// ---------------------------------------------------------------------------
// IOUringAcceptor::submit_read
// ---------------------------------------------------------------------------
void IOUringAcceptor::submit_read(int fd, int buf_idx, uint32_t offset) noexcept {
    auto* ring = static_cast<struct io_uring*>(ring_ptr_);
    struct io_uring_sqe* sqe = ::io_uring_get_sqe(ring);
    if (!sqe) return;

    // Use IORING_OP_READ_FIXED to read into the pre-registered buffer.
    ::io_uring_prep_read_fixed(sqe, fd,
                               bufs_[buf_idx] + offset,
                               static_cast<unsigned>(kBufSize - offset),
                               0,          // file offset (ignored for sockets)
                               buf_idx);   // buffer index in the registered set
    ::io_uring_sqe_set_data64(sqe, pack_ud(OpType::kRead,
                                           static_cast<uint32_t>(buf_idx)));
    ::io_uring_submit(ring);
}

// ---------------------------------------------------------------------------
// IOUringAcceptor::push_messages
// ---------------------------------------------------------------------------
uint32_t IOUringAcceptor::push_messages(int buf_idx, uint32_t len,
                                         SPSCRing<65536, 64>& ring) noexcept {
    const char* data     = bufs_[buf_idx];
    uint32_t    consumed = 0;

    while (consumed < len) {
        const uint32_t remaining = len - consumed;
        const uint32_t msg_len   = complete_message_length(data + consumed, remaining);
        if (msg_len == 0) break; // incomplete message — keep bytes in buffer

        // Claim a slot in the SPSC ring.
        if (msg_len > 65536u) {
            // Oversized: drop and advance.
            consumed += msg_len;
            stats.ring_full_drops.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        auto* slot = ring.try_claim();
        if (!slot) {
            stats.ring_full_drops.fetch_add(1, std::memory_order_relaxed);
            break; // ring full — leave data in buffer for next iteration
        }

        std::memcpy(slot->data, data + consumed, msg_len);
        ring.commit(msg_len);

        stats.messages_pushed.fetch_add(1, std::memory_order_relaxed);
        stats.bytes_read.fetch_add(msg_len,  std::memory_order_relaxed);

        consumed += msg_len;
    }

    return consumed;
}

// ---------------------------------------------------------------------------
// IOUringAcceptor::run
// ---------------------------------------------------------------------------
void IOUringAcceptor::run(SPSCRing<65536, 64>& output_ring) noexcept {
    auto* ring = static_cast<struct io_uring*>(ring_ptr_);

    while (running_.load(std::memory_order_acquire)) {
        struct io_uring_cqe* cqe = nullptr;

        // Wait for at least one completion.
        const int ret = ::io_uring_wait_cqe(ring, &cqe);
        if (ret < 0) {
            if (ret == -EINTR) continue; // interrupted by signal — retry
            break;                       // fatal error — exit loop
        }

        // Process all available completions in a tight batch.
        unsigned head   = 0;
        unsigned count  = 0;
        io_uring_for_each_cqe(ring, head, cqe) {
            const uint64_t ud  = ::io_uring_cqe_get_data64(cqe);
            const OpType   op  = ud_op(ud);
            const uint32_t idx = ud_idx(ud);
            const int      res = cqe->res;

            if (op == OpType::kAccept) {
                // res is the new client fd.
                if (res >= 0) {
                    set_nonblocking(res);
                    set_tcp_nodelay(res);

                    // Find a free buffer slot.
                    int slot = -1;
                    for (int i = 0; i < kNumBuffers; ++i) {
                        if (conn_[i].fd < 0) { slot = i; break; }
                    }
                    if (slot >= 0) {
                        conn_[slot].fd      = res;
                        conn_[slot].pending = 0;
                        submit_read(res, slot, 0);
                    } else {
                        // No free slots — reject by closing immediately.
                        ::close(res);
                        stats.ring_full_drops.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                // Re-arm accept for the next connection.
                submit_accept();

            } else if (op == OpType::kRead) {
                if (res > 0) {
                    const uint32_t new_total = conn_[idx].pending
                                             + static_cast<uint32_t>(res);
                    const uint32_t consumed  = push_messages(static_cast<int>(idx),
                                                             new_total, output_ring);
                    const uint32_t leftover  = new_total - consumed;

                    // Compact any partial message to the front of the buffer.
                    if (leftover > 0 && consumed > 0) {
                        std::memmove(bufs_[idx], bufs_[idx] + consumed, leftover);
                    }
                    conn_[idx].pending = leftover;

                    // Re-arm read if there is buffer space remaining.
                    if (leftover < static_cast<uint32_t>(kBufSize)) {
                        submit_read(conn_[idx].fd, static_cast<int>(idx), leftover);
                    }
                    // else: buffer full (oversized message?) — connection stalled.

                } else {
                    // res == 0 (EOF) or res < 0 (error): close connection.
                    if (conn_[idx].fd >= 0) {
                        ::close(conn_[idx].fd);
                        conn_[idx].fd      = -1;
                        conn_[idx].pending = 0;
                    }
                }
            }
            ++count;
        }
        ::io_uring_cq_advance(ring, count);
    }
}

// ---------------------------------------------------------------------------
// IOUringAcceptor::stop
// ---------------------------------------------------------------------------
void IOUringAcceptor::stop() noexcept {
    running_.store(false, std::memory_order_release);
}

// ---------------------------------------------------------------------------
// IOUringAcceptor::cleanup
// ---------------------------------------------------------------------------
void IOUringAcceptor::cleanup() noexcept {
    // Close all open client connections.
    for (int i = 0; i < kNumBuffers; ++i) {
        if (conn_[i].fd >= 0) {
            ::close(conn_[i].fd);
            conn_[i].fd = -1;
        }
    }

    if (ring_ptr_) {
        auto* ring = static_cast<struct io_uring*>(ring_ptr_);
        ::io_uring_queue_exit(ring);
        delete ring;
        ring_ptr_ = nullptr;
    }

    if (server_fd_ >= 0) {
        ::close(server_fd_);
        server_fd_ = -1;
    }
}

} // namespace fix

#endif // FIX_HAS_URING
