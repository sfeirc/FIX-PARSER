#pragma once

// dispatch_table.hpp — Constexpr O(1) FIX tag → handler dispatch table.
//
// Zero heap allocations. All handlers are stateless function pointers
// (no captures) initialized at compile time via make_dispatch_table().
//
// Compiler support: clang-17, gcc-12 — C++20, -O3 -march=native

#include "fix/parse_context.hpp"
#include "fix/field.hpp"
#include <array>
#include <cstdint>
#include <string_view>

namespace fix {

// Stateless handler: tag value → writes into ParseContext.
using TagHandler = void(*)(std::string_view value, fix::ParseContext& ctx) noexcept;

static constexpr uint32_t kDispatchTableSize = 10000u;

// ---------------------------------------------------------------------------
// make_dispatch_table()
//
// Returns a std::array<TagHandler, 10000> where each non-null slot contains
// the appropriate handler for that FIX tag number.  All unhandled slots are
// left as nullptr so the caller can do a single null-check and skip.
// ---------------------------------------------------------------------------
[[nodiscard]] constexpr std::array<TagHandler, kDispatchTableSize>
make_dispatch_table() noexcept {
    std::array<TagHandler, kDispatchTableSize> t{};  // zero-init → all nullptr

    // --- Tag 6 : avg_price (raw decimal string, zero-copy) -----------------
    t[6] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.avg_price = v;
    };

    // --- Tag 7 : begin_seq_no (uint32) -------------------------------------
    t[7] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.begin_seq_no = fix::parse_uint32(v);
    };

    // --- Tag 8 : begin_string (string) -------------------------------------
    t[8] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.header.begin_string = v;
    };

    // --- Tag 9 : body_length (uint32) --------------------------------------
    t[9] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.header.body_length = fix::parse_uint32(v);
    };

    // --- Tag 10 : checksum (string — verified separately) ------------------
    t[10] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.trailer.checksum = fix::parse_uint32(v);
    };

    // --- Tag 11 : cl_ord_id (string) ---------------------------------------
    t[11] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.cl_ord_id = v;
    };

    // --- Tag 14 : cum_qty (uint32) -----------------------------------------
    t[14] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.cum_qty = fix::parse_uint32(v);
    };

    // --- Tag 16 : end_seq_no (uint32) --------------------------------------
    t[16] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.end_seq_no = fix::parse_uint32(v);
    };

    // --- Tag 17 : exec_id (string) -----------------------------------------
    t[17] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.exec_id = v;
    };

    // --- Tag 21 : handl_inst (char) ----------------------------------------
    t[21] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.handl_inst = v.empty() ? '\x00' : v[0];
    };

    // --- Tag 31 : last_price (raw decimal string, zero-copy) ---------------
    t[31] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.last_price = v;
    };

    // --- Tag 32 : last_qty (uint32) ----------------------------------------
    t[32] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.last_qty = fix::parse_uint32(v);
    };

    // --- Tag 34 : msg_seq_num (uint32) -------------------------------------
    t[34] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.header.msg_seq_num = fix::parse_uint32(v);
    };

    // --- Tag 35 : msg_type (char + string_view) ----------------------------
    t[35] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.msg_type_char        = v.empty() ? '\0' : v[0];
        ctx.header.msg_type      = v;
    };

    // --- Tag 36 : new_seq_no (uint32) --------------------------------------
    t[36] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.new_seq_no = fix::parse_uint32(v);
    };

    // --- Tag 37 : order_id (string) ----------------------------------------
    t[37] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.order_id = v;
    };

    // --- Tag 38 : order_qty (uint32) ---------------------------------------
    t[38] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.order_qty = fix::parse_uint32(v);
    };

    // --- Tag 39 : ord_status (char) ----------------------------------------
    t[39] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.ord_status = v.empty() ? '\0' : v[0];
    };

    // --- Tag 40 : ord_type (char) ------------------------------------------
    t[40] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.ord_type = v.empty() ? '\0' : v[0];
    };

    // --- Tag 41 : orig_cl_ord_id (string) ----------------------------------
    t[41] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.orig_cl_ord_id = v;
    };

    // --- Tag 44 : price (raw decimal string, zero-copy) --------------------
    t[44] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.price = v;
    };

    // --- Tag 49 : sender_comp_id (string) ----------------------------------
    t[49] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.header.sender_comp_id = v;
    };

    // --- Tag 52 : sending_time (string) ------------------------------------
    t[52] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.header.sending_time = v;
    };

    // --- Tag 54 : side (char) ----------------------------------------------
    t[54] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.side = v.empty() ? '\0' : v[0];
    };

    // --- Tag 55 : symbol (string) ------------------------------------------
    t[55] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.symbol = v;
    };

    // --- Tag 56 : target_comp_id (string) ----------------------------------
    t[56] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.header.target_comp_id = v;
    };

    // --- Tag 59 : time_in_force (char) -------------------------------------
    t[59] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.time_in_force = v.empty() ? '\0' : v[0];
    };

    // --- Tag 98 : encrypt_method (uint32) ----------------------------------
    t[98] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.encrypt_method = fix::parse_uint32(v);
    };

    // --- Tag 108 : heart_bt_int (uint32) -----------------------------------
    t[108] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.heart_bt_int = fix::parse_uint32(v);
    };

    // --- Tag 112 : test_req_id (string) ------------------------------------
    t[112] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.test_req_id = v;
    };

    // --- Tag 58 : text (string, e.g. Logout reason) ------------------------
    t[58] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.text = v;
    };

    // --- Tag 123 : gap_fill_flag ('Y'/'N', kept as string_view) -----------
    t[123] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.gap_fill_flag = v;
    };

    // --- Tag 141 : reset_seq_num_flag ('Y'/'N', kept as string_view) ------
    t[141] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.reset_seq_num_flag = v;
    };

    // --- Tag 150 : exec_type (char) ----------------------------------------
    t[150] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.exec_type = v.empty() ? '\0' : v[0];
    };

    // --- Tag 151 : leaves_qty (uint32) -------------------------------------
    t[151] = [](std::string_view v, fix::ParseContext& ctx) noexcept {
        ctx.leaves_qty = fix::parse_uint32(v);
    };

    return t;
}

// Inline constexpr table — initialized once at compile time, lives in .rodata.
inline constexpr std::array<TagHandler, kDispatchTableSize>
    kDispatchTable = make_dispatch_table();

} // namespace fix
