#include "transport/control_plane_client.h"
#include "transport/business_bot_codec.h"
#include "chat/chat_store.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 3, "Expected owned port and JSON scenario file");
        namespace backend = telegram_like::client::backend;
        namespace transport = telegram_like::client::transport;
        namespace chat = telegram_like::client::chat;
        std::ifstream file(argv[2], std::ios::binary);
        require(bool(file), "Owned scenario input is missing");
        const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        transport::JsonValue document;
        require(transport::JsonParser(data).parse(document) && document.is_object(), "Invalid scenario JSON");
        const auto& input = *document.as_object();
        const auto text = [&](const char* key) { return transport::string_or_empty(input, key); };
        const auto number = [&](const char* key, long long fallback = 0) {
            return transport::read_nonnegative_integer(input, key).value_or(fallback);
        };
        const auto mode = text("mode");
        const auto expected_error = text("expected_error");
        const auto username = text("username").empty() ? "studio" : text("username");
        transport::ControlPlaneClient client;
        const auto port = std::stoi(argv[1]);
        require(port > 0 && port < 65536 && client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login(username, username + "_pw", "bot-execution-sdk-" + username + '-' + mode).ok,
            "Actual fixture account login failed");
        if (mode == "set-username") {
            const backend::BusinessBotUsernameRequest request{
                text("owner_user_id"), text("connection_id"), text("public_username")};
            const auto result = client.business_bot_set_username(request);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.owner_user_id.empty() && result.connection_id.empty()
                    && result.configuration_revision == 0 && result.execution_permissions == 0 && !result.changed,
                    "Username failure retained partial owner data");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.owner_user_id == request.owner_user_id && result.connection_id == request.connection_id
                    && (result.execution_permissions & 256) && result.changed == bool(number("expected_changed", 1)),
                    "Actual global Bot username result differs");
            }
        } else if (mode == "peer-username") {
            const auto result = client.peer_profile_details(text("conversation_id"));
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && !result.username,
                    "Failed peer username retained partial data");
            } else {
                require(result.ok && result.username.has_value() == bool(number("expected_has_username", 1))
                    && (!result.username || *result.username == text("expected_username")),
                    "Actual canonical peer username differs");
            }
        } else if (mode == "set-photo" || mode == "set-public-photo") {
            std::string png_bytes;
            if (!text("png_file").empty()) {
                std::ifstream image(text("png_file"), std::ios::binary);
                require(bool(image), "Owned PNG fixture missing");
                png_bytes.assign(std::istreambuf_iterator<char>(image), std::istreambuf_iterator<char>());
            }
            const backend::BusinessBotPhotoRequest request{
                text("owner_user_id"), text("connection_id"), png_bytes, mode == "set-public-photo"};
            const auto result = client.business_bot_set_photo(request);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.owner_user_id.empty() && result.connection_id.empty()
                    && result.configuration_revision == 0 && result.execution_permissions == 0 && !result.changed,
                    "Photo failure retained partial owner data");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.owner_user_id == request.owner_user_id && result.connection_id == request.connection_id
                    && (result.execution_permissions & 128) && result.changed == bool(number("expected_changed", 1)),
                    "Actual global Bot photo result differs");
            }
        } else if (mode == "set-bio") {
            const backend::BusinessBotBioRequest request{
                text("owner_user_id"), text("connection_id"), text("bio")};
            const auto result = client.business_bot_set_bio(request);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.owner_user_id.empty() && result.connection_id.empty() && result.bio.empty()
                    && result.configuration_revision == 0 && result.execution_permissions == 0
                    && result.bio_limit == 0 && !result.changed, "Bio failure retained partial owner data");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.owner_user_id == request.owner_user_id && result.connection_id == request.connection_id
                    && result.bio == text("expected_bio") && result.bio_limit == number("expected_limit", 140)
                    && (result.execution_permissions & 64) && result.changed == bool(number("expected_changed", 1)),
                    "Actual global Bot bio result differs");
            }
        } else if (mode == "set-name") {
            const backend::BusinessBotNameRequest request{text("owner_user_id"), text("connection_id"),
                {text("first_name"), text("last_name")}};
            const auto result = client.business_bot_set_name(request);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.owner_user_id.empty() && result.connection_id.empty()
                    && result.names.first_name.empty() && result.names.last_name.empty()
                    && result.display_name.empty() && result.configuration_revision == 0
                    && result.execution_permissions == 0 && !result.changed,
                    "Name failure retained partial owner data");
            } else {
                const auto display = request.names.first_name
                    + (request.names.last_name.empty() ? std::string() : " " + request.names.last_name);
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.owner_user_id == request.owner_user_id && result.connection_id == request.connection_id
                    && result.names.first_name == request.names.first_name
                    && result.names.last_name == request.names.last_name && result.display_name == display
                    && (result.execution_permissions & 32) && result.changed == bool(number("expected_changed", 1)),
                    "Actual global Bot name result differs");
            }
        } else if (mode == "connections") {
            const auto result = client.business_bot_connections({text("after_owner_user_id"), int(number("limit", 30))});
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.connections.empty()
                    && result.bot_user_id.empty() && result.next_owner_user_id.empty(), "Connection failure retained partial data");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.connections.size() == number("expected_count"), "Actual connection list differs");
                if (!result.connections.empty() && !text("owner_user_id").empty()) {
                    require(result.connections.front().owner_user_id == text("owner_user_id")
                        && result.connections.front().connection_id == text("connection_id"), "Connection identity differs");
                }
            }
        } else if (mode == "events") {
            const auto result = client.business_bot_events({text("owner_user_id"), text("connection_id"),
                number("after_event_id"), int(number("limit", 30))});
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.events.empty()
                    && result.bot_user_id.empty() && result.connection.owner_user_id.empty(), "Event failure retained partial data");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.events.size() == number("expected_count"), "Actual text event page differs");
                if (!result.events.empty() && !text("message_id").empty()) {
                    require(result.events.front().message.message_id == text("message_id")
                        && result.events.front().message.text == text("expected_text"), "Actual text event differs");
                }
            }
        } else if (mode == "delete" || mode == "delete-received") {
            backend::BusinessBotDeleteRequest request{text("owner_user_id"), text("connection_id"),
                text("conversation_id"), text("request_id"), {}, number("pause_revision")};
            if (const auto* entry = transport::find_member(input, "message_ids")) {
                if (const auto* values = entry->as_array()) {
                    for (const auto& value : *values) {
                        request.message_ids.push_back(value.as_string() ? *value.as_string() : std::string());
                    }
                }
            }
            const auto result = mode == "delete-received"
                ? client.business_bot_delete_received_messages(request) : client.business_bot_delete_messages(request);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.connection.owner_user_id.empty() && result.deleted_message_ids.empty()
                    && result.request_id.empty() && !result.for_everyone && !result.replayed,
                    "Deletion failure retained partial data");
            } else {
                auto expected = request.message_ids;
                auto actual = result.deleted_message_ids;
                std::sort(expected.begin(), expected.end());
                std::sort(actual.begin(), actual.end());
                require(result.ok && result.for_everyone && expected == actual
                    && result.replayed == (number("expected_replayed") != 0), "Actual Bot deletion acknowledgement differs");
            }
        } else if (mode == "mark-read") {
            backend::BusinessBotReadRequest request{text("owner_user_id"), text("connection_id"),
                text("conversation_id"), text("message_id"), number("pause_revision")};
            const auto result = client.business_bot_mark_read(request);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.connection.owner_user_id.empty() && result.message_id.empty()
                    && result.last_read_message_id.empty() && !result.changed,
                    "Read failure retained partial data");
            } else {
                require(result.ok && result.message_id == request.message_id
                    && result.last_read_message_id == text("expected_last_read_message_id")
                    && result.changed == (number("expected_changed") != 0), "Actual read acknowledgement differs");
            }
        } else if (mode == "reply") {
            backend::BusinessBotTextReply intent{text("owner_user_id"), text("connection_id"),
                text("conversation_id"), text("request_id"), text("text"), text("reply_to_message_id"), number("pause_revision")};
            const auto result = client.business_bot_reply(intent);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && !result.message
                    && result.message_id.empty() && result.bot_user_id.empty()
                    && result.connection.owner_user_id.empty(), "Reply failure retained partial data");
            } else {
                const auto replayed = number("expected_replayed") != 0;
                require(result.ok && result.replayed == replayed && !result.message_id.empty(), "Actual reply acknowledgement differs");
                require(replayed ? !result.message : result.message && result.message->business_bot
                    && result.message->business_bot->id == client.user_id() && result.message->text == intent.text,
                    "Actual reply author or receipt differs");
            }
        } else if (mode == "owner-policy") {
            const auto settings = client.business_bot_settings();
            const auto policy = client.business_bot_chat(text("conversation_id"));
            require(settings.ok && policy.ok && settings.execution_permissions == number("expected_mask")
                && policy.execution_permissions == number("expected_chat_mask")
                && settings.pending_execution_permissions == number("expected_pending_mask")
                && policy.pending_execution_permissions == number("expected_chat_pending_mask", number("expected_pending_mask")),
                "Actual owner effective and pending policy differs");
        } else if (mode == "owner-deleted") {
            const auto sync = client.conversation_sync();
            require(sync.ok, "Actual post-delete sync failed");
            chat::ChatStore store;
            store.set_account_scope("owned-bot-deletion");
            store.set_current_user(client.user_id());
            store.apply_sync(sync);
            store.set_selected_conversation(text("conversation_id"));
            const auto verify = [&](const chat::ChatStore& value) {
                const auto* conversation = value.selected_conversation();
                require(conversation, "Post-delete conversation absent");
                const auto found = std::find_if(conversation->messages.begin(), conversation->messages.end(),
                    [&](const auto& message) { return message.message_id == text("message_id"); });
                require(found != conversation->messages.end() && found->deleted && found->text.empty(),
                        "Bot deletion did not remain a content-free tombstone");
            };
            verify(store);
            const auto history = client.conversation_history_page(text("conversation_id"));
            require(history.ok, "Actual post-delete history failed");
            store.apply_history_page(history);
            verify(store);
            const auto delta = client.conversation_sync_since({backend::SyncCursor{
                text("conversation_id"), "", 0, 0}});
            require(delta.ok, "Actual post-delete delta failed");
            store.apply_incremental_sync(delta);
            verify(store);
            store.apply_message_deleted(text("conversation_id"), text("message_id"));
            store.apply_message_edited(text("conversation_id"), text("message_id"), "Stale local edit fixture");
            verify(store);
            std::stringstream cache;
            require(store.save_to_stream(cache), "Deleted shared cache save failed");
            chat::ChatStore reopened;
            require(reopened.load_from_stream(cache), "Deleted shared cache load failed");
            reopened.set_selected_conversation(text("conversation_id"));
            verify(reopened);
        } else if (mode == "owner-history") {
            const auto sync = client.conversation_sync();
            if (!expected_error.empty()) {
                require(!sync.ok && sync.error_code == expected_error && sync.conversations.empty(),
                        "Malformed author retained partial public sync");
            } else {
                require(sync.ok, "Actual owner sync failed");
                const auto verify = [&](const chat::ChatStore& store) {
                    const auto* conversation = store.selected_conversation();
                    require(conversation, "Actual owner conversation absent");
                    const auto found = std::find_if(conversation->messages.begin(), conversation->messages.end(),
                        [&](const auto& message) { return message.message_id == text("message_id"); });
                    require(found != conversation->messages.end() && found->business_bot
                        && found->business_bot->id == text("bot_user_id"), "Owner state lost canonical Bot author");
                };
                chat::ChatStore store;
                store.set_account_scope("owned-bot-history");
                store.set_current_user(client.user_id());
                store.apply_sync(sync);
                store.set_selected_conversation(text("conversation_id"));
                verify(store);
                std::stringstream cache;
                require(store.save_to_stream(cache), "Shared state cache save failed");
                chat::ChatStore restored;
                require(restored.load_from_stream(cache), "Shared state cache load failed");
                restored.set_selected_conversation(text("conversation_id"));
                verify(restored);
                const auto history = client.conversation_history_page(text("conversation_id"));
                require(history.ok, "Actual owner history page failed");
                store.apply_history_page(history);
                verify(store);
                const auto delta = client.conversation_sync_since({backend::SyncCursor{
                    text("conversation_id"), text("cursor_message_id"), int(number("base_version")), 0}});
                require(delta.ok, "Actual owner delta failed");
                bool found_author = false;
                for (const auto& conversation : delta.conversations) {
                    for (const auto& change : conversation.changes) {
                        if (change.message_id == text("message_id") && change.business_bot
                            && change.business_bot->id == text("bot_user_id")) {
                            found_author = true;
                        }
                    }
                }
                require(found_author, "Actual delta lost Bot provenance");
                store.apply_incremental_sync(delta);
                verify(store);
            }
        } else if (mode == "local") {
            require(!client.business_bot_connections({"", 0}).ok, "Invalid local page limit sent");
            backend::BusinessBotDeleteRequest deletion{text("owner_user_id"), text("connection_id"),
                "conv_alice_bob", std::string(32, 'a'), {}, 0};
            require(!client.business_bot_delete_messages(deletion).ok, "Empty local deletion sent");
            require(!client.business_bot_delete_received_messages(deletion).ok, "Empty local received deletion sent");
            deletion.message_ids = {"msg_1", "msg_1"};
            require(!client.business_bot_delete_messages(deletion).ok, "Duplicate local deletion sent");
            require(!client.business_bot_delete_received_messages(deletion).ok, "Duplicate local received deletion sent");
            deletion.message_ids = {"msg_1"};
            deletion.request_id = std::string(32, 'A');
            require(!client.business_bot_delete_messages(deletion).ok, "Invalid local deletion nonce sent");
            require(!client.business_bot_delete_received_messages(deletion).ok, "Invalid local received deletion nonce sent");
            const auto read = client.business_bot_mark_read({text("owner_user_id"), text("connection_id"),
                "conv_alice_bob", "", 0});
            require(!read.ok && read.error_code == "invalid_input_payload", "Empty local read target sent");
            backend::BusinessBotEventsQuery query{text("owner_user_id"), text("connection_id"), -1, 30};
            const auto invalid = client.business_bot_events(query);
            require(!invalid.ok && invalid.error_code == "invalid_input_payload", "Negative local cursor sent");
            backend::BusinessBotTextReply reply{text("owner_user_id"), text("connection_id"),
                "conv_alice_bob", "local-invalid", "", "", 0};
            require(!client.business_bot_reply(reply).ok, "Empty local reply sent");
            reply.text = std::string("\xC0\x80", 2);
            require(!client.business_bot_reply(reply).ok, "Invalid UTF8 local reply sent");
            reply.text = std::string(4097, 'x');
            require(!client.business_bot_reply(reply).ok, "Oversized local reply sent");
        } else {
            require(false, "Unknown owned SDK scenario");
        }
        client.disconnect();
        std::cout << "business bot execution SDK ok " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
