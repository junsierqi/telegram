#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace telegram_like::client::calls {

struct ConferenceInvitation {
    std::string conference_id;
    std::string token;
};

inline bool valid_conference_invitation(const ConferenceInvitation& invitation) {
    constexpr std::string_view prefix = "conference_";
    const auto& id = invitation.conference_id;
    return id.starts_with(prefix) && id.size() == prefix.size() + 32
        && std::all_of(id.begin() + prefix.size(), id.end(), [](unsigned char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        })
        && invitation.token.size() == 43
        && std::all_of(invitation.token.begin(), invitation.token.end(), [](unsigned char value) {
            return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z')
                || (value >= '0' && value <= '9') || value == '_' || value == '-';
        });
}

inline std::optional<std::string> conference_invitation_url(const ConferenceInvitation& invitation) {
    if (!valid_conference_invitation(invitation)) {
        return std::nullopt;
    }
    return "telegram-like://call/" + invitation.conference_id + "?token=" + invitation.token;
}

inline std::optional<ConferenceInvitation> parse_conference_invitation(std::string_view url) {
    constexpr std::string_view prefix = "telegram-like://call/";
    if (url.size() < prefix.size() || !std::equal(prefix.begin(), prefix.end(), url.begin(),
            [](unsigned char expected, unsigned char actual) {
                return expected == actual || (actual >= 'A' && actual <= 'Z' && expected == actual + ('a' - 'A'));
            })) {
        return std::nullopt;
    }
    url.remove_prefix(prefix.size());
    const auto query = url.find("?token=");
    if (query == std::string_view::npos) {
        return std::nullopt;
    }
    ConferenceInvitation invitation{std::string(url.substr(0, query)), std::string(url.substr(query + 7))};
    if (!valid_conference_invitation(invitation)) {
        return std::nullopt;
    }
    return invitation;
}

} // namespace telegram_like::client::calls
