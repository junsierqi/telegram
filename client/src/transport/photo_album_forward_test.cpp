#include "transport/control_plane_client.h"

#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "Missing owned fixture");
    return {(std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()};
}

class MetadataClient final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::function<void()> after_features;

    telegram_like::client::backend::AccountFeaturesResult account_features_get() override {
        auto result = ControlPlaneClient::account_features_get();
        if (auto callback = std::exchange(after_features, {})) {
            callback();
        }
        return result;
    }
};

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 6, "Expected port, mode, manifest and two PNG fixtures");
        namespace backend = telegram_like::client::backend;
        namespace transport = telegram_like::client::transport;
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        const std::string mode = argv[2];
        transport::JsonValue manifest;
        require(transport::JsonParser(read_file(argv[3])).parse(manifest) && manifest.is_object(),
                "Invalid owned manifest");
        const auto& fields = *manifest.as_object();
        const auto* quiet_value = transport::find_member(fields, "silent");
        const bool silent = quiet_value && std::get_if<bool>(&quiet_value->storage)
            && *std::get_if<bool>(&quiet_value->storage);
        auto source = transport::string_or_empty(fields, "source");
        auto target = transport::string_or_empty(fields, "target");
        const auto* values = transport::find_member(fields, "ids");
        require(values && values->is_array(), "Missing owned source IDs");
        std::vector<std::string> identifiers;
        for (const auto& value : *values->as_array()) {
            require(value.is_string(), "Invalid owned source ID");
            identifiers.push_back(*value.as_string());
        }
        const auto original_ids = identifiers;
        const auto original_source = source;
        const auto original_target = target;
        const auto first = read_file(argv[4]);
        const auto second = read_file(argv[5]);
        auto ordinary = std::dynamic_pointer_cast<transport::ControlPlaneClient>(backend::make_backend());
        auto metadata = std::make_shared<MetadataClient>();
        auto client = (mode == "freeze" || mode.starts_with("rebind-")) ? metadata : ordinary;
        require(client && client->connect("127.0.0.1", static_cast<unsigned short>(port))
            && client->login("alice", "alice_pw", "photo-album-forward-sdk").ok, "Owner login failed");
        backend::ChatBackend& provider = *client;
        std::string key = "sdk.photo.album.forward";
        backend::MessageForwardOptions options;
        options.silent = silent;
        options.drop_author = mode == "drop-author" || mode == "drop-captions"
            || mode == "bad-leaked-author" || mode == "bad-retained-caption" || mode == "bad-retained-format";
        options.drop_media_captions = mode == "drop-captions"
            || mode == "bad-retained-caption" || mode == "bad-retained-format";
        if (mode == "invalid-input") {
            const auto refused = [&](const auto& from, const auto& ids, const auto& to,
                                     const auto& operation, const auto& flags) {
                const auto result = provider.forward_photo_album_once(from, ids, to, operation, flags);
                require(!result.ok && result.error_code == "invalid_input_payload"
                    && result.message_ids.empty() && result.messages.empty(), "Invalid input accepted");
            };
            refused(source, std::vector<std::string>{identifiers[0]}, target, key, options);
            refused(source, std::vector<std::string>(11, identifiers[0]), target, key, options);
            for (const auto& bad : {std::string(), std::string(257, 'a'), std::string("bad\0id", 6),
                                    std::string("local_pending"), identifiers[0]}) {
                auto ids = identifiers;
                ids[1] = bad;
                refused(source, ids, target, key, options);
            }
            refused(std::string(129, 'a'), identifiers, target, key, options);
            refused(source, identifiers, std::string(), key, options);
            refused(source, identifiers, target, std::string("bad key"), options);
            refused(source, identifiers, target, key, backend::MessageForwardOptions{false, true});
            std::cout << "[ok] invalid grouped forward inputs\n";
            return 0;
        }
        bool callback_seen = false;
        if (mode == "freeze" || mode.starts_with("rebind-")) {
            metadata->after_features = [&] {
                callback_seen = true;
                if (mode == "freeze") {
                    source.clear();
                    target = "foreign-target";
                    identifiers.clear();
                    key = "mutated-key";
                    options = {true, true};
                } else {
                    const std::string user = mode == "rebind-user" ? "bob" : "alice";
                    require(client->login(user, user + "_pw", "forward-rebind").ok, "Rebind failed");
                }
            };
        }
        if (mode == "drop" || mode == "process-drop-create") {
            client->set_timeout_ms(300);
        }
        auto result = provider.forward_photo_album_once(source, identifiers, target, key, options);
        if (mode == "process-drop-create") {
            require(!result.ok && result.error_code == "transport_error" && result.messages.empty()
                && result.message_ids.empty(), "Persistent lost ACK not observed");
            std::cout << "[ok] committed persistent forward ACK dropped\n";
            return 0;
        }
        if (mode.starts_with("cap-")) {
            require(!result.ok && result.messages.empty() && result.message_ids.empty()
                && result.error_code == (mode == "cap-foreign" ? "invalid_session" : "unsupported_provider"),
                "Capability refusal failed");
        } else if (mode.starts_with("bad-")) {
            require(!result.ok && result.error_code == "bad_response"
                && result.messages.empty() && result.message_ids.empty(), "Malformed forward ACK exposed");
        } else if (mode.starts_with("rebind-")) {
            require(callback_seen && !result.ok && result.error_code == "invalid_session"
                && result.messages.empty() && result.message_ids.empty(), "Rebound account accepted");
        } else {
            if (mode == "drop") {
                require(!result.ok && result.error_code == "transport_error", "Lost ACK not observed");
                client->disconnect();
                client->set_timeout_ms(3000);
                require(client->connect("127.0.0.1", static_cast<unsigned short>(port))
                    && client->login("alice", "alice_pw", "forward-resume").ok, "Reconnect failed");
                result = provider.forward_photo_album_once(source, identifiers, target, key, options);
            }
            require(result.ok && result.request_id == "sdk.photo.album.forward"
                && result.source_conversation_id == original_source && result.source_message_ids == original_ids
                && result.conversation_id == original_target && result.message_ids.size() == original_ids.size()
                && result.messages.size() == original_ids.size(), "Incomplete or retargeted forward");
            require(result.silent == silent, "Group receipt lost quiet choice");
            for (const auto& message : result.messages) {
                require(message.silent == silent, "Group member lost quiet choice");
            }
            require(result.replayed == (mode == "drop" || mode == "process-replay"), "Wrong replay flag");
            require(result.drop_author == (mode == "drop-author" || mode == "drop-captions")
                && result.drop_media_captions == (mode == "drop-captions"), "Changed original options");
            for (std::size_t index = 0; index != result.messages.size(); ++index) {
                const auto& message = result.messages[index];
                require(message.message_id == result.message_ids[index] && message.sender_user_id == "u_alice"
                    && message.grouped_id == result.messages.front().grouped_id, "Wrong grouped member");
                const auto bytes = client->fetch_attachment(message.attachment_id);
                require(bytes.ok && bytes.content == (index % 2 ? second : first), "Forward bytes changed");
                require(message.text == (mode == "drop-captions" ? "" : index % 2 ? "Second" : "First"),
                        "Forward caption changed");
                if (mode == "name-only") {
                    require(!message.forwarded_from_name.empty() && message.forwarded_from_message_id.empty(),
                            "Private origin exposed");
                }
            }
            if (mode == "freeze") {
                require(callback_seen, "Metadata mutation fixture did not run");
            }
            if (mode == "normal" || mode == "drop-captions") {
                const auto ids = result.message_ids;
                auto replay = provider.forward_photo_album_once(source, identifiers, target, key, options);
                require(replay.ok && replay.replayed && replay.message_ids == ids, "Retry changed receipt");
                require(client->edit_message(target, ids[0], "Current edited caption").ok, "Edit failed");
                replay = provider.forward_photo_album_once(source, identifiers, target, key, options);
                require(replay.ok && replay.messages[0].text == "Current edited caption", "Replay lost current edit");
                require(client->delete_message(target, ids[0]).ok, "First delete failed");
                replay = provider.forward_photo_album_once(source, identifiers, target, key, options);
                require(replay.ok && replay.message_ids == ids && replay.messages.size() == 1
                    && replay.messages[0].message_id == ids[1], "Partial receipt changed");
                require(client->delete_message(target, ids[1]).ok, "Second delete failed");
                replay = provider.forward_photo_album_once(source, identifiers, target, key, options);
                require(replay.ok && replay.silent == silent && replay.message_ids == ids && replay.messages.empty(), "Deleted group resurrected");
            }
        }
        std::cout << "[ok] grouped forward SDK " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "grouped forward SDK: " << error.what() << '\n';
        return 1;
    }
}
