#include "calls/call_transition.h"

#include "backend/chat_backend.h"

namespace telegram_like::client::calls {
namespace {

bool terminal(const std::string& state) {
    return state == "ended" || state == "canceled" || state == "declined" || state == "missed";
}

} // namespace

CallReplacementResult finish_call_for_replacement(backend::ChatBackend& provider, const CallReplacement& call) {
    CallReplacementResult result;
    const auto actor = provider.user_id();
    const auto valid_session = [&] {
        return !call.session_id.empty() && provider.session_id() == call.session_id
            && !actor.empty() && provider.user_id() == actor;
    };
    const auto fail = [&](const std::string& code, const std::string& message = {}) {
        result.error_code = code;
        result.error_message = message;
        return result;
    };
    if (!valid_session()) {
        return fail("invalid_session");
    }
    if (call.call_id.empty() && call.request_id.empty()) {
        result.ok = true;
        return result;
    }
    auto state = call.call_id.empty() ? provider.get_call_request(call.request_id) : provider.get_call(call.call_id);
    if (!valid_session()) {
        return fail("invalid_session");
    }
    if (!state.ok) {
        if (call.call_id.empty() && state.error_code == "unknown_call") {
            return fail("call_transition_pending", "The current call is still starting. Try again.");
        }
        return fail(state.error_code, state.error_message);
    }
    result.call_id = state.call_id;
    if (result.call_id.empty() || (state.caller_user_id != actor && state.callee_user_id != actor)) {
        return fail("bad_response");
    }
    if (terminal(state.state)) {
        result.ok = true;
        return result;
    }
    const bool incoming = state.state == "ringing" && state.callee_user_id == actor;
    if (!incoming && state.session_ownership_known && !state.owned_here) {
        return fail("call_participant_denied");
    }
    if (state.state != "ringing" && state.state != "accepted") {
        return fail("bad_response");
    }
    state = incoming ? provider.call_decline(result.call_id) : provider.call_end(result.call_id);
    if (!valid_session()) {
        return fail("invalid_session");
    }
    if (state.ok && state.call_id == result.call_id && terminal(state.state)) {
        result.ok = true;
        return result;
    }
    if (state.ok) {
        return fail("bad_response");
    }
    const auto observed = provider.get_call(result.call_id);
    if (!valid_session()) {
        return fail("invalid_session");
    }
    if (observed.ok && observed.call_id == result.call_id && terminal(observed.state)) {
        result.ok = true;
        return result;
    }
    return fail(state.error_code, state.error_message);
}

} // namespace telegram_like::client::calls
