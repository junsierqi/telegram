#include "backend/chat_backend.h"
#include "chat/chat_store.h"
#include "media/document_media.h"
#include "transport/document_media_codec.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace media = telegram_like::client::media;
namespace transport = telegram_like::client::transport;
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace {
void require(bool value, const char* text) {
    if (!value) {
        throw std::runtime_error(text);
    }
}
std::optional<media::DocumentMedia> decode(const std::string& json) {
    transport::JsonValue value;
    transport::JsonParser parser(json);
    require(parser.parse(value) && value.as_object(), "Test payload parse failed");
    return transport::read_document_media(*value.as_object());
}
const chat::Message& message(const chat::ChatStore& store, const std::string& id) {
    const auto* room = store.selected_conversation();
    require(room, "Selected media room absent");
    const auto found = std::find_if(room->messages.begin(), room->messages.end(),
                                    [&](const auto& value) { return value.message_id == id; });
    require(found != room->messages.end(), "Media message absent");
    return *found;
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 2, "Expected isolated cache path");
        const media::DocumentMedia animation{media::DocumentMediaKind::Animation, 64, 48, 1000},
            regular{media::DocumentMediaKind::Regular, 64, 48, 1000};
        require(media::valid_document_media(animation) &&
                    media::is_animation(animation, "video/mp4") &&
                    media::is_gifv(animation, "video/mp4"),
                "Typed MP4 animation not recognized");
        require(!media::is_animation(regular, "video/mp4") &&
                    !media::is_animation(std::nullopt, "video/mp4") &&
                    !media::is_gifv(animation, "video/webm") &&
                    media::is_animation(std::nullopt, "image/gif"),
                "Ordinary MP4 promoted or legacy GIF broken");
        const auto encoded = transport::document_media_json(animation);
        require(decode("{\"document_media\":" + encoded + "}") == animation,
                "Canonical metadata JSON roundtrip failed");
        const media::DocumentMedia voice{media::DocumentMediaKind::Voice, 0, 0, 1234},
            music{media::DocumentMediaKind::Music, 0, 0, 4321},
            video_note{media::DocumentMediaKind::VideoNote, 64, 64, 1000};
        for (const auto& document : {voice, music, video_note}) {
            require(decode("{\"document_media\":" + transport::document_media_json(document) + "}") == document,
                "Normalized voice/music/video-note metadata did not roundtrip");
        }
        require(media::is_voice_message(voice, "audio/wav", "recording.wav")
            && !media::is_voice_message(music, "audio/wav", "voice-message.wav")
            && media::is_music(music, "audio/wav", "voice-message.wav")
            && media::is_video_note(video_note, "video/mp4", "clip.mp4")
            && media::is_voice_message({}, "audio/wav", "voice-message.wav")
            && media::is_video_note({}, "video/mp4", "VIDEO-MESSAGE.MP4")
            && !media::is_voice_message({}, "audio/wav", "track.wav"),
            "Normalized media type lost precedence over legacy filename conventions");
        require(media::shared_media_category(voice, "audio/wav") == media::SharedMediaCategory::Voice
            && media::shared_media_category(music, "audio/wav") == media::SharedMediaCategory::Music
            && media::shared_media_category(video_note, "video/mp4") == media::SharedMediaCategory::VideoNote,
            "Typed audio/video-note shared-media categories were lost");
        require(!media::valid_document_media_for_mime(voice, "image/png")
            && !media::valid_document_media_for_mime(music, "video/mp4")
            && !media::valid_document_media_for_mime(video_note, "audio/wav")
            && !media::valid_document_media({media::DocumentMediaKind::Voice, 64, 64, 0})
            && !media::valid_document_media({media::DocumentMediaKind::VideoNote, 64, 48, 0}),
            "Invalid audio/video-note MIME or dimensions were accepted");
        const media::DocumentMedia file_media{media::DocumentMediaKind::File, 64, 48, 1000, std::nullopt};
        require(decode("{\"document_media\":" + transport::document_media_json(file_media) + "}") == file_media &&
                    media::is_sent_as_file(file_media) && media::inline_media_mime(file_media, "image/gif").empty() &&
                    !media::is_animation(file_media, "image/gif") && !media::is_gifv(file_media, "video/mp4") &&
                    media::inline_media_mime(regular, "video/mp4") == "video/mp4",
                "File presentation lost its type or fell back to inline playback");
        require(!decode("{}") && !decode("{\"document_media\":null}") &&
                    !decode("{\"document_media\":\"animation\"}") &&
                    !decode("{\"document_media\":{\"kind\":\"future-kind\"}}"),
                "Unknown metadata became known");
        for (const std::string value : {"-1", "1.5", "true", "\"64\"", "2147483648"}) {
            require(!decode("{\"document_media\":{\"kind\":\"animation\",\"width\":" + value +
                            ",\"height\":48}}"),
                    "Invalid numeric metadata accepted");
        }
        require(
            !decode(
                "{\"document_media\":{\"kind\":\"animation\",\"width\":65536,\"height\":65536}}") &&
                !decode("{\"document_media\":{\"kind\":\"animation\",\"width\":1}}") &&
                !decode("{\"document_media\":{\"kind\":\"animation\",\"duration_ms\":"
                        "9007199254740992}}"),
            "Pixel/dimension/exact integer bounds ignored");
        const media::DocumentMedia unknownSize{media::DocumentMediaKind::Animation, 0, 0,
                                               media::maximum_document_duration_ms};
        require(decode("{\"document_media\":" + transport::document_media_json(unknownSize) +
                       "}") == unknownSize,
                "Unknown dimensions or exact maximum duration lost");
        auto invalid = animation;
        invalid.kind = static_cast<media::DocumentMediaKind>(99);
        require(!media::valid_document_media(invalid) &&
                    transport::document_media_json(invalid).empty() &&
                    !media::is_animation(invalid, "video/mp4"),
                "Invalid typed enum became animation");
        auto project = backend::make_backend();
        require(project && project->capabilities().document_media_upload,
                "Project provider omitted its document media upload capability");
        const auto unavailable = project->send_attachment_with_document_media(
            "room", "", "clip.mp4", "video/mp4", "fixture", animation);
        require(!unavailable.ok && unavailable.error_code == "transport_error",
                "Disconnected typed upload did not report transport failure");
        require(project->send_attachment_with_document_media(
                    "room", "", "photo.png", "image/png", "fixture", animation).error_code
                    == "invalid_document_media"
                && project->send_attachment_chunked_with_document_media(
                    "room", "", "audio.ogg", "audio/ogg", "fixture", animation).error_code
                    == "invalid_document_media"
                && !media::is_animation(animation, "image/png"),
                "An unsupported animation MIME type reached the transport or inline player");
        require(project->send_attachment_chunked_with_document_media(
                           "room", "", "clip.mp4", "video/mp4", "fixture", invalid)
                        .error_code == "invalid_document_media",
                "Invalid chunk metadata not rejected");

        chat::ChatStore store;
        store.set_account_scope("media-scope");
        store.set_current_user("alice");
        backend::SyncResult sync;
        sync.ok = true;
        backend::SyncedConversation room;
        room.conversation_id = "room";
        room.title = "Media";
        room.participant_user_ids = {"alice", "blake"};
        backend::SyncedMessage clip;
        clip.message_id = "clip";
        clip.sender_user_id = "blake";
        clip.attachment_id = "blob";
        clip.filename = "clip.mp4";
        clip.mime_type = "video/mp4";
        clip.document_media = animation;
        room.messages.push_back(clip);
        sync.conversations.push_back(room);
        store.apply_sync(sync);
        store.set_selected_conversation("room");
        require(message(store, "clip").document_media == animation, "Sync lost animation metadata");
        const auto pending = store.add_pending_attachment_message("room", "", "clip.mp4",
                                                                  "video/mp4", 10, 1000, animation);
        require(message(store, pending).document_media == animation &&
                    store.delivery_tick("room", pending) == "pending",
                "Pending lost typed media");
        store.fail_pending_message("room", pending, "fixture");
        require(message(store, pending).document_media == animation,
                "Failed pending lost typed media");
        backend::MessageResult ack;
        ack.ok = true;
        ack.message_id = "ack";
        ack.sender_user_id = "alice";
        ack.attachment_id = "ack-blob";
        ack.mime_type = "video/mp4";
        ack.document_media = animation;
        store.resolve_pending_message("room", pending, ack);
        require(message(store, "ack").document_media == animation, "ACK lost typed media");
        const auto envelope = "{\"payload\":{\"conversation_id\":\"room\",\"message_id\":\"push\","
                              "\"sender_user_id\":\"blake\",\"mime_type\":\"video/"
                              "mp4\",\"attachment_id\":\"push-blob\",\"document_media\":" +
                              encoded + "}}";
        require(transport::read_envelope_document_media(envelope) == animation,
                "Envelope codec lost attributes");
        store.apply_push("message_deliver", envelope);
        require(message(store, "push").document_media == animation, "Push lost attributes");
        auto history = sync;
        history.conversations[0].messages[0].message_id = "history";
        store.apply_history_page(history);
        require(message(store, "history").document_media == animation, "History lost attributes");
        std::string error;
        require(store.save_to_file(argv[1], &error), "Typed media cache save failed");
        chat::ChatStore loaded;
        loaded.set_account_scope("media-scope");
        loaded.set_current_user("alice");
        require(loaded.load_from_file(argv[1], &error) &&
                    message(loaded, "clip").document_media == animation &&
                    message(loaded, "ack").document_media == animation,
                "Typed media cache roundtrip failed");
        chat::ChatStore other;
        other.set_account_scope("other-scope");
        other.set_current_user("alice");
        require(!other.load_from_file(argv[1], &error) && other.conversation_view().empty(),
                "Media cache crossed account scope");
        auto changed = sync;
        changed.full_snapshot = false;
        changed.conversations[0].messages[0].document_media = regular;
        loaded.apply_incremental_sync(changed);
        require(message(loaded, "clip").document_media == regular &&
                    !media::is_animation(message(loaded, "clip").document_media, "video/mp4"),
                "Explicit regular did not replace animation");
        loaded.apply_message_deleted("room", "clip");
        loaded.apply_incremental_sync(sync);
        require(message(loaded, "clip").deleted, "Metadata replay resurrected tombstone");
        auto legacy = sync;
        legacy.conversations[0].messages[0].document_media.reset();
        store.apply_sync(legacy);
        require(store.save_to_file(argv[1], &error), "Legacy media cache save failed");
        std::ifstream file(argv[1]);
        const std::string cache((std::istreambuf_iterator<char>(file)), {});
        require(cache.find("document_media") == std::string::npos,
                "Absent legacy metadata changed cache output");
        loaded.set_current_user("other");
        require(loaded.conversation_view().empty(), "Actor change retained media state");
        std::cout << "[ok] portable document media animation-regular-legacy/voice-music-video-note/strict codec/exact "
                     "integers/pixel bounds/default upload "
                     "unavailable/pending-ACK/sync-push-history/cache/tombstones/actor scope\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
