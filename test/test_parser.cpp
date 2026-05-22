// test/test_parser.cpp — GoogleTest suite for the FIX Protocol Parser.

#include <gtest/gtest.h>
#include "fix/parser.hpp"
#include "fix/simd_scanner.hpp"
#include "fix/simd_checksum.hpp"
#include "fix/spsc_ring.hpp"
#include "fix/sequence_manager.hpp"
#include "fix/session.hpp"
#include "fix/dispatch_table.hpp"
#include "fix/tcp_framer.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

// ---------------------------------------------------------------------------
// Helper: build a complete FIX message with a correct checksum trailer.
// ---------------------------------------------------------------------------
static std::string make_msg_with_checksum(std::string_view body) {
    uint32_t sum = 0;
    for (char c : body) sum += static_cast<uint8_t>(c);
    sum %= 256u;
    char trailer[16];
    std::snprintf(trailer, sizeof(trailer), "10=%03u\x01", sum);
    return std::string(body) + trailer;
}

static std::span<const char> as_span(const std::string& s) noexcept {
    return {s.data(), s.size()};
}

// ===========================================================================
// 1. FieldParsing
// ===========================================================================

TEST(FieldParsing, ParseUint32_Empty)       { EXPECT_EQ(fix::parse_uint32(""),     0u); }
TEST(FieldParsing, ParseUint32_Zero)        { EXPECT_EQ(fix::parse_uint32("0"),    0u); }
TEST(FieldParsing, ParseUint32_Typical)     {
    EXPECT_EQ(fix::parse_uint32("9999"),  9999u);
    EXPECT_EQ(fix::parse_uint32("10000"), 10000u);
}
TEST(FieldParsing, ParseUint32_MaxUint32) {
    EXPECT_EQ(fix::parse_uint32("4294967295"), 4294967295u);
}
TEST(FieldParsing, ParseUint32_NonDigits) {
    [[maybe_unused]] auto v = fix::parse_uint32("abc");
    SUCCEED();
}
TEST(FieldParsing, ParseUint32_LeadingZeros) {
    EXPECT_EQ(fix::parse_uint32("007"), 7u);
    EXPECT_EQ(fix::parse_uint32("000"), 0u);
}
TEST(FieldParsing, ParseUint64_Large) {
    EXPECT_EQ(fix::parse_uint64("1000000000"), 1'000'000'000u);
    EXPECT_EQ(fix::parse_uint64("9999999999"), 9'999'999'999u);
}

// ===========================================================================
// 2. SIMDChecksum
// ===========================================================================

TEST(SIMDChecksum, EmptyBuffer)  { EXPECT_EQ(fix::compute_checksum(nullptr, 0), 0u); }
TEST(SIMDChecksum, SingleByte)   {
    const char b = 'A';  // 0x41 = 65
    EXPECT_EQ(fix::compute_checksum(&b, 1), 65u);
}
TEST(SIMDChecksum, KnownFIXFragment) {
    const std::string_view msg = "8=FIX.4.2\x01" "35=D\x01";
    uint32_t expected = 0;
    for (unsigned char c : msg) expected += c;
    expected %= 256u;
    EXPECT_EQ(fix::compute_checksum(msg.data(), msg.size()),
              static_cast<uint8_t>(expected));
}
TEST(SIMDChecksum, ThirtyOneBytes_ScalarRemainder) {
    std::array<char, 31> buf; buf.fill('A');   // 65*31=2015; 2015%256=223
    EXPECT_EQ(fix::compute_checksum(buf.data(), buf.size()), 2015u % 256u);
}
TEST(SIMDChecksum, ThirtyTwoBytes_FullLane) {
    std::array<char, 32> buf; buf.fill('A');   // 65*32=2080; 2080%256=32
    EXPECT_EQ(fix::compute_checksum(buf.data(), buf.size()), 2080u % 256u);
}
TEST(SIMDChecksum, SixtyFourBytes_TwoLanes) {
    std::array<char, 64> buf; buf.fill('\x01');
    EXPECT_EQ(fix::compute_checksum(buf.data(), buf.size()), 64u);
}
TEST(SIMDChecksum, ConsistencyScalar) {
    std::array<char, 100> buf;
    for (int i = 0; i < 100; ++i)
        buf[static_cast<std::size_t>(i)] = static_cast<char>(i & 0xFF);
    uint32_t scalar = 0;
    for (unsigned char c : buf) scalar += c;
    scalar %= 256u;
    EXPECT_EQ(fix::compute_checksum(buf.data(), buf.size()),
              static_cast<uint8_t>(scalar));
}

// ===========================================================================
// 3. Parser — NewOrderSingle
// ===========================================================================

class Parser_NewOrderSingle : public ::testing::Test {
protected:
    fix::Parser parser_;
    std::string msg_ = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=148\x01" "35=D\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
        "52=20231025-10:30:00\x01"
        "11=ORDER001\x01" "21=1\x01" "55=AAPL\x01"
        "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01" "59=0\x01"
    );
};

TEST_F(Parser_NewOrderSingle, ParsesSuccessfully) {
    auto result = parser_.parse(as_span(msg_), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
}
TEST_F(Parser_NewOrderSingle, CorrectVariantType) {
    auto result = parser_.parse(as_span(msg_), false);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    ASSERT_TRUE(std::holds_alternative<fix::NewOrderSingle>(
        std::get<fix::AnyMessage>(result)));
}
TEST_F(Parser_NewOrderSingle, HeaderFields) {
    auto result = parser_.parse(as_span(msg_), false);
    const auto& nos = std::get<fix::NewOrderSingle>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(nos.header.begin_string,   "FIX.4.2");
    EXPECT_EQ(nos.header.msg_type,       "D");
    EXPECT_EQ(nos.header.sender_comp_id, "SENDER");
    EXPECT_EQ(nos.header.target_comp_id, "TARGET");
    EXPECT_EQ(nos.header.msg_seq_num,    1u);
    EXPECT_EQ(nos.header.sending_time,   "20231025-10:30:00");
}
TEST_F(Parser_NewOrderSingle, ApplicationFields) {
    auto result = parser_.parse(as_span(msg_), false);
    const auto& nos = std::get<fix::NewOrderSingle>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(nos.cl_ord_id,     "ORDER001");
    EXPECT_EQ(nos.symbol,        "AAPL");
    EXPECT_EQ(nos.side,          '1');
    EXPECT_EQ(nos.ord_type,      '2');
    EXPECT_EQ(nos.order_qty,     100u);          // uint64_t
    EXPECT_EQ(nos.price,         "150.25");       // string_view
    EXPECT_EQ(nos.time_in_force, '0');            // char
}
TEST_F(Parser_NewOrderSingle, IsValid) {
    auto result = parser_.parse(as_span(msg_), false);
    const auto& nos = std::get<fix::NewOrderSingle>(std::get<fix::AnyMessage>(result));
    EXPECT_TRUE(nos.is_valid());
}

// ===========================================================================
// 4. Parser — ExecutionReport
// ===========================================================================

class Parser_ExecutionReport : public ::testing::Test {
protected:
    fix::Parser parser_;
    std::string msg_ = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=200\x01" "35=8\x01"
        "49=TARGET\x01" "56=SENDER\x01" "34=1\x01"
        "52=20231025-10:30:01\x01"
        "37=EXEC001\x01" "11=ORDER001\x01" "17=EXEC001\x01"
        "150=0\x01" "39=0\x01" "55=AAPL\x01"
        "54=1\x01" "38=100\x01" "32=0\x01" "31=0\x01" "151=100\x01"
        "14=0\x01" "6=0\x01"
    );
};

TEST_F(Parser_ExecutionReport, ParsesSuccessfully) {
    auto result = parser_.parse(as_span(msg_), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
}
TEST_F(Parser_ExecutionReport, CorrectType) {
    auto result = parser_.parse(as_span(msg_), false);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    EXPECT_TRUE(std::holds_alternative<fix::ExecutionReport>(
        std::get<fix::AnyMessage>(result)));
}
TEST_F(Parser_ExecutionReport, IsValid) {
    auto result = parser_.parse(as_span(msg_), false);
    const auto& er = std::get<fix::ExecutionReport>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(er.header.msg_type, "8");
    EXPECT_EQ(er.header.msg_seq_num, 1u);
    EXPECT_TRUE(er.is_valid());
}

// ===========================================================================
// 5. Parser — Admin Messages
// ===========================================================================

class Parser_AdminMessages : public ::testing::Test {
protected:
    fix::Parser parser_;
};

TEST_F(Parser_AdminMessages, Logon_HeartBtInt) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=73\x01" "35=A\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
        "52=20231025-10:30:00\x01"
        "98=0\x01" "108=30\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& logon = std::get<fix::Logon>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(logon.heart_bt_int, 30u);
    EXPECT_EQ(logon.header.msg_type, "A");
}

TEST_F(Parser_AdminMessages, Heartbeat_NoTestReqId) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=57\x01" "35=0\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=2\x01"
        "52=20231025-10:30:30\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& hb = std::get<fix::Heartbeat>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(hb.header.msg_type, "0");
    EXPECT_TRUE(hb.test_req_id.empty());
}

TEST_F(Parser_AdminMessages, Heartbeat_WithTestReqId) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=70\x01" "35=0\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=3\x01"
        "52=20231025-10:30:35\x01"
        "112=TEST001\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& hb = std::get<fix::Heartbeat>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(hb.test_req_id, "TEST001");
}

TEST_F(Parser_AdminMessages, TestRequest_TestReqId) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=67\x01" "35=1\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=4\x01"
        "52=20231025-10:30:40\x01"
        "112=PING42\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& tr = std::get<fix::TestRequest>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(tr.test_req_id, "PING42");
}

TEST_F(Parser_AdminMessages, ResendRequest_SeqRange) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=72\x01" "35=2\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=5\x01"
        "52=20231025-10:31:00\x01"
        "7=10\x01" "16=20\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& rr = std::get<fix::ResendRequest>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(rr.begin_seq_no, 10u);
    EXPECT_EQ(rr.end_seq_no,   20u);
}

TEST_F(Parser_AdminMessages, SequenceReset_GapFill) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=76\x01" "35=4\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=6\x01"
        "52=20231025-10:31:05\x01"
        "36=15\x01" "123=Y\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& sr = std::get<fix::SequenceReset>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(sr.new_seq_no,    15u);
    EXPECT_EQ(sr.gap_fill_flag, "Y");  // string_view comparison
}

TEST_F(Parser_AdminMessages, SequenceReset_NoGapFill) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=76\x01" "35=4\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=7\x01"
        "52=20231025-10:31:10\x01"
        "36=20\x01" "123=N\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    ASSERT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
    const auto& sr = std::get<fix::SequenceReset>(std::get<fix::AnyMessage>(result));
    EXPECT_EQ(sr.new_seq_no,    20u);
    EXPECT_EQ(sr.gap_fill_flag, "N");  // string_view comparison
}

// ===========================================================================
// 6. Parser — Error Cases
// ===========================================================================

class Parser_ErrorCases : public ::testing::Test {
protected:
    fix::Parser parser_;
};

TEST_F(Parser_ErrorCases, EmptyInput) {
    const std::string empty;
    auto result = parser_.parse(as_span(empty), false);
    EXPECT_TRUE(std::holds_alternative<fix::ParseError>(result));
}

TEST_F(Parser_ErrorCases, TruncatedAfterBeginString) {
    const std::string trunc = "8=FIX.4.2\x01";
    auto result = parser_.parse(as_span(trunc), false);
    EXPECT_TRUE(std::holds_alternative<fix::ParseError>(result));
}

TEST_F(Parser_ErrorCases, TruncatedMidField) {
    const std::string trunc = "8=FIX.4.2\x01" "9=14";
    auto result = parser_.parse(as_span(trunc), false);
    EXPECT_TRUE(std::holds_alternative<fix::ParseError>(result));
}

TEST_F(Parser_ErrorCases, BadChecksum) {
    std::string msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=57\x01" "35=0\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
        "52=20231025-10:30:30\x01"
    );
    // Corrupt last digit of checksum field.
    const std::size_t pos = msg.size() - 2u;
    msg[pos] = (msg[pos] == '0') ? '1' : '0';
    auto result = parser_.parse(as_span(msg), true);
    EXPECT_TRUE(std::holds_alternative<fix::ParseError>(result));
}

TEST_F(Parser_ErrorCases, GoodChecksumPasses) {
    const auto msg = make_msg_with_checksum(
        "8=FIX.4.2\x01" "9=57\x01" "35=0\x01"
        "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
        "52=20231025-10:30:30\x01"
    );
    auto result = parser_.parse(as_span(msg), true);
    EXPECT_TRUE(std::holds_alternative<fix::AnyMessage>(result));
}

TEST_F(Parser_ErrorCases, SingleSohByte) {
    const std::string soh(1, '\x01');
    auto result = parser_.parse(as_span(soh), false);
    EXPECT_TRUE(std::holds_alternative<fix::ParseError>(result));
}

// ===========================================================================
// 7. SPSCRing
// ===========================================================================
// SPSCRing<SlotDataSize, NumSlots>
// Slot has: char data[SlotDataSize], uint32_t size
// commit(uint32_t size) — must pass the number of bytes written.

TEST(SPSCRing, PushPop1000Items) {
    fix::SPSCRing<64, 2048> ring;
    for (int i = 0; i < 1000; ++i) {
        auto* slot = ring.try_claim();
        ASSERT_NE(slot, nullptr);
        slot->data[0] = static_cast<char>(i & 0xFF);
        ring.commit(1);
    }
    for (int i = 0; i < 1000; ++i) {
        const auto* slot = ring.try_peek();
        ASSERT_NE(slot, nullptr);
        EXPECT_EQ(static_cast<unsigned char>(slot->data[0]),
                  static_cast<unsigned char>(i & 0xFF));
        ring.consume();
    }
}

TEST(SPSCRing, FullRingReturnsNullptr) {
    fix::SPSCRing<64, 4> ring;  // 4 slots
    int claimed = 0;
    while (ring.try_claim() != nullptr) {
        ring.commit(0);
        ++claimed;
        ASSERT_LE(claimed, 4) << "Ring never signalled full";
    }
    EXPECT_EQ(ring.try_claim(), nullptr);
}

TEST(SPSCRing, EmptyRingReturnsNullptr) {
    fix::SPSCRing<64, 16> ring;
    EXPECT_EQ(ring.try_peek(), nullptr);
}

TEST(SPSCRing, Wraparound) {
    constexpr int kCap = 8;
    fix::SPSCRing<64, kCap> ring;

    auto fill_drain = [&](char base) {
        for (int i = 0; i < kCap - 1; ++i) {
            auto* slot = ring.try_claim();
            ASSERT_NE(slot, nullptr) << "fill iter " << i;
            slot->data[0] = static_cast<char>(base + i);
            ring.commit(1);
        }
        for (int i = 0; i < kCap - 1; ++i) {
            const auto* slot = ring.try_peek();
            ASSERT_NE(slot, nullptr) << "drain iter " << i;
            EXPECT_EQ(slot->data[0], static_cast<char>(base + i));
            ring.consume();
        }
        EXPECT_EQ(ring.try_peek(), nullptr);
    };

    fill_drain(0);    // first pass — indices wrap at kCap
    fill_drain(100);  // second pass — verifies correct wraparound
}

// ===========================================================================
// 8. SequenceManager
// ===========================================================================

TEST(SequenceManager, SequentialMessages) {
    fix::SequenceManager sm;
    for (uint64_t seq = 1; seq <= 10; ++seq)
        EXPECT_TRUE(sm.validate_inbound(seq)) << "seq=" << seq;
}

TEST(SequenceManager, Gap_DetectedCorrectly) {
    fix::SequenceManager sm;
    EXPECT_TRUE(sm.validate_inbound(1));
    EXPECT_TRUE(sm.validate_inbound(2));
    // Jump to 5 — gap at [3, 5).
    uint64_t gap_begin = 0, gap_end = 0;
    EXPECT_FALSE(sm.validate_inbound(5, &gap_begin, &gap_end));
    EXPECT_EQ(gap_begin, 3u);
    EXPECT_EQ(gap_end,   5u);
}

TEST(SequenceManager, Duplicate_Rejected) {
    fix::SequenceManager sm;
    EXPECT_TRUE(sm.validate_inbound(1));
    EXPECT_TRUE(sm.validate_inbound(2));
    // Resend of seq 2 while expected is 3 → duplicate.
    uint64_t gap_begin = 0, gap_end = 0;
    EXPECT_FALSE(sm.validate_inbound(2, &gap_begin, &gap_end));
    EXPECT_EQ(gap_begin, 2u);  // both equal → duplicate, not gap
    EXPECT_EQ(gap_end,   2u);
}

TEST(SequenceManager, OutboundMonotonic) {
    fix::SequenceManager sm;
    for (int i = 0; i < 100; ++i) {
        const uint64_t seq = sm.get_next_outbound();  // correct method name
        EXPECT_EQ(seq, static_cast<uint64_t>(i + 1));
    }
}

// ===========================================================================
// 9. DispatchTable
// ===========================================================================

TEST(DispatchTable, BeginStringHandlerExists) {
    EXPECT_NE(fix::kDispatchTable[8],  nullptr);
}
TEST(DispatchTable, MsgTypeHandlerExists) {
    EXPECT_NE(fix::kDispatchTable[35], nullptr);
}
TEST(DispatchTable, ClOrdIdHandlerExists) {
    EXPECT_NE(fix::kDispatchTable[11], nullptr);
}
TEST(DispatchTable, SymbolHandlerExists) {
    EXPECT_NE(fix::kDispatchTable[55], nullptr);
}
TEST(DispatchTable, Tag0_NoHandler) {
    EXPECT_EQ(fix::kDispatchTable[0],    nullptr);
}
TEST(DispatchTable, Tag9999_Boundary) {
    // Table has 10000 entries; index 9999 must be accessible without crash.
    EXPECT_EQ(fix::kDispatchTable[9999], nullptr);
}

// ===========================================================================
// 10. Session gap detection + reorder buffer (Enhancement 3)
// ===========================================================================

// Helper: build a minimal NewOrderSingle-like AnyMessage with a given seq_num.
static fix::AnyMessage make_nos(uint64_t seq_num) {
    fix::NewOrderSingle nos{};
    nos.header.msg_seq_num = seq_num;
    nos.cl_ord_id          = "ORD001";
    nos.symbol             = "AAPL";
    nos.side               = '1';
    nos.order_qty          = 100u;
    return fix::AnyMessage{nos};
}

TEST(SessionGapDetection, InOrder_AllDelivered) {
    fix::Session session;
    int delivered = 0;
    fix::SessionCallbacks cb{};
    cb.on_message = [](const fix::AnyMessage&, void* u) noexcept {
        (*static_cast<int*>(u))++;
    };
    cb.user_data = &delivered;
    session.set_callbacks(cb);

    // Deliver seq 1, 2, 3 in order — all must be Delivered.
    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    EXPECT_EQ(session.on_message(make_nos(2)), fix::InboundResult::Delivered);
    EXPECT_EQ(session.on_message(make_nos(3)), fix::InboundResult::Delivered);
    EXPECT_EQ(delivered, 3);
}

TEST(SessionGapDetection, Duplicate_Discarded) {
    fix::Session session;
    int delivered = 0;
    fix::SessionCallbacks cb{};
    cb.on_message = [](const fix::AnyMessage&, void* u) noexcept {
        (*static_cast<int*>(u))++;
    };
    cb.user_data = &delivered;
    session.set_callbacks(cb);

    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    // Re-send seq 1 → Duplicate.
    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Duplicate);
    EXPECT_EQ(delivered, 1);
}

TEST(SessionGapDetection, GapDetected_ResendRequestFired) {
    fix::Session session;
    fix::SessionCallbacks cb{};
    cb.on_resend_request = [](uint64_t b, uint64_t e, void* u) noexcept {
        auto* p = static_cast<std::pair<uint64_t,uint64_t>*>(u);
        p->first = b; p->second = e;
    };
    std::pair<uint64_t,uint64_t> gap{0, 0};
    cb.user_data = &gap;
    session.set_callbacks(cb);

    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    // seq 2 missing — send seq 3.
    const auto r = session.on_message(make_nos(3));
    EXPECT_EQ(r, fix::InboundResult::GapDetected);
    EXPECT_EQ(gap.first,  2u); // ResendRequest [2, 3)
    EXPECT_EQ(gap.second, 3u);
}

TEST(SessionGapDetection, GapFilled_BufferedDelivered) {
    fix::Session session;
    int delivered = 0;
    fix::SessionCallbacks cb{};
    cb.on_message = [](const fix::AnyMessage&, void* u) noexcept {
        (*static_cast<int*>(u))++;
    };
    cb.user_data = &delivered;
    session.set_callbacks(cb);

    // seq 1 ok, seq 3 buffered (gap), seq 2 arrives → gap filled, 2+3 delivered.
    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    EXPECT_EQ(session.on_message(make_nos(3)), fix::InboundResult::GapDetected);
    EXPECT_EQ(delivered, 1); // only 1 delivered so far

    EXPECT_EQ(session.on_message(make_nos(2)), fix::InboundResult::Delivered);
    EXPECT_EQ(delivered, 3); // 2 delivered, then 3 drained from buffer
}

TEST(SessionGapDetection, MultipleOutOfOrder_ThenFill) {
    fix::Session session;
    int delivered = 0;
    fix::SessionCallbacks cb{};
    cb.on_message = [](const fix::AnyMessage&, void* u) noexcept {
        (*static_cast<int*>(u))++;
    };
    cb.user_data = &delivered;
    session.set_callbacks(cb);

    // Send 1, 4, 3, 2 — gap detected at 4, buffered at 3, filled when 2 arrives.
    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    EXPECT_EQ(session.on_message(make_nos(4)), fix::InboundResult::GapDetected);
    EXPECT_EQ(session.on_message(make_nos(3)), fix::InboundResult::Buffered);
    EXPECT_EQ(delivered, 1);

    // Fill the gap with seq 2 — should drain 2, 3, 4 in order.
    EXPECT_EQ(session.on_message(make_nos(2)), fix::InboundResult::Delivered);
    EXPECT_EQ(delivered, 4);
}

TEST(SessionGapDetection, SequenceReset_GapFill_ClearsBuffer) {
    fix::Session session;
    int delivered = 0;
    fix::SessionCallbacks cb{};
    cb.on_message = [](const fix::AnyMessage&, void* u) noexcept {
        (*static_cast<int*>(u))++;
    };
    cb.user_data = &delivered;
    session.set_callbacks(cb);

    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    EXPECT_EQ(session.on_message(make_nos(3)), fix::InboundResult::GapDetected);

    // SequenceReset GapFill to seq 5 — advances counter, clears buffer.
    session.on_sequence_reset(5u, /*gap_fill=*/true);
    EXPECT_EQ(session.on_message(make_nos(5)), fix::InboundResult::Delivered);
    EXPECT_EQ(delivered, 2); // seq 1 + seq 5
}

TEST(SessionGapDetection, SequenceReset_Full_ResetsCounters) {
    fix::Session session;
    int delivered = 0;
    fix::SessionCallbacks cb{};
    cb.on_message = [](const fix::AnyMessage&, void* u) noexcept {
        (*static_cast<int*>(u))++;
    };
    cb.user_data = &delivered;
    session.set_callbacks(cb);

    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    EXPECT_EQ(session.on_message(make_nos(2)), fix::InboundResult::Delivered);

    // Full reset: both inbound and outbound restart at 1.
    session.on_sequence_reset(1u, /*gap_fill=*/false);
    EXPECT_EQ(session.on_message(make_nos(1)), fix::InboundResult::Delivered);
    EXPECT_EQ(delivered, 3);
}

// ===========================================================================
// 11. TcpFramer — TCP message boundary detection (Enhancement: tcp_framer.hpp)
// ===========================================================================

// Helper: compute FIX checksum and append "10=NNN\x01".
static std::string make_framed_msg(std::string_view body) {
    uint32_t cs = 0;
    for (unsigned char c : body) cs += c;
    cs %= 256u;
    char trailer[16];
    std::snprintf(trailer, sizeof(trailer), "10=%03u\x01", cs);
    return std::string(body) + trailer;
}

static const std::string kFramedNOS = make_framed_msg(
    "8=FIX.4.2\x01" "9=108\x01" "35=D\x01"
    "49=SENDER\x01" "56=TARGET\x01" "34=1\x01"
    "52=20231025-10:30:00\x01"
    "11=ORDER001\x01" "21=1\x01" "55=AAPL\x01"
    "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01" "59=0\x01"
);

TEST(TcpFramer, SingleMessage_ExactPush) {
    fix::TcpFramer framer;
    framer.push(kFramedNOS.data(), kFramedNOS.size());
    const auto msg = framer.next_message();
    EXPECT_FALSE(msg.empty());
    EXPECT_EQ(msg.size(), kFramedNOS.size());
    EXPECT_TRUE(framer.next_message().empty()); // no second message
}

TEST(TcpFramer, PartialMessage_NeedsMoreData) {
    fix::TcpFramer framer;
    // Push only the first half.
    framer.push(kFramedNOS.data(), kFramedNOS.size() / 2);
    EXPECT_TRUE(framer.next_message().empty());
}

TEST(TcpFramer, MessageSplitAcrossTwoPushes) {
    fix::TcpFramer framer;
    const std::size_t half = kFramedNOS.size() / 2;
    framer.push(kFramedNOS.data(), half);
    EXPECT_TRUE(framer.next_message().empty());
    framer.push(kFramedNOS.data() + half, kFramedNOS.size() - half);
    const auto msg = framer.next_message();
    EXPECT_FALSE(msg.empty());
    EXPECT_EQ(msg.size(), kFramedNOS.size());
}

TEST(TcpFramer, TwoMessages_InOnePush) {
    fix::TcpFramer framer;
    const std::string two = kFramedNOS + kFramedNOS;
    framer.push(two.data(), two.size());
    const auto m1 = framer.next_message();
    const auto m2 = framer.next_message();
    EXPECT_FALSE(m1.empty());
    EXPECT_FALSE(m2.empty());
    EXPECT_EQ(m1.size(), kFramedNOS.size());
    EXPECT_EQ(m2.size(), kFramedNOS.size());
}

TEST(TcpFramer, ByteByBytePush) {
    fix::TcpFramer framer;
    for (std::size_t i = 0; i < kFramedNOS.size(); ++i) {
        framer.push(kFramedNOS.data() + i, 1u);
        if (i + 1 < kFramedNOS.size()) {
            EXPECT_TRUE(framer.next_message().empty()) << "at byte " << i;
        }
    }
    const auto msg = framer.next_message();
    EXPECT_FALSE(msg.empty());
    EXPECT_EQ(msg.size(), kFramedNOS.size());
}

TEST(TcpFramer, Empty_ReturnsEmpty) {
    fix::TcpFramer framer;
    EXPECT_TRUE(framer.next_message().empty());
    EXPECT_TRUE(framer.empty());
}
