#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace telegram_like::client::calls {

// A completed call action supplied by the service, separate from ordinary text.
struct CallMessage {
    std::string call_id;
    std::string kind;
    std::string outcome;
    long long duration_ms{0};

    bool operator==(const CallMessage&) const = default;
};

inline constexpr long long max_call_duration_ms = 9'007'199'254'740'991LL;

[[nodiscard]] inline bool valid_call_message(const CallMessage& value) {
    const bool valid_id = !value.call_id.empty() && value.call_id.size() <= 128 &&
                          std::all_of(value.call_id.begin(), value.call_id.end(), [](unsigned char ch) {
                              return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                                     ch == '_' || ch == '-';
                          });
    const bool terminal = value.outcome == "ended" || value.outcome == "declined" || value.outcome == "canceled" ||
                          value.outcome == "missed";
    return valid_id && (value.kind == "audio" || value.kind == "video") && terminal && value.duration_ms >= 0 &&
           value.duration_ms <= max_call_duration_ms && (value.outcome == "ended" || value.duration_ms == 0);
}

[[nodiscard]] inline std::optional<CallMessage> normalized_call_message(std::optional<CallMessage> value) {
    return value && valid_call_message(*value) ? std::move(value) : std::nullopt;
}

} // namespace telegram_like::client::calls
