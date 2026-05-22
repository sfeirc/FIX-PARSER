#include "fix/session.hpp"
#include "fix/message.hpp"

// All Session methods are defined inline in session.hpp.
// This translation unit is a compilation smoke-test and instantiation anchor.

static_assert(sizeof(fix::Session) > 0,     "fix::Session must be a complete type");
static_assert(sizeof(fix::AnyMessage) > 0,  "fix::AnyMessage must be a complete type");

namespace fix {
namespace {

// Force instantiation of on_message_received for every concrete message type.
// A link error here means a handle_message overload is missing.
[[maybe_unused]] void instantiation_check() noexcept {
    Session s;
    SessionCallbacks cb{};
    s.set_callbacks(cb);

    s.on_message_received(AnyMessage{Logon{}});
    s.on_message_received(AnyMessage{Logout{}});
    s.on_message_received(AnyMessage{Heartbeat{}});
    s.on_message_received(AnyMessage{TestRequest{}});
    s.on_message_received(AnyMessage{ResendRequest{}});
    s.on_message_received(AnyMessage{SequenceReset{}});
    s.on_message_received(AnyMessage{NewOrderSingle{}});
    s.on_message_received(AnyMessage{ExecutionReport{}});
    s.on_message_received(AnyMessage{OrderCancelRequest{}});

    s.on_heartbeat_tick();
    s.initiate_logon();
    s.initiate_logout();
    (void)s.state();
    (void)s.is_active();
}

} // anonymous namespace
} // namespace fix
