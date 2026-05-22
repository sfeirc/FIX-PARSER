#pragma once
// tcp_framer.hpp — FIX message framing over TCP.
//
// FIX messages do not have a length prefix in the usual sense, but BodyLength
// (tag 9) appears as the SECOND field and gives an exact byte count for
// everything between tag 9 and checksum tag 10:
//
//   "8=FIX.4.2\x01" "9=<N>\x01" <N bytes of body> "10=<CCC>\x01"
//                                ├──── N bytes ────┤└──── 7 B ────┘
//
// Total frame size = sizeof("8=FIX.4.2\x01") + sizeof("9=N\x01") + N + 7
//
// TcpFramer buffers bytes from the network (handling split recv() calls) and
// exposes complete messages one at a time via next_message().
//
// Thread model: single-threaded — designed for one I/O thread.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace fix {

class TcpFramer {
public:
    static constexpr std::size_t kBufSize = 65536u; // 64 KiB — fits any legal FIX message

    TcpFramer() = default;

    TcpFramer(const TcpFramer&)            = delete;
    TcpFramer& operator=(const TcpFramer&) = delete;

    // Feed bytes from the network into the framer.
    // Returns the number of bytes actually accepted (may be < len if buffer full).
    std::size_t push(const char* data, std::size_t len) noexcept {
        compact_if_needed();
        const std::size_t avail = kBufSize - write_;
        const std::size_t n     = len < avail ? len : avail;
        __builtin_memcpy(buf_ + write_, data, n);
        write_ += static_cast<uint32_t>(n);
        return n;
    }

    // Extract the next complete FIX message.
    // Returns a non-empty span when a complete message is buffered.
    // Returns an empty span when more data is needed.
    //
    // The returned span is valid until the next call to push() or next_message().
    [[nodiscard]] std::span<const char> next_message() noexcept {
        const char* start = buf_ + read_;
        const char* avail_end = buf_ + write_;
        const std::ptrdiff_t avail = avail_end - start;

        if (avail < 12) return {}; // minimum viable FIX message length

        // --- Step 1: expect tag 8 (BeginString) ---
        if (start[0] != '8' || start[1] != '=') {
            reset(); // desync — discard buffer
            return {};
        }

        // Scan to the SOH terminating tag 8.
        const char* p = start + 2;
        while (p < avail_end && *p != '\x01') ++p;
        if (p == avail_end) return {}; // need more data

        // --- Step 2: expect tag 9 (BodyLength) immediately after ---
        ++p; // skip SOH
        if (avail_end - p < 3) return {}; // need more data to check tag 9
        if (p[0] != '9' || p[1] != '=') {
            reset(); // malformed — tag 9 must be second field
            return {};
        }
        p += 2; // skip "9="

        // --- Step 3: parse body length digits ---
        uint32_t body_len = 0;
        while (p < avail_end && *p >= '0' && *p <= '9') {
            body_len = body_len * 10u + static_cast<uint32_t>(*p++ - '0');
        }
        if (p == avail_end || *p != '\x01') return {}; // need more data
        ++p; // skip SOH after tag 9 value

        // --- Step 4: check if the complete message has arrived ---
        // Total = bytes_already_consumed (header) + body_len + 7 (tag 10 + 3 digits + SOH)
        const std::size_t header_bytes = static_cast<std::size_t>(p - start);
        const std::size_t total        = header_bytes + body_len + 7u;

        if (static_cast<std::size_t>(avail) < total) return {}; // need more data

        // Complete message is available.
        const std::span<const char> msg{start, total};
        read_ += static_cast<uint32_t>(total);
        return msg;
    }

    [[nodiscard]] bool empty()   const noexcept { return write_ == read_; }
    [[nodiscard]] std::size_t buffered() const noexcept { return write_ - read_; }

    void reset() noexcept { read_ = write_ = 0; }

private:
    void compact_if_needed() noexcept {
        if (read_ == 0) return;
        const std::size_t n = write_ - read_;
        if (n > 0) __builtin_memmove(buf_, buf_ + read_, n);
        write_ = static_cast<uint32_t>(n);
        read_  = 0;
    }

    alignas(64) char buf_[kBufSize]{};
    uint32_t read_{0};
    uint32_t write_{0};
};

} // namespace fix
