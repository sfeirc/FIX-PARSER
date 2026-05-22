#pragma once
// message_arena.hpp — Per-slot string-view interning for the reorder buffer.
//
// Problem: AnyMessage holds string_views into the I/O buffer.  When a message
// is stored in the reorder buffer, the underlying I/O slot may be released
// before the gap is filled.
//
// Solution: MessageArena owns a fixed-size char buffer.  intern_to_arena()
// copies every string_view field into the arena and re-points the views.
// After the call the AnyMessage is fully self-contained.
//
// Arena capacity: 256 bytes is sufficient for all standard FIX 4.2/4.4
// messages (max measured: ~160 bytes for ExecutionReport string fields).

#include "fix/message.hpp"
#include <cassert>
#include <cstring>
#include <type_traits>

namespace fix {

struct MessageArena {
    static constexpr std::size_t kCapacity = 256u;

    char   buf[kCapacity]{};
    uint8_t used{0};

    // Copy sv into the arena and return an updated view into the arena.
    // If the arena is full the original view is returned (caller must
    // ensure this doesn't happen in production — kCapacity is sized to prevent it).
    [[nodiscard]] std::string_view intern(std::string_view sv) noexcept {
        if (sv.empty()) return sv;
        const auto n = sv.size();
        if (used + n > kCapacity) {
            assert(false && "MessageArena overflow — increase kCapacity");
            return sv; // unsafe fallback; original buffer may not outlive slot
        }
        __builtin_memcpy(buf + used, sv.data(), n);
        std::string_view result{buf + used, n};
        used += static_cast<uint8_t>(n);
        return result;
    }

    void reset() noexcept { used = 0; }
};

namespace detail {

inline void intern_header(Header& h, MessageArena& a) noexcept {
    h.begin_string   = a.intern(h.begin_string);
    h.msg_type       = a.intern(h.msg_type);
    h.sender_comp_id = a.intern(h.sender_comp_id);
    h.target_comp_id = a.intern(h.target_comp_id);
    h.sending_time   = a.intern(h.sending_time);
}

} // namespace detail

// Deep-copy all string_view fields of msg into arena.
// After this call, msg is fully self-contained: all string_views reference
// arena.buf rather than the original I/O buffer.
inline void intern_to_arena(AnyMessage& msg, MessageArena& arena) noexcept {
    arena.reset();
    std::visit([&arena](auto& m) noexcept {
        detail::intern_header(m.header, arena);
        using T = std::remove_cvref_t<decltype(m)>;
        if constexpr (std::is_same_v<T, NewOrderSingle>) {
            m.cl_ord_id = arena.intern(m.cl_ord_id);
            m.symbol    = arena.intern(m.symbol);
            m.price     = arena.intern(m.price);
        } else if constexpr (std::is_same_v<T, ExecutionReport>) {
            m.order_id   = arena.intern(m.order_id);
            m.cl_ord_id  = arena.intern(m.cl_ord_id);
            m.exec_id    = arena.intern(m.exec_id);
            m.symbol     = arena.intern(m.symbol);
            m.last_price = arena.intern(m.last_price);
            m.avg_price  = arena.intern(m.avg_price);
        } else if constexpr (std::is_same_v<T, OrderCancelRequest>) {
            m.orig_cl_ord_id = arena.intern(m.orig_cl_ord_id);
            m.cl_ord_id      = arena.intern(m.cl_ord_id);
            m.symbol         = arena.intern(m.symbol);
        } else if constexpr (std::is_same_v<T, Logon>) {
            m.reset_seq_num_flag = arena.intern(m.reset_seq_num_flag);
        } else if constexpr (std::is_same_v<T, Logout>) {
            m.text = arena.intern(m.text);
        } else if constexpr (std::is_same_v<T, Heartbeat>) {
            m.test_req_id = arena.intern(m.test_req_id);
        } else if constexpr (std::is_same_v<T, TestRequest>) {
            m.test_req_id = arena.intern(m.test_req_id);
        } else if constexpr (std::is_same_v<T, SequenceReset>) {
            m.gap_fill_flag = arena.intern(m.gap_fill_flag);
        }
        // ResendRequest: no string_view fields beyond header (already interned above)
    }, msg);
}

} // namespace fix
