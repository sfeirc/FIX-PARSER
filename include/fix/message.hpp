#pragma once
#include <cstdint>
#include <string_view>
#include <variant>

namespace fix {

// ─── Shared sub-structures ──────────────────────────────────────────────────

struct Header {
    std::string_view begin_string;  // tag 8
    uint32_t         body_length{};  // tag 9
    std::string_view msg_type;       // tag 35
    std::string_view sender_comp_id; // tag 49
    std::string_view target_comp_id; // tag 56
    uint64_t         msg_seq_num{};  // tag 34
    std::string_view sending_time;   // tag 52
};

struct Trailer {
    uint32_t checksum{}; // tag 10 (3-digit decimal, 000-255)
};

// ─── Admin messages ─────────────────────────────────────────────────────────

// MsgType=A  Logon
struct Logon {
    static constexpr std::string_view kMsgType{"A"};
    static constexpr bool             kIsAdmin{true};

    Header           header;
    Trailer          trailer;
    uint32_t         encrypt_method{};    // tag 98
    uint32_t         heart_bt_int{};      // tag 108
    std::string_view reset_seq_num_flag;  // tag 141 ("Y"/"N")

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0;
    }
};

// MsgType=0  Heartbeat
struct Heartbeat {
    static constexpr std::string_view kMsgType{"0"};
    static constexpr bool             kIsAdmin{true};

    Header           header;
    Trailer          trailer;
    std::string_view test_req_id; // tag 112 (optional — present in response)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0;
    }
};

// MsgType=1  TestRequest
struct TestRequest {
    static constexpr std::string_view kMsgType{"1"};
    static constexpr bool             kIsAdmin{true};

    Header           header;
    Trailer          trailer;
    std::string_view test_req_id; // tag 112 (required)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0 &&
               !test_req_id.empty();
    }
};

// MsgType=2  ResendRequest
struct ResendRequest {
    static constexpr std::string_view kMsgType{"2"};
    static constexpr bool             kIsAdmin{true};

    Header   header;
    Trailer  trailer;
    uint64_t begin_seq_no{}; // tag 7
    uint64_t end_seq_no{};   // tag 16 (0 = infinity)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0 &&
               begin_seq_no > 0;
    }
};

// MsgType=4  SequenceReset
struct SequenceReset {
    static constexpr std::string_view kMsgType{"4"};
    static constexpr bool             kIsAdmin{true};

    Header           header;
    Trailer          trailer;
    std::string_view gap_fill_flag; // tag 123 ("Y"/"N")
    uint64_t         new_seq_no{};  // tag 36

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0 &&
               new_seq_no > 0;
    }
};

// ─── Application messages ────────────────────────────────────────────────────

// MsgType=5  Logout
struct Logout {
    static constexpr std::string_view kMsgType{"5"};
    static constexpr bool             kIsAdmin{true};

    Header           header;
    Trailer          trailer;
    std::string_view text; // tag 58 (optional free-text reason)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0;
    }
};

// MsgType=D  NewOrderSingle
struct NewOrderSingle {
    static constexpr std::string_view kMsgType{"D"};
    static constexpr bool             kIsAdmin{false};

    Header           header;
    Trailer          trailer;
    std::string_view cl_ord_id;       // tag 11
    std::string_view symbol;          // tag 55
    char             side{};          // tag 54  ('1'=Buy, '2'=Sell)
    uint64_t         order_qty{};     // tag 38  (whole shares)
    std::string_view price;           // tag 44  (raw decimal string, e.g. "150.25")
    char             ord_type{};      // tag 40  ('1'=Market,'2'=Limit,…)
    char             time_in_force{}; // tag 59  ('0'=Day,'1'=GTC,…)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0 &&
               !cl_ord_id.empty() &&
               !symbol.empty() &&
               (side == '1' || side == '2') &&
               order_qty > 0;
    }
};

// MsgType=8  ExecutionReport
struct ExecutionReport {
    static constexpr std::string_view kMsgType{"8"};
    static constexpr bool             kIsAdmin{false};

    Header           header;
    Trailer          trailer;
    std::string_view order_id;      // tag 37
    std::string_view cl_ord_id;     // tag 11
    std::string_view exec_id;       // tag 17
    char             exec_type{};   // tag 150
    char             ord_status{};  // tag 39
    std::string_view symbol;         // tag 55
    char             side{};         // tag 54
    uint64_t         last_qty{};     // tag 32  (whole shares)
    std::string_view last_price;     // tag 31  (raw decimal, e.g. "150.25")
    uint64_t         leaves_qty{};   // tag 151
    uint64_t         cum_qty{};      // tag 14
    std::string_view avg_price;      // tag 6   (raw decimal)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0 &&
               !order_id.empty() &&
               !exec_id.empty();
    }
};

// MsgType=F  OrderCancelRequest
struct OrderCancelRequest {
    static constexpr std::string_view kMsgType{"F"};
    static constexpr bool             kIsAdmin{false};

    Header           header;
    Trailer          trailer;
    std::string_view orig_cl_ord_id; // tag 41
    std::string_view cl_ord_id;      // tag 11
    std::string_view symbol;         // tag 55
    char             side{};         // tag 54
    uint64_t         order_qty{};    // tag 38 (scaled)

    [[nodiscard]] bool is_valid() const noexcept {
        return !header.sender_comp_id.empty() &&
               !header.target_comp_id.empty() &&
               header.msg_seq_num > 0 &&
               !orig_cl_ord_id.empty() &&
               !cl_ord_id.empty() &&
               !symbol.empty();
    }
};

// ─── Discriminated union of all message types ────────────────────────────────

using AnyMessage = std::variant<
    NewOrderSingle,
    ExecutionReport,
    OrderCancelRequest,
    Logon,
    Logout,
    Heartbeat,
    TestRequest,
    ResendRequest,
    SequenceReset
>;

} // namespace fix
