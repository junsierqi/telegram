#pragma once

#include "backend/backend_models.h"

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::calls {

struct CallReplacement {
    std::string call_id;
    std::string request_id;
    std::string session_id;
};

struct CallReplacementResult : backend::AckResult {
    std::string call_id;
};

// End/decline only the current login's old call before opening another call.
// A lost end acknowledgement is recovered by reading authoritative terminal state.
CallReplacementResult finish_call_for_replacement(backend::ChatBackend& provider, const CallReplacement& call);

backend::AckResult finish_conference_invitation_for_replacement(
    backend::ChatBackend& provider, const std::string& invitation_id, const std::string& session_id);

struct ConferenceReplacement {
    std::string conference_id;
    std::string invitation_token;
    std::string session_id;
};

struct ConferenceReplacementResult : backend::AckResult {
    backend::ConferenceResult recovered;
};

ConferenceReplacementResult finish_conference_for_replacement(
    backend::ChatBackend& provider, const ConferenceReplacement& call);

} // namespace telegram_like::client::calls
