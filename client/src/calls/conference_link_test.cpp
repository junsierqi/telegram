#include "calls/conference_link.h"

#include <iostream>
#include <stdexcept>
#include <vector>

int main() {
    try {
        namespace calls = telegram_like::client::calls;
        const calls::ConferenceInvitation invitation{
            "conference_0123456789abcdef0123456789abcdef", "Abcdefghijklmnopqrstuvwxyz0123456789_-ABCDE",
        };
        const auto link = calls::conference_invitation_url(invitation);
        if (!link) {
            throw std::runtime_error("A valid conference invitation could not be shared");
        }
        const auto parsed = calls::parse_conference_invitation(*link);
        if (!parsed || parsed->conference_id != invitation.conference_id || parsed->token != invitation.token) {
            throw std::runtime_error("The shared invitation did not round trip");
        }
        const auto upper = "TELEGRAM-LIKE://CALL/" + invitation.conference_id + "?token=" + invitation.token;
        if (!calls::parse_conference_invitation(upper)) {
            throw std::runtime_error("URI scheme and host casing changed invitation identity");
        }
        const std::vector<std::string> invalid{
            "https://t.me/call/" + invitation.conference_id + "?token=" + invitation.token,
            "telegram-like://call@other/" + invitation.conference_id + "?token=" + invitation.token,
            *link + "&token=other", *link + "#fragment", *link + "/", *link + std::string(1, '\0'),
            "telegram-like://call/../" + invitation.conference_id + "?token=" + invitation.token,
            "telegram-like://call/" + invitation.conference_id + "?token=%41" + invitation.token.substr(1),
            "telegram-like://call/" + invitation.conference_id + "?token=" + invitation.token.substr(1),
        };
        for (const auto& value : invalid) {
            if (calls::parse_conference_invitation(value)) {
                throw std::runtime_error("An ambiguous or malformed invitation was accepted");
            }
        }
        std::cout << "[ok] portable conference links, exact credentials and URI boundary checks\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
