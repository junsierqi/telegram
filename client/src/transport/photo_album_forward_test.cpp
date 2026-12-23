#include "transport/control_plane_client.h"

#include <algorithm>
#include <cmath>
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

void verify_scheduled(telegram_like::client::transport::ControlPlaneClient& client,
        const telegram_like::client::transport::JsonObject& fields, const std::string& mode,
        const std::string& source, const std::vector<std::string>& identifiers, const std::string& target,
        const std::string& key, const telegram_like::client::backend::MessageForwardOptions& options,
        const std::string& first, const std::string& second) {
    require(mode.starts_with("scheduled-"), "Scheduled manifest needs an explicit scheduled mode");
    const auto* media_value = telegram_like::client::transport::find_member(fields, "media_album");
    const bool media_album = media_value && std::get_if<bool>(&media_value->storage)
        && *std::get_if<bool>(&media_value->storage);
    const auto forward = [&] {
        return media_album ? client.forward_media_album_once(source, identifiers, target, key, options)
            : client.forward_photo_album_once(source, identifiers, target, key, options);
    };
    auto result = forward();
    if (mode == "scheduled-old-capability" || mode == "scheduled-revoked" || mode == "scheduled-conflict") {
        require(!result.ok && result.message_ids.empty() && result.messages.empty(), "Scheduled refusal exposed a group");
        if (mode == "scheduled-old-capability") {
            require(result.error_code == "unsupported_provider", "Older group schedule capability was ignored");
        }
        return;
    }
    const bool lost = mode.find("lost") != std::string::npos;
    const bool malformed = mode == "scheduled-malformed";
    if (lost || malformed) {
        require(!result.ok && result.message_ids.empty() && result.messages.empty()
            && result.error_code == (malformed ? "bad_response" : "transport_error"),
            "Uncertain or malformed scheduled receipt was exposed");
        result = forward();
    }
    const bool replayed = lost || malformed || mode.starts_with("scheduled-current-");
    require(result.ok && result.replayed == replayed && result.request_id == key
        && result.source_conversation_id == source && result.source_message_ids == identifiers
        && result.conversation_id == target && result.message_ids.size() == identifiers.size()
        && result.silent == options.silent && result.drop_author == options.drop_author
        && result.drop_media_captions == options.drop_media_captions,
        "Scheduled original group identity/options changed");
    const bool empty = mode.find("empty") != std::string::npos;
    const bool deleted = mode.find("deleted") != std::string::npos;
    const bool due = mode.find("due") != std::string::npos;
    const bool mixed = mode.find("mixed") != std::string::npos;
    const bool rescheduled = mode.find("rescheduled") != std::string::npos || mixed;
    require(result.messages.size() == (empty ? 0 : identifiers.size() - (deleted ? 1 : 0)),
        "Current scheduled group lost or resurrected members");
    std::string group;
    for (const auto& message : result.messages) {
        const auto found = std::find(result.message_ids.begin(), result.message_ids.end(), message.message_id);
        require(found != result.message_ids.end(), "Scheduled current member lost original ID");
        const auto index = static_cast<std::size_t>(found - result.message_ids.begin());
        const bool released = due || (mixed && index == identifiers.size() - 1);
        const auto date = released ? 0 : options.scheduled_at_ms + (rescheduled && index == 0 ? 60000 : 0);
        require(message.scheduled == !released && message.scheduled_at_ms == date && message.created_at_ms > 0
            && (!message.scheduled || message.created_at_ms == date) && !message.schedule_repeat_period
            && message.silent == options.silent && !message.grouped_id.empty()
            && (group.empty() || group == message.grouped_id) && (!deleted || index != 0),
            "Current per-member scheduling state was reset or malformed");
        group = message.grouped_id;
        require(message.text == (options.drop_media_captions ? "" : index % 2 ? "Second" : "First"),
            "Scheduled group caption changed");
        const auto bytes = client.fetch_attachment(message.attachment_id);
        require(bytes.ok && bytes.content == (index % 2 ? second : first), "Scheduled original photo bytes changed");
        if (media_album) {
            const auto* videos_value = telegram_like::client::transport::find_member(fields, "videos_only");
            const bool videos_only = videos_value && std::get_if<bool>(&videos_value->storage)
                && *std::get_if<bool>(&videos_value->storage);
            const bool video = videos_only || index % 2 == 1;
            require(video ? message.mime_type == "video/mp4" && message.document_media
                    && message.document_media->kind == telegram_like::client::media::DocumentMediaKind::Regular
                    && message.document_media->width == 128 && message.document_media->height == 72
                    && message.document_media->duration_ms == 1000
                    : message.mime_type == "image/png" && !message.document_media,
                "Scheduled original media taxonomy changed");
        }
    }
    const auto* canonical_value = telegram_like::client::transport::find_member(fields, "canonical_ids");
    if (canonical_value) {
        const auto* canonical = canonical_value->as_array();
        require(canonical && canonical->size() == result.message_ids.size(), "Original canonical IDs missing");
        for (std::size_t index = 0; index != canonical->size(); ++index) {
            require((*canonical)[index].as_string() && *(*canonical)[index].as_string() == result.message_ids[index],
                "Current replay recreated original group IDs");
        }
    }
    const auto repeat = forward();
    require(repeat.ok && repeat.replayed && repeat.message_ids == result.message_ids
        && repeat.messages.size() == result.messages.size(), "Exact scheduled retry changed canonical receipt");
}

void verify_media(telegram_like::client::transport::ControlPlaneClient& client,
        const telegram_like::client::transport::JsonObject& fields, const std::string& mode,
        const std::string& source, const std::vector<std::string>& identifiers, const std::string& target,
        const std::string& first, const std::string& second, bool silent, unsigned short port) {
    namespace transport = telegram_like::client::transport;
    namespace media = telegram_like::client::media;
    telegram_like::client::backend::MessageForwardOptions options;
    options.silent = silent;
    options.drop_author = mode.find("drop-author") != std::string::npos || mode.find("drop-captions") != std::string::npos;
    options.drop_media_captions = mode.find("drop-captions") != std::string::npos;
    if (mode == "media-schedule-refused") {
        options.scheduled_at_ms = 1900000000000LL;
    }
    const auto key = transport::string_or_empty(fields, "request_id");
    auto result = client.forward_media_album_once(source, identifiers, target, key, options);
    if (mode == "media-old-capability" || mode == "media-schedule-refused" || mode == "media-revoked") {
        require(!result.ok && result.messages.empty() && result.message_ids.empty(), "Media refusal exposed messages");
        if (mode != "media-revoked") {
            require(result.error_code == "unsupported_provider",
                "Media forwarding ignored explicit capability/date boundary");
        } else {
            require(result.error_code == transport::string_or_empty(fields, "expected_error"),
                "Media forwarding refused for an unexpected reason");
        }
        return;
    }
    if (mode.starts_with("media-bad-") || mode == "media-lost") {
        require(!result.ok && result.messages.empty() && result.message_ids.empty()
            && result.error_code == (mode == "media-lost" ? "transport_error" : "bad_response"),
            "Malformed or uncertain media receipt was exposed");
        if (mode == "media-lost") {
            client.disconnect();
            require(client.connect("127.0.0.1", port) && client.login("alice", "alice_pw", "media-forward-retry").ok,
                "Owned media forward reconnect failed");
        }
        result = client.forward_media_album_once(source, identifiers, target, key, options);
    }
    require(result.ok && result.request_id == key && result.source_conversation_id == source
        && result.source_message_ids == identifiers && result.conversation_id == target
        && result.message_ids.size() == identifiers.size() && result.silent == silent
        && result.drop_author == options.drop_author && result.drop_media_captions == options.drop_media_captions,
        "Original media forwarding identity/options changed");
    require(result.replayed == (mode.starts_with("media-current-") || mode.starts_with("media-bad-")
        || mode == "media-lost"), "Media current receipt replay flag changed");
    if (const auto* canonical = transport::find_member(fields, "canonical_ids")) {
        const auto* ids = canonical->as_array();
        require(ids && ids->size() == result.message_ids.size(), "Original canonical media IDs missing");
        for (std::size_t index = 0; index != ids->size(); ++index) {
            require((*ids)[index].as_string() && *(*ids)[index].as_string() == result.message_ids[index],
                "Current media replay recreated original IDs");
        }
    }
    const auto* count = transport::find_member(fields, "visible_count");
    require(count && std::get_if<double>(&count->storage)
        && result.messages.size() == static_cast<std::size_t>(std::get<double>(count->storage)),
        "Current media receipt restored deleted members");
    const auto* videos_value = transport::find_member(fields, "videos_only");
    const auto* videos = videos_value ? std::get_if<bool>(&videos_value->storage) : nullptr;
    require(videos, "Missing owned video shape");
    const bool videos_only = *videos;
    for (const auto& message : result.messages) {
        const auto found = std::find(result.message_ids.begin(), result.message_ids.end(), message.message_id);
        require(found != result.message_ids.end(), "Media current member lost original receipt identity");
        const auto position = static_cast<std::size_t>(found - result.message_ids.begin());
        const bool video = videos_only || position % 2 == 1;
        require(video ? media::is_regular_album_video(message.document_media, message.mime_type)
            : !message.document_media && message.mime_type == "image/png", "Media member type changed");
        require(message.silent == silent && !message.scheduled && !message.scheduled_at_ms
            && !message.schedule_repeat_period && message.grouped_id == result.messages.front().grouped_id,
            "Media forwarding group/delivery mode changed");
        const auto bytes = client.fetch_attachment(message.attachment_id);
        require(bytes.ok && bytes.content == (video ? second : first), "Original forwarded media bytes changed");
        require(message.text == (options.drop_media_captions ? ""
            : mode == "media-current-edited" && position == 0 ? "Current forwarded edit"
                : "Media " + std::to_string(position)),
            "Original media caption changed");
    }
    const auto replay = client.forward_media_album_once(source, identifiers, target, key, options);
    require(replay.ok && replay.replayed && replay.message_ids == result.message_ids
        && replay.messages.size() == result.messages.size(), "Media replay duplicated or restored messages");
}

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
        if (mode.starts_with("media-")) {
            verify_media(*client, fields, mode, source, identifiers, target, first, second, silent,
                static_cast<unsigned short>(port));
            std::cout << "[ok] ordinary media forward SDK " << mode << '\n';
            return 0;
        }
        if (const auto* date_value = transport::find_member(fields, "scheduled_at_ms")) {
            const auto* date = std::get_if<double>(&date_value->storage);
            require(date && std::isfinite(*date) && *date > 0 && *date <= 253402300799999.0
                && std::floor(*date) == *date, "Invalid scheduled group fixture date");
            options.scheduled_at_ms = static_cast<long long>(*date);
            const auto boolean = [&](const char* name) {
                const auto* value = transport::find_member(fields, name);
                require(value && std::get_if<bool>(&value->storage), "Invalid scheduled group fixture option");
                return *std::get_if<bool>(&value->storage);
            };
            options.drop_author = boolean("drop_author");
            options.drop_media_captions = boolean("drop_media_captions");
            verify_scheduled(*client, fields, mode, source, identifiers, target, key, options, first, second);
            std::cout << "[ok] scheduled grouped forward SDK " << mode << '\n';
            return 0;
        }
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
