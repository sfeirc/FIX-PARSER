#pragma once
#include <atomic>
#include <array>
#include <cstdint>
#include <chrono>
#include <string_view>
#include "fix/message.hpp"
#include "fix/message_arena.hpp"
#include "fix/sequence_manager.hpp"

namespace fix {

enum class SessionState : uint8_t {
    kDisconnected = 0,
    kLogonSent    = 1,
    kActive       = 2,
    kLogoutSent   = 3,
};

// Result of on_message() — tells the caller what happened with the message.
enum class InboundResult : uint8_t {
    Delivered,    // in-order; delivered to the application callback
    Buffered,     // out-of-order within an existing gap; stored in reorder buffer
    Duplicate,    // seq_num < expected; silently discarded
    GapDetected,  // seq_num > expected (new gap); ResendRequest emitted
};

struct SessionCallbacks {
    void (*on_message)(const AnyMessage&, void* user_data)            noexcept = nullptr;
    void (*on_state_change)(SessionState old_state, SessionState new_state,
                            void* user_data)                          noexcept = nullptr;
    void (*on_resend_request)(uint64_t begin_seq, uint64_t end_seq,
                              void* user_data)                        noexcept = nullptr;
    void (*on_send_heartbeat)(std::string_view test_req_id,
                              void* user_data)                        noexcept = nullptr;
    void* user_data = nullptr;
};

// FIX session state machine with circular reorder buffer.
//
// Thread model:
//   on_message / on_message_received — parser / I/O thread
//   on_heartbeat_tick                — timer thread (no shared mutable state beyond atomics)
//   initiate_logon / initiate_logout — application thread
//
// Reorder buffer:
//   kReorderBufSize power-of-2 slots.  Out-of-order messages are interned
//   into a per-slot MessageArena (all string_views become self-contained).
//   When a gap is filled, buffered messages are drained in order.
class Session {
public:
    static constexpr uint32_t kReorderBufSize = 1024u; // power-of-2

    explicit Session(uint32_t heartbeat_interval_secs = 30) noexcept
        : heartbeat_interval_ns_(static_cast<uint64_t>(heartbeat_interval_secs) * 1'000'000'000u) {}

    void set_callbacks(const SessionCallbacks& cb) noexcept { callbacks_ = cb; }

    [[nodiscard]] SessionState state() const noexcept {
        return state_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_active() const noexcept {
        return state() == SessionState::kActive;
    }

    void initiate_logon() noexcept {
        transition(SessionState::kDisconnected, SessionState::kLogonSent);
        touch_send_time();
    }
    void initiate_logout() noexcept {
        transition(SessionState::kActive, SessionState::kLogoutSent);
        touch_send_time();
    }

    // Primary message entry point.  Returns InboundResult so the caller
    // knows whether a gap was detected, a message buffered, etc.
    [[nodiscard]] InboundResult on_message(const AnyMessage& msg) noexcept {
        const uint64_t seq_num = std::visit(
            [](const auto& m) noexcept -> uint64_t {
                return m.header.msg_seq_num;
            }, msg);

        touch_recv_time();

        const uint64_t expected = seq_mgr_.next_inbound();

        if (__builtin_expect(seq_num == expected, 1)) {
            (void)seq_mgr_.validate_inbound(seq_num); // advances counter
            std::visit([this](const auto& m) noexcept { handle_message(m); }, msg);
            gap_first_missing_ = 0u;
            drain_reorder_buf();
            return InboundResult::Delivered;
        }

        if (seq_num < expected) return InboundResult::Duplicate;

        // Out-of-order: intern into reorder buffer so string_views are safe.
        const uint32_t slot = static_cast<uint32_t>(seq_num & (kReorderBufSize - 1u));
        reorder_buf_[slot].store(seq_num, msg);

        if (gap_first_missing_ == 0u) {
            gap_first_missing_ = expected;
            if (callbacks_.on_resend_request)
                callbacks_.on_resend_request(expected, seq_num, callbacks_.user_data);
            return InboundResult::GapDetected;
        }
        return InboundResult::Buffered;
    }

    // Backward-compatible wrapper — discards the InboundResult.
    void on_message_received(const AnyMessage& msg) noexcept {
        (void)on_message(msg);
    }

    // Called by a heartbeat timer thread.  Re-emits ResendRequest if a gap
    // remains open after heartbeat_interval_ns_.
    void on_heartbeat_tick() noexcept {
        check_heartbeat_timers();
        if (gap_first_missing_ != 0u) {
            const uint64_t next_expected = seq_mgr_.next_inbound();
            if (callbacks_.on_resend_request && next_expected > gap_first_missing_)
                callbacks_.on_resend_request(gap_first_missing_,
                                             next_expected - 1u,
                                             callbacks_.user_data);
        }
    }

    // Explicit sequence reset.
    //   gap_fill=true  — GapFill: advance inbound counter to new_seq_no.
    //   gap_fill=false — Full reset: both inbound and outbound restart at new_seq_no.
    // Always clears the reorder buffer.
    void on_sequence_reset(uint64_t new_seq_no, bool gap_fill) noexcept {
        if (gap_fill)
            seq_mgr_.reset(new_seq_no, seq_mgr_.next_outbound());
        else
            seq_mgr_.reset(new_seq_no, 1u);
        gap_first_missing_ = 0u;
        for (auto& slot : reorder_buf_) slot.occupied = false;
    }

private:
    // ------------------------------------------------------------------
    // Reorder buffer slot — owns its string data via MessageArena.
    // ------------------------------------------------------------------
    struct ReorderSlot {
        uint64_t     seq_num{0};
        bool         occupied{false};
        MessageArena arena{};
        AnyMessage   msg{NewOrderSingle{}};

        // Copy src into this slot and intern all string_views into arena_.
        // After store(), this slot is fully self-contained.
        void store(uint64_t sn, const AnyMessage& src) noexcept {
            seq_num  = sn;
            occupied = true;
            msg      = src;             // bitwise copy (views still point to original)
            intern_to_arena(msg, arena); // re-point views into our arena
        }
    };

    // ------------------------------------------------------------------
    // Helpers
    // ------------------------------------------------------------------
    static uint64_t now_ns() noexcept {
        using namespace std::chrono;
        return static_cast<uint64_t>(
            steady_clock::now().time_since_epoch().count());
    }
    void touch_recv_time() noexcept { last_recv_ns_.store(now_ns(), std::memory_order_relaxed); }
    void touch_send_time() noexcept { last_send_ns_.store(now_ns(), std::memory_order_relaxed); }

    bool transition(SessionState expected, SessionState desired) noexcept {
        if (state_.compare_exchange_strong(expected, desired,
                                           std::memory_order_acq_rel,
                                           std::memory_order_relaxed)) {
            if (callbacks_.on_state_change)
                callbacks_.on_state_change(expected, desired, callbacks_.user_data);
            return true;
        }
        return false;
    }

    void check_heartbeat_timers() noexcept {
        if (state() != SessionState::kActive) return;
        const uint64_t now       = now_ns();
        const uint64_t last_recv = last_recv_ns_.load(std::memory_order_relaxed);
        const uint64_t last_send = last_send_ns_.load(std::memory_order_relaxed);
        if (now - last_recv > heartbeat_interval_ns_)
            if (callbacks_.on_send_heartbeat)
                callbacks_.on_send_heartbeat("TEST", callbacks_.user_data);
        if (now - last_send > heartbeat_interval_ns_) {
            if (callbacks_.on_send_heartbeat)
                callbacks_.on_send_heartbeat("", callbacks_.user_data);
            touch_send_time();
        }
    }

    void drain_reorder_buf() noexcept {
        while (true) {
            const uint64_t nxt  = seq_mgr_.next_inbound();
            const uint32_t slot = static_cast<uint32_t>(nxt & (kReorderBufSize - 1u));
            if (!reorder_buf_[slot].occupied || reorder_buf_[slot].seq_num != nxt) break;
            reorder_buf_[slot].occupied = false;
            (void)seq_mgr_.validate_inbound(nxt);
            std::visit([this](const auto& m) noexcept { handle_message(m); },
                       reorder_buf_[slot].msg);
        }
    }

    // ------------------------------------------------------------------
    // Per-type handlers — exhaustive over AnyMessage
    // ------------------------------------------------------------------
    void handle_message(const Logon& m) noexcept {
        const bool accepted =
            transition(SessionState::kDisconnected, SessionState::kActive) ||
            transition(SessionState::kLogonSent,    SessionState::kActive);
        if (!accepted) return;
        if (!m.reset_seq_num_flag.empty() && m.reset_seq_num_flag[0] == 'Y')
            seq_mgr_.reset();
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
    }
    void handle_message(const Logout& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
        if (callbacks_.on_send_heartbeat)
            callbacks_.on_send_heartbeat("LOGOUT_ACK", callbacks_.user_data);
        SessionState cur = state_.load(std::memory_order_acquire);
        while (cur != SessionState::kDisconnected) {
            if (state_.compare_exchange_weak(cur, SessionState::kDisconnected,
                                             std::memory_order_acq_rel,
                                             std::memory_order_relaxed)) {
                if (callbacks_.on_state_change)
                    callbacks_.on_state_change(cur, SessionState::kDisconnected,
                                               callbacks_.user_data);
                break;
            }
        }
    }
    void handle_message(const Heartbeat& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
    }
    void handle_message(const TestRequest& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
        if (callbacks_.on_send_heartbeat) {
            callbacks_.on_send_heartbeat(m.test_req_id, callbacks_.user_data);
            touch_send_time();
        }
    }
    void handle_message(const ResendRequest& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
        if (callbacks_.on_resend_request)
            callbacks_.on_resend_request(m.begin_seq_no, m.end_seq_no, callbacks_.user_data);
    }
    void handle_message(const SequenceReset& m) noexcept {
        const bool gap_fill = !m.gap_fill_flag.empty() && m.gap_fill_flag[0] == 'Y';
        on_sequence_reset(m.new_seq_no, gap_fill);
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
    }
    void handle_message(const NewOrderSingle& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
    }
    void handle_message(const ExecutionReport& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
    }
    void handle_message(const OrderCancelRequest& m) noexcept {
        if (callbacks_.on_message) callbacks_.on_message(AnyMessage{m}, callbacks_.user_data);
    }

    // ------------------------------------------------------------------
    // Data members
    // ------------------------------------------------------------------
    alignas(64) std::atomic<SessionState> state_{SessionState::kDisconnected};
    std::atomic<uint64_t> last_recv_ns_{0};
    std::atomic<uint64_t> last_send_ns_{0};
    uint64_t              heartbeat_interval_ns_;
    uint64_t              gap_first_missing_{0u};

    SequenceManager  seq_mgr_;
    SessionCallbacks callbacks_{};

    std::array<ReorderSlot, kReorderBufSize> reorder_buf_{};
};

} // namespace fix
