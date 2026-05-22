#pragma once
#include "fix/message.hpp"
#include <cstdint>
#include <string_view>

namespace fix {

// ParseContext: fat accumulator for all possible FIX field values.
// Stack-allocated — zero heap. Fields are set by the parser as it walks the
// raw buffer; materialize() converts the accumulated state into the correct
// AnyMessage variant.
struct ParseContext {
    // ── Header / Trailer ────────────────────────────────────────────────────
    Header  header;
    Trailer trailer;

    // Single-char message type decoded from tag 35 for fast dispatch.
    char msg_type_char{};

    // ── Fields shared across multiple message types ──────────────────────────

    // tag 11
    std::string_view cl_ord_id;
    // tag 55
    std::string_view symbol;
    // tag 54  ('1'=Buy, '2'=Sell)
    char side{};
    // tag 38
    uint64_t order_qty{};
    // tag 44  (raw decimal string kept verbatim for zero-copy)
    std::string_view price;
    // tag 40
    char ord_type{};
    // tag 59
    char time_in_force{};

    // ── ExecutionReport-specific ─────────────────────────────────────────────
    // tag 37
    std::string_view order_id;
    // tag 17
    std::string_view exec_id;
    // tag 150
    char exec_type{};
    // tag 39
    char ord_status{};
    // tag 32
    uint64_t last_qty{};
    // tag 31  (raw decimal string)
    std::string_view last_price;
    // tag 151
    uint64_t leaves_qty{};
    // tag 14
    uint64_t cum_qty{};
    // tag 6   (raw decimal string)
    std::string_view avg_price;
    // tag 21
    char handl_inst{};
    // tag 58
    std::string_view text;

    // ── OrderCancelRequest-specific ──────────────────────────────────────────
    // tag 41
    std::string_view orig_cl_ord_id;

    // ── Logon-specific ───────────────────────────────────────────────────────
    // tag 98
    uint32_t encrypt_method{};
    // tag 108
    uint32_t heart_bt_int{};
    // tag 141
    std::string_view reset_seq_num_flag;

    // ── TestRequest / Heartbeat ──────────────────────────────────────────────
    // tag 112
    std::string_view test_req_id;

    // ── ResendRequest ────────────────────────────────────────────────────────
    // tag 7
    uint64_t begin_seq_no{};
    // tag 16
    uint64_t end_seq_no{};

    // ── SequenceReset ────────────────────────────────────────────────────────
    // tag 123
    std::string_view gap_fill_flag;
    // tag 36
    uint64_t new_seq_no{};

    // ────────────────────────────────────────────────────────────────────────
    // materialize() — build the correct AnyMessage from accumulated fields.
    // Returns a default-constructed Heartbeat for unknown msg_type_char.
    // No exceptions, no heap.
    // ────────────────────────────────────────────────────────────────────────
    [[nodiscard]] AnyMessage materialize() const noexcept {
        switch (msg_type_char) {
        case 'D': {
            NewOrderSingle m;
            m.header        = header;
            m.trailer       = trailer;
            m.cl_ord_id     = cl_ord_id;
            m.symbol        = symbol;
            m.side          = side;
            m.order_qty     = order_qty;
            m.price         = price;
            m.ord_type      = ord_type;
            m.time_in_force = time_in_force;
            return m;
        }
        case '8': {
            ExecutionReport m;
            m.header      = header;
            m.trailer     = trailer;
            m.order_id    = order_id;
            m.cl_ord_id   = cl_ord_id;
            m.exec_id     = exec_id;
            m.exec_type   = exec_type;
            m.ord_status  = ord_status;
            m.symbol      = symbol;
            m.side        = side;
            m.last_qty    = last_qty;
            m.last_price  = last_price;
            m.leaves_qty  = leaves_qty;
            m.cum_qty     = cum_qty;
            m.avg_price   = avg_price;
            return m;
        }
        case 'F': {
            OrderCancelRequest m;
            m.header          = header;
            m.trailer         = trailer;
            m.orig_cl_ord_id  = orig_cl_ord_id;
            m.cl_ord_id       = cl_ord_id;
            m.symbol          = symbol;
            m.side            = side;
            m.order_qty       = order_qty;
            return m;
        }
        case 'A': {
            Logon m;
            m.header             = header;
            m.trailer            = trailer;
            m.encrypt_method     = encrypt_method;
            m.heart_bt_int       = heart_bt_int;
            m.reset_seq_num_flag = reset_seq_num_flag;
            return m;
        }
        case '5': {
            Logout m;
            m.header  = header;
            m.trailer = trailer;
            m.text    = text;
            return m;
        }
        case '0': {
            Heartbeat m;
            m.header      = header;
            m.trailer     = trailer;
            m.test_req_id = test_req_id;
            return m;
        }
        case '1': {
            TestRequest m;
            m.header      = header;
            m.trailer     = trailer;
            m.test_req_id = test_req_id;
            return m;
        }
        case '2': {
            ResendRequest m;
            m.header       = header;
            m.trailer      = trailer;
            m.begin_seq_no = begin_seq_no;
            m.end_seq_no   = end_seq_no;
            return m;
        }
        case '4': {
            SequenceReset m;
            m.header        = header;
            m.trailer       = trailer;
            m.gap_fill_flag = gap_fill_flag;
            m.new_seq_no    = new_seq_no;
            return m;
        }
        default: {
            // Unknown / unsupported msg type — return empty Heartbeat.
            Heartbeat m;
            m.header  = header;
            m.trailer = trailer;
            return m;
        }
        }
    }
};

} // namespace fix
