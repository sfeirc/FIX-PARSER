#pragma once
#include <concepts>
#include <cstdint>
#include <string_view>

namespace fix {

// FIXMessage concept: requires a compile-time MsgType string, a compile-time
// admin flag, a runtime validity check, and a readable seq_num field via header.
// No virtual calls — all dispatch is static.
template <typename T>
concept FIXMessage = requires(const T& m) {
    { T::kMsgType }    -> std::convertible_to<std::string_view>;
    { T::kIsAdmin }    -> std::convertible_to<bool>;
    { m.is_valid() }   -> std::same_as<bool>;
    { m.header.msg_seq_num } -> std::convertible_to<uint64_t>;
};

// Narrows FIXMessage to session-level (admin) messages.
template <typename T>
concept AdminMessage = FIXMessage<T> && T::kIsAdmin;

// Narrows FIXMessage to application-level messages.
template <typename T>
concept AppMessage = FIXMessage<T> && !T::kIsAdmin;

} // namespace fix
