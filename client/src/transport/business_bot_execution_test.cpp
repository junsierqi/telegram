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
        const auto verify_document = [&](const std::optional<telegram_like::client::media::DocumentMedia>& value) {
            const auto expected = text("expected_document_kind");
            require(value.has_value() == !expected.empty(), "Canonical document attributes presence differs");
            if (value) {
                require(telegram_like::client::media::document_media_kind_name(value->kind) == expected
                    && value->width == number("document_width") && value->height == number("document_height")
                    && value->duration_ms == number("document_duration_ms"), "Canonical document attributes differ");
                if (expected == "sticker") {
                    require(value->sticker.has_value(), "Canonical sticker descriptor missing");
                    const auto& sticker = *value->sticker;
                    require(telegram_like::client::media::sticker_format_name(sticker.format) == text("sticker_format")
                        && telegram_like::client::media::sticker_set_kind_name(sticker.set_kind) == text("sticker_set_kind")
                        && sticker.alt == text("sticker_alt") && sticker.set_id == text("sticker_set_id")
                        && sticker.premium == bool(number("sticker_premium"))
                        && sticker.text_color == bool(number("sticker_text_color")), "Canonical sticker descriptor differs");
                }
            }
        };
        const auto username = text("username").empty() ? "studio" : text("username");
        transport::ControlPlaneClient client;
        const auto unavailable = client.ChatBackend::business_bot_edit_events({});
        require(!unavailable.ok && unavailable.error_code == "unsupported_provider"
            && unavailable.events.empty() && unavailable.bot_user_id.empty()
            && unavailable.connection.owner_user_id.empty(), "Default edit method granted authority");
        const auto unavailable_deletions = client.ChatBackend::business_bot_deletion_events({});
        require(!unavailable_deletions.ok && unavailable_deletions.error_code == "unsupported_provider"
            && unavailable_deletions.events.empty() && unavailable_deletions.bot_user_id.empty()
            && unavailable_deletions.connection.owner_user_id.empty()
            && unavailable_deletions.next_event_id == 0 && !unavailable_deletions.has_more,
            "Default deletion event method granted authority");
        const auto unavailable_media_deletions = client.ChatBackend::business_bot_media_deletion_events({});
        require(!unavailable_media_deletions.ok && unavailable_media_deletions.error_code == "unsupported_provider"
            && unavailable_media_deletions.events.empty() && unavailable_media_deletions.bot_user_id.empty()
            && unavailable_media_deletions.connection.owner_user_id.empty()
            && unavailable_media_deletions.next_event_id == 0 && !unavailable_media_deletions.has_more,
            "Default media deletion event method granted authority");
        const auto port = std::stoi(argv[1]);
        require(port > 0 && port < 65536 && client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login(username, username + "_pw", "bot-execution-sdk-" + username + '-' + mode).ok,
            "Actual fixture account login failed");
        if (mode == "settings" || mode == "file-settings" || mode == "voice-settings"
            || mode == "music-settings" || mode == "video-settings" || mode == "video-note-settings"
            || mode == "animation-settings" || mode == "sticker-settings" || mode == "edit-settings"
            || mode == "deletion-events-settings" || mode == "media-deletion-events-settings") {
            const auto result = client.business_bot_settings();
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.user_id.empty()
                    && !result.current_bot && !result.photo_access_available && !result.photo_access_pending
                    && !result.file_access_available && !result.file_access_pending
                    && !result.voice_access_available && !result.voice_access_pending
                    && !result.music_access_available && !result.music_access_pending
                    && !result.video_access_available && !result.video_access_pending
                    && !result.video_note_access_available && !result.video_note_access_pending
                    && !result.animation_access_available && !result.animation_access_pending
                    && !result.sticker_access_available && !result.sticker_access_pending
                    && !result.edit_access_available && !result.edit_access_pending
                    && !result.deletion_events_available && !result.deletion_events_pending
                    && !result.media_deletion_events_available && !result.media_deletion_events_pending,
                    "Failed settings retained partial content capability");
            } else {
                require(result.ok && result.user_id == client.user_id(), "Actual settings identity differs");
                if (mode == "settings" || transport::find_member(input, "expected_photo_available")
                    || transport::find_member(input, "expected_photo_pending")) {
                    require(result.photo_access_available == bool(number("expected_photo_available"))
                        && result.photo_access_pending == bool(number("expected_photo_pending")),
                        "Actual photo capability differs");
                }
                if (mode == "file-settings" || transport::find_member(input, "expected_file_available")
                    || transport::find_member(input, "expected_file_pending")) {
                    require(result.file_access_available == bool(number("expected_file_available"))
                        && result.file_access_pending == bool(number("expected_file_pending")),
                        "Actual file capability differs");
                }
                if (mode == "voice-settings" || transport::find_member(input, "expected_voice_available")
                    || transport::find_member(input, "expected_voice_pending")) {
                    require(result.voice_access_available == bool(number("expected_voice_available"))
                        && result.voice_access_pending == bool(number("expected_voice_pending")),
                        "Actual voice capability differs");
                }
                if (mode == "music-settings" || transport::find_member(input, "expected_music_available")
                    || transport::find_member(input, "expected_music_pending")) {
                    require(result.music_access_available == bool(number("expected_music_available"))
                        && result.music_access_pending == bool(number("expected_music_pending")),
                        "Actual music capability differs");
                }
                if (mode == "video-settings" || transport::find_member(input, "expected_video_available")
                    || transport::find_member(input, "expected_video_pending")) {
                    require(result.video_access_available == bool(number("expected_video_available"))
                        && result.video_access_pending == bool(number("expected_video_pending")),
                        "Actual video capability differs");
                }
                if (mode == "video-note-settings" || transport::find_member(input, "expected_video_note_available")
                    || transport::find_member(input, "expected_video_note_pending")) {
                    require(result.video_note_access_available == bool(number("expected_video_note_available"))
                        && result.video_note_access_pending == bool(number("expected_video_note_pending")),
                        "Actual video_note capability differs");
                }
                if (mode == "animation-settings" || transport::find_member(input, "expected_animation_available")
                    || transport::find_member(input, "expected_animation_pending")) {
                    require(result.animation_access_available == bool(number("expected_animation_available"))
                        && result.animation_access_pending == bool(number("expected_animation_pending")),
                        "Actual animation capability differs");
                }
                if (mode == "sticker-settings" || transport::find_member(input, "expected_sticker_available")
                    || transport::find_member(input, "expected_sticker_pending")) {
                    require(result.sticker_access_available == bool(number("expected_sticker_available"))
                        && result.sticker_access_pending == bool(number("expected_sticker_pending")),
                        "Actual sticker capability differs");
                }
                if (mode == "edit-settings" || transport::find_member(input, "expected_edit_available")
                    || transport::find_member(input, "expected_edit_pending")) {
                    require(result.edit_access_available == bool(number("expected_edit_available"))
                        && result.edit_access_pending == bool(number("expected_edit_pending")),
                        "Actual text edit capability differs");
                }
                if (mode == "deletion-events-settings" || transport::find_member(input, "expected_deletion_events_available")
                    || transport::find_member(input, "expected_deletion_events_pending")) {
                    require(result.deletion_events_available == bool(number("expected_deletion_events_available"))
                        && result.deletion_events_pending == bool(number("expected_deletion_events_pending")),
                        "Actual deletion event capability differs");
                }
                if (mode == "media-deletion-events-settings"
                    || transport::find_member(input, "expected_media_deletion_events_available")
                    || transport::find_member(input, "expected_media_deletion_events_pending")) {
                    require(result.media_deletion_events_available == bool(number("expected_media_deletion_events_available"))
                        && result.media_deletion_events_pending == bool(number("expected_media_deletion_events_pending")),
                        "Actual media deletion event capability differs");
                }
            }
        } else if (mode == "deletion-events" || mode == "invalid-deletion-events"
                   || mode == "media-deletion-events" || mode == "invalid-media-deletion-events") {
            backend::BusinessBotEventsQuery query{
                text("owner_user_id"), text("connection_id"), number("after_event_id"),
                static_cast<int>(number("limit", 30))};
            if (mode == "invalid-deletion-events" || mode == "invalid-media-deletion-events") {
                query.after_event_id = -1;
            }
            const bool media = mode == "media-deletion-events" || mode == "invalid-media-deletion-events";
            const auto result = media ? client.business_bot_media_deletion_events(query)
                                      : client.business_bot_deletion_events(query);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                    && result.connection.owner_user_id.empty() && result.connection.connection_id.empty()
                    && result.events.empty() && result.next_event_id == 0 && !result.has_more,
                    "Failed deletion events retained partial authority or IDs");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.connection.owner_user_id == query.owner_user_id
                    && result.connection.connection_id == query.connection_id
                    && (result.connection.execution_permissions & 1)
                    && result.events.size() == static_cast<std::size_t>(number("expected_count")),
                    "Actual deletion event scope or count differs");
                if (transport::find_member(input, "expected_next_event_id")) {
                    require(result.next_event_id == number("expected_next_event_id"), "Deletion event cursor differs");
                }
                if (transport::find_member(input, "expected_has_more")) {
                    require(result.has_more == bool(number("expected_has_more")), "Deletion event pagination differs");
                }
                if (!text("message_id").empty()) {
                    require(!result.events.empty() && result.events.front().message_id == text("message_id")
                        && (text("conversation_id").empty()
                            || result.events.front().conversation_id == text("conversation_id"))
                        && (text("peer_user_id").empty() || result.events.front().peer_user_id == text("peer_user_id")),
                        "Actual deletion event identity differs");
                }
            }
        } else if (mode == "photo-chunk" || mode == "photo-download" || mode == "invalid-photo-chunk") {
            backend::BusinessBotPhotoChunkRequest request{
                text("owner_user_id"), text("connection_id"), text("conversation_id"), text("message_id"),
                text("attachment_id"), number("pause_revision"), number("offset_bytes"),
                static_cast<std::size_t>(number("limit_bytes", backend::attachment_chunk_max_bytes))};
            if (mode == "invalid-photo-chunk") {
                request.offset_bytes = -1;
            }
            std::string reference;
            if (!text("expected_photo_file").empty()) {
                std::ifstream image(text("expected_photo_file"), std::ios::binary);
                require(bool(image), "Owned canonical photo reference missing");
                reference.assign(std::istreambuf_iterator<char>(image), std::istreambuf_iterator<char>());
            }
            std::string downloaded;
            long long chunks = 0;
            for (;;) {
                const auto result = client.business_bot_photo_chunk(request);
                if (!expected_error.empty() && chunks == number("expected_error_after_chunks")) {
                    require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                        && result.connection.owner_user_id.empty() && result.connection.connection_id.empty()
                        && result.conversation_id.empty() && result.peer_user_id.empty() && result.message_id.empty()
                        && result.attachment_id.empty() && result.filename.empty() && result.mime_type.empty()
                        && result.size_bytes == 0 && result.offset_bytes == 0 && !result.complete && result.content.empty(),
                        "Failed photo read retained partial authority or bytes");
                    break;
                }
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.connection.owner_user_id == request.owner_user_id
                    && result.connection.connection_id == request.connection_id
                    && result.connection.pause_revision == request.pause_revision
                    && (result.connection.execution_permissions & 1)
                    && result.conversation_id == request.conversation_id && result.message_id == request.message_id
                    && result.attachment_id == request.attachment_id && result.filename == text("filename")
                    && result.mime_type == text("mime_type") && result.size_bytes == static_cast<long long>(reference.size())
                    && result.offset_bytes == request.offset_bytes
                    && (text("peer_user_id").empty() || result.peer_user_id == text("peer_user_id")),
                    "Actual photo chunk identity or metadata differs");
                const auto expected = reference.substr(static_cast<std::size_t>(request.offset_bytes), request.limit_bytes);
                require(result.content == expected && result.complete == (request.offset_bytes + expected.size() == reference.size()),
                    "Actual photo chunk bytes or EOF differs from independent reference");
                downloaded += result.content;
                ++chunks;
                if (mode != "photo-download" || result.complete) {
                    require(expected_error.empty(), "Expected later photo error did not occur");
                    if (mode == "photo-download") {
                        require(downloaded == reference, "Whole photo differs from canonical owner reference");
                    }
                    break;
                }
                require(!result.content.empty(), "Incomplete photo read made no progress");
                request.offset_bytes += result.content.size();
            }
        } else if (mode == "file-chunk" || mode == "file-download" || mode == "invalid-file-chunk"
            || mode == "voice-chunk" || mode == "voice-download" || mode == "invalid-voice-chunk"
            || mode == "music-chunk" || mode == "music-download" || mode == "invalid-music-chunk"
            || mode == "video-chunk" || mode == "video-download" || mode == "invalid-video-chunk"
            || mode == "video-note-chunk" || mode == "video-note-download" || mode == "invalid-video-note-chunk"
            || mode == "animation-chunk" || mode == "animation-download"
                || mode == "invalid-animation-chunk" || mode == "sticker-chunk"
                || mode == "sticker-download" || mode == "invalid-sticker-chunk") {
            const bool voices = mode == "voice-chunk" || mode == "voice-download" || mode == "invalid-voice-chunk";
            const bool music = mode == "music-chunk" || mode == "music-download" || mode == "invalid-music-chunk";
            const bool video = mode == "video-chunk" || mode == "video-download" || mode == "invalid-video-chunk";
            const bool video_note = mode == "video-note-chunk" || mode == "video-note-download"
                || mode == "invalid-video-note-chunk";
            const bool animation = mode == "animation-chunk" || mode == "animation-download"
                || mode == "invalid-animation-chunk";
            const bool sticker = mode == "sticker-chunk" || mode == "sticker-download"
                || mode == "invalid-sticker-chunk";
            const bool download = mode == "file-download" || mode == "voice-download"
                || mode == "music-download" || mode == "video-download" || mode == "video-note-download"
                || mode == "animation-download" || mode == "sticker-download";
            backend::BusinessBotAttachmentChunkRequest request{
                text("owner_user_id"), text("connection_id"), text("conversation_id"), text("message_id"),
                text("attachment_id"), number("pause_revision"), number("offset_bytes"),
                static_cast<std::size_t>(number("limit_bytes", backend::attachment_chunk_max_bytes))};
            if (mode == "invalid-file-chunk" || mode == "invalid-voice-chunk"
                || mode == "invalid-music-chunk" || mode == "invalid-video-chunk" || mode == "invalid-video-note-chunk"
                || mode == "invalid-animation-chunk" || mode == "invalid-sticker-chunk") {
                request.offset_bytes = -1;
            }
            std::string reference;
            if (!text("expected_attachment_file").empty()) {
                std::ifstream reference_stream(text("expected_attachment_file"), std::ios::binary);
                require(bool(reference_stream), "Owned canonical file reference missing");
                reference.assign(std::istreambuf_iterator<char>(reference_stream), std::istreambuf_iterator<char>());
            }
            std::string downloaded;
            long long chunks = 0;
            for (;;) {
                const auto result = sticker ? client.business_bot_sticker_chunk(request)
                    : animation ? client.business_bot_animation_chunk(request)
                    : video_note ? client.business_bot_video_note_chunk(request)
                    : video ? client.business_bot_video_chunk(request)
                    : music ? client.business_bot_music_chunk(request)
                    : voices ? client.business_bot_voice_chunk(request) : client.business_bot_file_chunk(request);
                if (!expected_error.empty() && chunks == number("expected_error_after_chunks")) {
                    require(!result.ok && result.error_code == expected_error && result.bot_user_id.empty()
                        && result.connection.owner_user_id.empty() && result.connection.connection_id.empty()
                        && result.conversation_id.empty() && result.peer_user_id.empty() && result.message_id.empty()
                        && result.attachment_id.empty() && result.filename.empty() && result.mime_type.empty()
                        && result.size_bytes == 0 && result.offset_bytes == 0 && !result.complete
                        && result.content.empty() && !result.document_media,
                        "Failed attachment read retained partial authority, attributes or bytes");
                    break;
                }
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.connection.owner_user_id == request.owner_user_id
                    && result.connection.connection_id == request.connection_id
                    && result.connection.pause_revision == request.pause_revision
                    && (result.connection.execution_permissions & 1)
                    && result.conversation_id == request.conversation_id && result.message_id == request.message_id
                    && result.attachment_id == request.attachment_id && result.filename == text("filename")
                    && result.mime_type == text("mime_type") && result.size_bytes == static_cast<long long>(reference.size())
                    && result.offset_bytes == request.offset_bytes
                    && (text("peer_user_id").empty() || result.peer_user_id == text("peer_user_id")),
                    "Actual attachment chunk identity or metadata differs");
                verify_document(result.document_media);
                const auto expected = reference.substr(static_cast<std::size_t>(request.offset_bytes), request.limit_bytes);
                require(result.content == expected && result.complete == (request.offset_bytes + expected.size() == reference.size()),
                    "Actual attachment bytes or EOF differs from independent owner reference");
                downloaded += result.content;
                ++chunks;
                if (!download || result.complete) {
                    require(expected_error.empty(), "Expected later attachment error did not occur");
                    if (download) {
                        require(downloaded == reference, "Whole attachment differs from canonical owner reference");
                    }
                    break;
                }
                require(!result.content.empty(), "Incomplete attachment read made no progress");
                request.offset_bytes += result.content.size();
            }
        } else if (mode == "set-username") {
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
        } else if (mode == "events" || mode == "photo-events" || mode == "file-events" || mode == "voice-events"
            || mode == "music-events" || mode == "video-events" || mode == "video-note-events"
            || mode == "animation-events" || mode == "sticker-events" || mode == "edit-events") {
            const backend::BusinessBotEventsQuery query{text("owner_user_id"), text("connection_id"),
                number("after_event_id"), int(number("limit", 30))};
            const auto result = mode == "edit-events" ? client.business_bot_edit_events(query)
                : mode == "sticker-events" ? client.business_bot_sticker_events(query)
                : mode == "animation-events" ? client.business_bot_animation_events(query)
                : mode == "video-note-events" ? client.business_bot_video_note_events(query)
                : mode == "video-events" ? client.business_bot_video_events(query)
                : mode == "music-events" ? client.business_bot_music_events(query)
                : mode == "voice-events" ? client.business_bot_voice_events(query)
                : mode == "file-events" ? client.business_bot_file_events(query)
                : mode == "photo-events" ? client.business_bot_photo_events(query) : client.business_bot_events(query);
            if (!expected_error.empty()) {
                require(!result.ok && result.error_code == expected_error && result.events.empty()
                    && result.bot_user_id.empty() && result.connection.owner_user_id.empty(), "Event failure retained partial data");
            } else {
                require(result.ok && result.bot_user_id == client.user_id()
                    && result.events.size() == number("expected_count"), "Actual text event page differs");
                if (transport::find_member(input, "expected_next_event_id")) {
                    require(result.next_event_id == number("expected_next_event_id")
                        && result.has_more == bool(number("expected_has_more")), "Actual event cursor differs");
                }
                if (!result.events.empty() && !text("message_id").empty()) {
                    require(result.events.front().message.message_id == text("message_id")
                        && result.events.front().message.text == text("expected_text"), "Actual text event differs");
                    if (mode == "photo-events" || mode == "file-events" || mode == "voice-events"
                        || mode == "music-events" || mode == "video-events" || mode == "video-note-events"
            || mode == "animation-events" || mode == "sticker-events") {
                        const auto& message = result.events.front().message;
                        require(message.attachment_id == text("attachment_id") && message.filename == text("filename")
                            && message.mime_type == text("mime_type") && message.size_bytes == number("size_bytes"),
                            "Actual attachment event metadata differs");
                        if (mode == "file-events" || mode == "voice-events" || mode == "music-events"
                            || mode == "video-events" || mode == "video-note-events"
            || mode == "animation-events" || mode == "sticker-events") {
                            verify_document(message.document_media);
                        }
                    }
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
