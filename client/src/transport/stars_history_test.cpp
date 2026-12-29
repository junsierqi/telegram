#include "transport/control_plane_client.h"
#include "shared/protocol/errors.h"
#include "shared/protocol/message_types.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main(int argc, char** argv) {
    using namespace telegram_like::client;
    using Filter = backend::StarsHistoryFilter;
    try {
        require(argc == 4, "Expected owned host, port and scenario");
        const auto mode = std::string(argv[3]);
        transport::ControlPlaneClient client;
        client.set_timeout_ms(5000);
        require(client.connect(argv[1], static_cast<unsigned short>(std::stoul(argv[2]))),
                "Owned service connection failed");
        const auto login = client.login("alice", "alice_pw", "stars-sdk-fixture");
        if (!login.ok) {
            throw std::runtime_error("Owned account login failed: " + login.error_code);
        }
        backend::StarsHistoryRequest request;
        request.limit = mode == "duplicate-id" ? 2 : 1;
        auto first = client.stars_history_get(request);
        if (mode != "happy" && mode != "wrong-receipt") {
            require(!first.ok && first.error_code == "bad_response", "Malformed history reply accepted");
            std::cout << "[ok] actual Stars SDK rejected " << mode << '\n';
            return 0;
        }
        require(first.ok && first.user_id == login.user_id && first.entries.size() == 1,
                "Owner history page unavailable");
        require(first.entries.front().whole == (std::numeric_limits<std::int64_t>::min)()
                    && first.entries.front().nano == 1 && !first.entries.front().incoming,
                "Exact negative floor amount changed");
        require(!first.next_cursor.empty() && !first.all_loaded, "Expected real continuation");
        const auto receipt = client.stars_receipt_get("stored-max");
        if (mode == "wrong-receipt") {
            require(!receipt.ok && receipt.error_code == "bad_response", "Wrong receipt binding accepted");
            std::cout << "[ok] actual Stars SDK rejected wrong receipt\n";
            return 0;
        }
        require(receipt.ok && receipt.entry && receipt.id == "stored-max"
                    && receipt.entry->whole == (std::numeric_limits<std::int64_t>::max)()
                    && receipt.entry->nano == 999999999,
                "Exact maximum receipt amount changed");
        request.cursor = first.next_cursor;
        const auto second = client.stars_history_get(request);
        require(second.ok && second.entries.size() == 1
                    && second.entries.front().whole == (std::numeric_limits<std::int64_t>::max)(),
                "Second exact history page unavailable");
        request.cursor.clear();
        request.filter = Filter::Incoming;
        request.limit = 100;
        const auto incoming = client.stars_history_get(request);
        require(incoming.ok && incoming.all_loaded && incoming.entries.size() == 63,
                "Incoming filter page unavailable");
        for (const auto& entry : incoming.entries) {
            require(entry.incoming, "Outgoing entry in incoming history");
        }
        const auto missing = client.stars_receipt_get("other-owner-or-missing");
        require(missing.ok && !missing.entry, "Absent private receipt disclosed data");
        request.limit = 0;
        require(client.stars_history_get(request).error_code == "invalid_input_payload",
                "Invalid page limit accepted");
        namespace protocol = telegram_like::shared::protocol;
        static_assert(static_cast<unsigned>(protocol::MessageType::kConversationCallsChanged) == 66);
        require(protocol::to_string(protocol::MessageType::kStarsHistoryRequest) == "stars_history_request"
                    && protocol::to_wire(protocol::ErrorCode::kStarsHistoryCursorExpired)
                        == "stars_history_cursor_expired"
                    && protocol::error_code_from_wire("stars_history_unavailable")
                        == protocol::ErrorCode::kStarsHistoryUnavailable,
                "Shared protocol mapping changed");
        std::cout << "[ok] real Qt-free Stars owner pages/receipt/filter/exact64/shared protocol\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Stars SDK check failed: " << error.what() << '\n';
        return 1;
    }
}
