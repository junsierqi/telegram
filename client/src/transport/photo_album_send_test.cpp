#include "transport/control_plane_client.h"

#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    std::string result((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    require(!result.empty(), "Missing owned PNG fixture");
    return result;
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 5, "Expected port, mode and two owned PNG files");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        const std::string requested_mode = argv[2];
        const bool scheduled_media = requested_mode.starts_with("media-scheduled-");
        const auto mode = scheduled_media ? requested_mode.substr(6) : requested_mode;
        namespace backend = telegram_like::client::backend;
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "ordinary-photo-sdk").ok, "Owner login failed");
        const auto first = read_file(argv[3]);
        const auto second = read_file(argv[4]);
        backend::TextFormatting bold;
        bold.spans.push_back({0, 5, "**"});
        std::vector<backend::PhotoAlbumUploadPart> photos{
            {"first.png", first, "First", bold}, {"second.png", second, "Second", {}},
        };
        if (scheduled_media) {
            namespace media = telegram_like::client::media;
            photos[1].filename = "second.mp4";
            photos[1].mime_type = "video/mp4";
            photos[1].document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
            if (mode == "scheduled-videos") {
                photos[0].filename = "first.mp4";
                photos[0].content = second;
                photos[0].mime_type = photos[1].mime_type;
                photos[0].document_media = photos[1].document_media;
            }
        }
        if (mode == "ten" || mode == "scheduled-ten") {
            while (photos.size() < 10) {
                photos.push_back(photos[photos.size() % 2]);
            }
        }
        std::string peer = "conv_alice_bob";
        std::string key = "sdk.ordinary.album";
        backend::MessageSendOptions options;
        options.silent = true;
        options.reply_to_message_id = "msg_1";
        options.media_clear_draft = false;
        if (mode.starts_with("media-")) {
            namespace media = telegram_like::client::media;
            photos[1].filename = "second.mp4";
            photos[1].mime_type = "video/mp4";
            photos[1].document_media = media::DocumentMedia{media::DocumentMediaKind::Regular, 128, 72, 1000};
            if (mode == "media-videos") {
                photos[0] = photos[1];
                photos[0].filename = "first.mp4";
            }
            if (mode == "media-ten") {
                while (photos.size() < 10) {
                    photos.push_back(photos[photos.size() % 2]);
                }
            }
            if (mode == "media-invalid") {
                require(!client.send_photo_album_once(peer, photos, key, options).ok,
                    "Photo route accepted mixed media");
                auto invalid = photos;
                invalid[1].document_media->duration_ms = 0;
                require(!client.send_media_album_once(peer, invalid, key, options).ok,
                    "Media route accepted absent duration");
                auto date = options;
                date.scheduled_at_ms = -1;
                require(!client.send_media_album_once(peer, photos, key, date).ok,
                    "Media route accepted invalid schedule");
                std::cout << "[ok] media SDK typed input refusals\n";
                return 0;
            }
            if (mode == "media-drop") {
                client.set_timeout_ms(300);
            }
            auto result = client.send_media_album_once(peer, photos, key, options, {}, 65536);
            if (mode.starts_with("media-cap-")) {
                require(!result.ok && result.error_code == "unsupported_provider"
                    && result.messages.empty() && result.message_ids.empty(), "Old provider accepted new media");
                std::cout << "[ok] media SDK explicit capability refusal\n";
                return 0;
            }
            if (mode.starts_with("media-bad-")) {
                require(!result.ok && result.error_code == "bad_response"
                    && result.messages.empty() && result.message_ids.empty(), "Malformed media receipt accepted");
                std::cout << "[ok] media SDK malformed receipt refused\n";
                return 0;
            }
            if (mode == "media-drop") {
                require(!result.ok && result.error_code == "transport_error", "Owned dropped media ACK not observed");
                client.disconnect();
                client.set_timeout_ms(3000);
                require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
                    && client.login("alice", "alice_pw", "media-resume").ok, "Media reconnect failed");
                result = client.send_media_album_once(peer, photos, key, options, {}, 65536);
            }
            require(result.ok && result.messages.size() == photos.size()
                && result.message_ids.size() == photos.size(), "Media receipt missing members");
            require(result.replayed == (mode == "media-drop"), "Media replay flag changed");
            for (std::size_t index = 0; index < photos.size(); ++index) {
                const auto& row = result.messages[index];
                const auto& original = photos[index];
                require(row.message_id == result.message_ids[index] && row.mime_type == original.mime_type
                    && row.document_media == original.document_media && row.text == original.text
                    && row.filename == original.filename && row.silent && row.reply_to_message_id == "msg_1"
                    && row.grouped_id == result.messages.front().grouped_id && !row.grouped_id.empty(),
                    "Media member changed original typed identity");
                const auto fetched = client.fetch_attachment(row.attachment_id);
                require(fetched.ok && fetched.content == original.content, "Media member original bytes changed");
            }
            const auto ids = result.message_ids;
            auto replay = client.send_media_album_once(peer, photos, key, options, {}, 65536);
            require(replay.ok && replay.replayed && replay.message_ids == ids, "Media retry duplicated IDs");
            if (mode == "media-normal") {
                require(client.delete_message(peer, ids.front()).ok, "Media first delete failed");
                replay = client.send_media_album_once(peer, photos, key, options, {}, 65536);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.size() == 1
                    && replay.messages.front().message_id == ids.back(), "Media partial replay order failed");
                require(client.delete_message(peer, ids.back()).ok, "Media second delete failed");
                replay = client.send_media_album_once(peer, photos, key, options, {}, 65536);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.empty(),
                    "Media deleted replay resurrected members");
            }
            require(client.conversation_sync().ok, "Media SDK canonical sync failed");
            std::cout << "[ok] media SDK " << mode << '\n';
            return 0;
        }
        const auto send_album = [&](const std::vector<backend::PhotoAlbumUploadPart>& members,
                const std::string& identifier, const backend::MessageSendOptions& send_options,
                std::function<void(std::size_t, std::size_t)> callback = {}, std::size_t chunk_size = 31) {
            return scheduled_media
                ? client.send_media_album_once(peer, members, identifier, send_options, callback, chunk_size)
                : client.send_photo_album_once(peer, members, identifier, send_options, callback, chunk_size);
        };
        const bool scheduled = mode.starts_with("scheduled-");
        if (scheduled) {
            options.scheduled_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count() + 120000;
        }
        if (mode == "invalid-input") {
            auto one = photos;
            one.pop_back();
            require(!send_album(one, key, options).ok, "Single member accepted");
            auto empty = photos;
            empty[1].content.clear();
            require(!send_album(empty, key, options).ok, "Empty photo accepted");
            auto path = photos;
            path[0].filename = "../outside.png";
            require(!send_album(path, key, options).ok, "Parent filename accepted");
            auto clear = options;
            clear.media_clear_draft = true;
            require(!send_album(photos, key, clear).ok, "Cloud draft clearing accepted");
            auto schedule = options;
            schedule.scheduled_at_ms = -1;
            require(!send_album(photos, key, schedule).ok, "Negative album date accepted");
            require(!send_album(photos, "bad key", options).ok, "Invalid operation key accepted");
            std::cout << "[ok] ordinary album invalid input\n";
            return 0;
        }
        bool callback_seen = false;
        const auto progress = [&](std::size_t, std::size_t) {
            if (callback_seen) {
                return;
            }
            callback_seen = true;
            if (mode == "freeze") {
                photos.clear();
                key = "mutated-key";
                peer = "conv_saved_alice";
                options.silent = false;
                options.reply_to_message_id.clear();
            } else if (mode == "rebind-user" || mode == "rebind-session") {
                const auto user = mode == "rebind-user" ? "bob" : "alice";
                require(client.login(user, std::string(user) + "_pw", "ordinary-album-rebind").ok,
                        "Owned callback rebind failed");
            }
        };
        if (mode == "drop" || mode == "scheduled-drop" || mode == "scheduled-drop-due") {
            client.set_timeout_ms(300);
        }
        auto result = send_album(photos, key, options, progress, 31);
        if (mode.starts_with("cap-") || mode == "scheduled-old-capability") {
            require(!result.ok && result.messages.empty() && result.message_ids.empty(), "Unsupported album succeeded");
            require(result.error_code == (mode == "cap-foreign" ? "invalid_session" : "unsupported_provider"),
                    "Unexpected capability refusal");
        } else if (mode.starts_with("bad-") || mode.starts_with("scheduled-bad-")) {
            require(!result.ok && result.error_code == "bad_response" && result.messages.empty()
                && result.message_ids.empty(), "Malformed album acknowledgement accepted or partially exposed");
        } else if (mode.starts_with("rebind-")) {
            require(callback_seen && !result.ok && result.error_code == "invalid_session"
                && result.messages.empty() && result.message_ids.empty(), "Retargeted album accepted");
        } else {
            if (mode == "drop" || mode == "scheduled-drop" || mode == "scheduled-drop-due") {
                require(!result.ok && result.error_code == "transport_error", "Owned lost reply was not observed");
                client.disconnect();
                client.set_timeout_ms(3000);
                require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
                    && client.login("alice", "alice_pw", "ordinary-photo-resume").ok, "Owner reconnect failed");
                result = send_album(photos, key, options, {}, 31);
            }
            const std::size_t count = mode == "ten" || mode == "scheduled-ten" ? 10 : 2;
            require(result.ok && result.request_id == "sdk.ordinary.album"
                && result.conversation_id == "conv_alice_bob" && result.message_ids.size() == count
                && result.messages.size() == count, "Ordinary album result missing or changed");
            require(result.replayed == (mode == "drop" || mode == "process-replay"
                || mode == "scheduled-drop" || mode == "scheduled-drop-due"), "Unexpected replay state");
            for (std::size_t index = 0; index < count; ++index) {
                const auto& message = result.messages[index];
                require(message.message_id == result.message_ids[index] && message.sender_user_id == "u_alice"
                    && message.mime_type == (scheduled_media ? photos[index].mime_type : "image/png")
                    && (!scheduled_media || message.document_media == photos[index].document_media)
                    && message.silent && message.reply_to_message_id == "msg_1"
                    && !message.grouped_id.empty() && message.grouped_id == result.messages.front().grouped_id,
                    "Wrong album member identity or options");
                require(message.text == (index % 2 ? "Second" : "First"), "Album caption changed");
                if (scheduled) {
                    const bool due = mode == "scheduled-elapsed" || mode == "scheduled-drop-due";
                    require(message.scheduled == !due
                        && message.scheduled_at_ms == (due ? 0 : options.scheduled_at_ms)
                        && (due ? message.created_at_ms >= options.scheduled_at_ms
                            : message.created_at_ms == options.scheduled_at_ms),
                        "Scheduled album receipt changed original time or exposed premature release");
                }
                const auto fetched = client.fetch_attachment(message.attachment_id);
                require(fetched.ok && fetched.content == (scheduled_media ? photos[index].content
                    : (index % 2 ? second : first)), "Album original bytes changed");
            }
            if (mode == "scheduled-normal" || mode == "scheduled-ten" || mode == "scheduled-elapsed"
                    || mode == "scheduled-videos") {
                const auto replay = send_album(photos, key, options, {}, 31);
                require(replay.ok && replay.replayed && replay.message_ids == result.message_ids,
                        "Original scheduled upload retry changed canonical IDs");
            }
            if (scheduled_media && mode == "scheduled-current") {
                const auto ids = result.message_ids;
                require(client.reschedule_pending_message(peer, ids.front(), options.scheduled_at_ms + 60000).ok
                    && client.send_pending_message_now(peer, ids.back()).ok, "Current scheduled actions failed");
                auto replay = send_album(photos, key, options);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.size() == 2
                    && replay.messages.front().scheduled_at_ms == options.scheduled_at_ms + 60000
                    && !replay.messages.back().scheduled, "Current media receipt lost reschedule/send-now");
                require(client.delete_message(peer, ids.front()).ok, "Current scheduled member delete failed");
                replay = send_album(photos, key, options);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.size() == 1
                    && replay.messages.front().message_id == ids.back(), "Current media sparse replay failed");
                require(client.delete_message(peer, ids.back()).ok, "Current delivered member delete failed");
                replay = send_album(photos, key, options);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.empty(),
                    "Deleted scheduled media resurrected on retry");
            }
            if (mode == "normal") {
                const auto ids = result.message_ids;
                auto replay = send_album(photos, key, options, {}, 31);
                require(replay.ok && replay.replayed && replay.message_ids == ids, "Committed retry changed IDs");
                require(client.edit_message(peer, ids[0], "Edited caption").ok, "Owned caption edit failed");
                replay = send_album(photos, key, options, {}, 31);
                require(replay.ok && replay.replayed && replay.messages[0].text == "Edited caption", "Replay lost current edit");
                require(client.delete_message(peer, ids[0]).ok, "Owned first delete failed");
                replay = send_album(photos, key, options, {}, 31);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.size() == 1
                    && replay.messages[0].message_id == ids[1], "Partial deletion lost full receipt");
                require(client.delete_message(peer, ids[1]).ok, "Owned second delete failed");
                replay = send_album(photos, key, options, {}, 31);
                require(replay.ok && replay.replayed && replay.message_ids == ids && replay.messages.empty(),
                        "Deleted album resurrected or lost receipt");
            }
        }
        std::cout << "[ok] " << (scheduled_media ? "scheduled media album SDK " : "ordinary album SDK ")
            << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "ordinary album SDK: " << error.what() << '\n';
        return 1;
    }
}
