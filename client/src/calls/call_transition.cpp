#include "calls/call_transition.h"

#include "backend/chat_backend.h"

#include <algorithm>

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

backend::AckResult finish_conference_invitation_for_replacement(
        backend::ChatBackend& provider, const std::string& invitation_id, const std::string& session_id) {
    const auto actor = provider.user_id();
    const auto valid_session = [&] {
        return !session_id.empty() && provider.session_id() == session_id
            && !actor.empty() && provider.user_id() == actor;
    };
    if (!valid_session()) {
        return {false, "invalid_session", {}};
    }
    if (invitation_id.empty()) {
        return {false, "invalid_input_payload", {}};
    }
    const auto declined = provider.decline_conference_invitation(invitation_id, "declined");
    if (!valid_session()) {
        return {false, "invalid_session", {}};
    }
    const auto terminal = [&](const backend::ConferenceCallInvitation& state) {
        return state.ok && state.invitation_id == invitation_id && state.callee_user_id == actor
            && (state.state == "declined" || state.state == "missed" || state.state == "canceled"
                || (state.state == "accepted" && !state.accepted_here));
    };
    if (terminal(declined)) {
        return {true, {}, {}};
    }
    const auto observed = provider.get_conference_invitation(invitation_id);
    if (!valid_session()) {
        return {false, "invalid_session", {}};
    }
    if (terminal(observed)) {
        return {true, {}, {}};
    }
    if (observed.ok && observed.state == "accepted" && observed.accepted_here) {
        return {false, "call_transition_pending", "The current call is still connecting. Try again."};
    }
    return {false, declined.error_code.empty() ? "bad_response" : declined.error_code,
        "Could not decline the current call. Try again."};
}

ConferenceReplacementResult finish_conference_for_replacement(
        backend::ChatBackend& provider, const ConferenceReplacement& call) {
    ConferenceReplacementResult result;
    const auto actor = provider.user_id();
    const auto valid_session = [&] {
        return !call.session_id.empty() && provider.session_id() == call.session_id
            && !actor.empty() && provider.user_id() == actor;
    };
    if (!valid_session()) {
        result.error_code = "invalid_session";
        return result;
    }
    if (call.conference_id.empty()) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto left = provider.leave_conference(call.conference_id);
    if (!valid_session()) {
        result.error_code = "invalid_session";
        return result;
    }
    if (left.ok && left.conference_id == call.conference_id && (!left.membership_known || !left.member_here)) {
        result.ok = true;
        return result;
    }
    const auto membership = provider.get_conference_membership(call.conference_id);
    if (!valid_session()) {
        result.error_code = "invalid_session";
        return result;
    }
    if (membership.ok && !membership.member_here) {
        result.ok = true;
        return result;
    }
    if (membership.error_code == "unsupported_provider" || membership.error_code == "unsupported_message_type"
            || membership.error_code == "unknown_message_type") {
        const auto observed = provider.get_conference(call.conference_id);
        if (!valid_session()) {
            result.error_code = "invalid_session";
            return result;
        }
        const bool absent = std::none_of(observed.participants.begin(), observed.participants.end(),
            [&](const auto& member) { return member.user_id == actor; });
        if (observed.ok && (observed.ended || absent || (observed.membership_known && !observed.member_here))) {
            result.ok = true;
            return result;
        }
    }
    // Explicit leave clears the old local claims. Restore a usable view when
    // the service did not confirm departure; never continue to the new call.
    result.recovered = provider.join_conference(call.conference_id, call.invitation_token);
    if (!valid_session()) {
        result.recovered = {};
        result.error_code = "invalid_session";
        return result;
    }
    result.error_code = left.error_code.empty() ? "bad_response" : left.error_code;
    result.error_message = left.error_message.empty()
        ? "Could not leave the current call. Try again." : left.error_message;
    return result;
}

} // namespace telegram_like::client::calls
