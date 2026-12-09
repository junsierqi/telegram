#include "transport/message_mentions.h"
#include "transport/control_plane_client.h"
#include "chat/chat_store.h"

#include <iostream>
#include <stdexcept>

namespace {
namespace transport = telegram_like::client::transport;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

std::optional<telegram_like::client::backend::MessageMentionsResult> decode(std::string input) {
    transport::JsonValue root;
    require(transport::JsonParser(input).parse(root) && root.is_object(), "fixture JSON invalid");
    return transport::read_message_mentions_update(*root.as_object(), "sid", "owner");
}
} // namespace

void service(int argc, char** argv) {
    require(argc == 4 || argc == 5, "Expected host, port, owned group and optional reply fault");
    const std::string fault = argc == 5 ? argv[4] : "basic";
    transport::ControlPlaneClient sender;
    transport::ControlPlaneClient reader;
    const auto port = static_cast<unsigned short>(std::stoi(argv[2]));
    require(sender.connect(argv[1], port) && sender.login("alice", "alice_pw", "mentions-sdk-sender").ok,
            "Sender login failed");
    require(reader.connect(argv[1], port) && reader.login("bob", "bob_pw", "mentions-sdk-reader").ok,
            "Reader login failed");
    const std::string cid = argv[3];
    const auto sent = sender.send_message(cid, "SDK @bob");
    require(sent.ok, "Real SDK mention send failed");
    telegram_like::client::chat::ChatStore store;
    store.set_account_scope("owned-sdk/bob");
    store.set_current_user(reader.user_id());
    const auto sync = reader.conversation_sync();
    require(sync.ok, "Real SDK sync failed");
    store.apply_sync(sync);
    const auto item = [&]() -> const auto& {
        for (const auto& peer : store.conversation_view()) {
            if (peer.conversation_id == cid) {
                for (const auto& row : peer.messages) {
                    if (row.message_id == sent.message_id) {
                        return row;
                    }
                }
            }
        }
        throw std::runtime_error("Real synced mention missing");
    };
    require(item().mention_status && item().mention_status->unread, "Incoming typed mention missing");
    require(reader.mark_read(cid, sent.message_id).ok, "Ordinary read failed");
    const auto read = reader.mark_message_mentions_read(cid, {sent.message_id});
    if (fault == "basic") {
        require(read.ok && read.messages.size() == 1 && !read.messages.front().status.unread,
                "Real typed mention receipt failed");
        require(store.apply_message_mentions(read) && !item().mention_status->unread,
                "Actual receipt did not settle canonical state");
    } else {
        require(!read.ok && read.error_code == (fault == "drop" ? "transport_error" : "bad_response"),
                "Malformed or uncertain receipt was accepted");
        require(!store.apply_message_mentions(read) && item().mention_status->unread,
                "Rejected receipt changed the canonical row");
    }
    const auto again = reader.mark_message_mentions_read(cid, {sent.message_id});
    require(again.ok && store.apply_message_mentions(again) && !item().mention_status->unread,
            "Real receipt retry did not settle");
    if (read.ok) {
        require(again.state.version == read.state.version, "Real retry changed version");
    }
    reader.disconnect();
    sender.disconnect();
    std::cout << "real mention SDK send/sync/inbox/read/retry ok " << fault << '\n';
}

int main(int argc, char** argv) {
    try {
        if (argc > 1) {
            service(argc, argv);
            return 0;
        }
        const std::string valid = R"({"type":"conversation_mentions_updated","session_id":"sid","payload":{"conversation_id":"cid","mention_state":{"conversation_id":"cid","user_id":"owner","unread_count":1,"pinned_unread_count":0,"version":3},"messages":[{"message_id":"mid","mention_status":{"user_id":"owner","mentioned":true,"unread":true,"pinned":false,"version":3}}]}})";
        require(decode(valid).has_value(), "valid private event rejected");
        for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>> {
                {"\"sid\"", "\"retired\""}, {"\"owner\"", "\"foreign\""},
                {"\"unread_count\":1", "\"unread_count\":true"},
                {"\"pinned_unread_count\":0", "\"pinned_unread_count\":2"},
                {"\"mentioned\":true", "\"mentioned\":false"},
                {"\"unread\":true", "\"unread\":1"},
                {"\"version\":3", "\"version\":3.5"},
            }) {
            auto malformed = valid;
            const auto index = malformed.find(from);
            require(index != std::string::npos, "fixture replacement missing");
            malformed.replace(index, from.size(), to);
            require(!decode(malformed), "malformed event accepted");
        }
        std::cout << "message mention transport codec tests ok\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
