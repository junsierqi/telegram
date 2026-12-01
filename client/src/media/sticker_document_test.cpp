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
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}
std::optional<media::DocumentMedia> decode(const std::string& json) {
    transport::JsonValue value;
    transport::JsonParser parser(json);
    require(parser.parse(value) && value.as_object(), "Test JSON invalid");
    return transport::read_document_media(*value.as_object());
}
std::optional<media::DocumentMedia> roundtrip(const media::DocumentMedia& value) {
    return decode("{\"document_media\":" + transport::document_media_json(value) + "}");
}
const chat::Message& message(const chat::ChatStore& store, const std::string& id) {
    const auto* room = store.selected_conversation();
    require(room, "Selected room missing");
    const auto found = std::find_if(room->messages.begin(), room->messages.end(),
                                    [&](const auto& value) { return value.message_id == id; });
    require(found != room->messages.end(), "Sticker message missing");
    return *found;
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 2, "Expected isolated cache path");
        const media::DocumentMedia regular{media::DocumentMediaKind::Regular, 64, 48, 1000};
        const media::DocumentMedia animation{media::DocumentMediaKind::Animation, 64, 48, 1000};
        require(transport::document_media_json(regular) ==
                        "{\"kind\":\"regular\",\"width\":64,\"height\":48,\"duration_ms\":1000}" &&
                    transport::document_media_json(animation) ==
                        "{\"kind\":\"animation\",\"width\":64,\"height\":48,\"duration_ms\":1000}",
                "Legacy wire bytes changed");
        media::DocumentMedia sticker{
            media::DocumentMediaKind::Sticker, 64, 64, 1000,
            media::StickerDocument{media::StickerFormat::Webm, media::StickerSetKind::CustomEmoji,
                                   "\xf0\x9f\x98\x80\"\\\n", std::string("opaque/\"\\\0id", 12),
                                   true, true}};
        require(media::valid_document_media(sticker) && roundtrip(sticker) == sticker,
                "Sticker Unicode/escaped flags roundtrip failed");
        for (auto format :
             {media::StickerFormat::Webp, media::StickerFormat::Tgs, media::StickerFormat::Webm}) {
            for (auto kind : {media::StickerSetKind::Regular, media::StickerSetKind::Masks,
                              media::StickerSetKind::CustomEmoji}) {
                auto value = sticker;
                value.sticker->format = format;
                value.sticker->set_kind = kind;
                value.sticker->text_color = kind == media::StickerSetKind::CustomEmoji;
                require(roundtrip(value) == value &&
                            media::is_sticker(value, media::sticker_mime(format)),
                        "Format/set taxonomy lost");
                require(!media::is_sticker(value, "image/gif") &&
                            !media::valid_document_media_for_mime(value, "video/mp4"),
                        "Mismatched MIME became sticker");
            }
        }
        require(!media::is_sticker(std::nullopt, "video/webm") &&
                    !media::is_sticker(regular, "image/webp") &&
                    !media::is_animation(sticker, "video/webm"),
                "Unknown/regular file promoted or sticker became GIF");
        for (int mode = 0; mode < 8; ++mode) {
            auto invalid = sticker;
            if (mode == 0) {
                invalid.sticker.reset();
            }
            if (mode == 1) {
                invalid.kind = media::DocumentMediaKind::Animation;
            }
            if (mode == 2) {
                invalid.width = 0;
            }
            if (mode == 3) {
                invalid.width = 2561;
                invalid.height = 2560;
            }
            if (mode == 4) {
                invalid.sticker->format = static_cast<media::StickerFormat>(99);
            }
            if (mode == 5) {
                invalid.sticker->set_kind = static_cast<media::StickerSetKind>(99);
            }
            if (mode == 6) {
                invalid.sticker->set_kind = media::StickerSetKind::Regular;
            }
            if (mode == 7) {
                invalid.duration_ms = -1;
            }
            require(!media::valid_document_media(invalid) &&
                        transport::document_media_json(invalid).empty(),
                    "Invalid typed sticker accepted");
        }
        for (const std::string object :
             {"{}", "null", "{\"format\":\"future\",\"set_kind\":\"regular\"}",
              "{\"format\":\"webm\",\"set_kind\":\"future\"}",
              "{\"format\":\"webm\",\"set_kind\":\"regular\",\"text_color\":true}",
              "{\"format\":\"webm\",\"set_kind\":\"custom_emoji\",\"alt\":7}",
              "{\"format\":\"webm\",\"set_kind\":\"custom_emoji\",\"set_id\":false}",
              "{\"format\":\"webm\",\"set_kind\":\"custom_emoji\",\"premium\":1}",
              "{\"format\":\"webm\",\"set_kind\":\"custom_emoji\",\"text_color\":\"true\"}"}) {
            require(!decode("{\"document_media\":{\"kind\":\"sticker\",\"width\":64,\"height\":64,"
                            "\"sticker\":" +
                            object + "}}"),
                    "Malformed sticker JSON accepted");
        }
        require(
            !decode("{\"document_media\":{\"kind\":\"regular\",\"sticker\":{}}}") &&
                !decode("{\"document_media\":{\"kind\":\"sticker\",\"width\":64,\"height\":64}}"),
            "Contradictory/missing payload accepted");
        auto exact = sticker;
        exact.width = 2560;
        exact.height = 2560;
        require(media::valid_document_media(exact), "Source area maximum rejected");
        exact.width = 5120;
        exact.height = 1280;
        require(media::valid_document_media(exact), "Invented per-side512 limit");

        chat::ChatStore store;
        store.set_account_scope("sticker-provider-a");
        store.set_current_user("alice");
        backend::SyncResult sync;
        sync.ok = true;
        backend::SyncedConversation room;
        room.conversation_id = "room";
        room.title = "Stickers";
        room.participant_user_ids = {"alice", "bob"};
        backend::SyncedMessage clip;
        clip.message_id = "sticker";
        clip.sender_user_id = "bob";
        clip.attachment_id = "blob";
        clip.filename = "clip.webm";
        clip.mime_type = "video/webm";
        clip.document_media = sticker;
        room.messages.push_back(clip);
        sync.conversations.push_back(room);
        store.apply_sync(sync);
        store.set_selected_conversation("room");
        require(message(store, "sticker").document_media == sticker, "Sync dropped sticker");
        const auto pending = store.add_pending_attachment_message("room", "", "clip.webm",
                                                                  "video/webm", 99, 1000, sticker);
        require(message(store, pending).document_media == sticker, "Pending dropped sticker");
        store.fail_pending_message("room", pending, "fixture");
        require(message(store, pending).document_media == sticker, "Failure dropped sticker");
        backend::MessageResult ack;
        ack.ok = true;
        ack.message_id = "ack";
        ack.sender_user_id = "alice";
        ack.attachment_id = "blob";
        ack.mime_type = "video/webm";
        ack.document_media = sticker;
        store.resolve_pending_message("room", pending, ack);
        require(message(store, "ack").document_media == sticker, "ACK dropped sticker");
        const auto wire = transport::document_media_json(sticker);
        const auto envelope =
            "{\"payload\":{\"conversation_id\":\"room\",\"message_id\":\"push\",\"sender_user_id\":"
            "\"bob\",\"mime_type\":\"video/webm\",\"attachment_id\":\"blob\",\"document_media\":" +
            wire + "}}";
        require(transport::read_envelope_document_media(envelope) == sticker,
                "Envelope dropped sticker");
        store.apply_push("message_deliver", envelope);
        require(message(store, "push").document_media == sticker, "Push dropped sticker");
        auto history = sync;
        history.conversations[0].messages[0].message_id = "history";
        store.apply_history_page(history);
        require(message(store, "history").document_media == sticker, "History dropped sticker");
        std::string error;
        require(store.save_to_file(argv[1], &error), "Sticker cache save failed");
        chat::ChatStore loaded;
        loaded.set_account_scope("sticker-provider-a");
        loaded.set_current_user("alice");
        require(loaded.load_from_file(argv[1], &error) &&
                    message(loaded, "sticker").document_media == sticker &&
                    message(loaded, "ack").document_media == sticker &&
                    message(loaded, "push").document_media == sticker &&
                    message(loaded, "history").document_media == sticker,
                "Cache dropped sticker attributes");
        chat::ChatStore other;
        other.set_account_scope("sticker-provider-b");
        other.set_current_user("alice");
        require(!other.load_from_file(argv[1], &error) && other.conversation_view().empty(),
                "Sticker cache crossed provider");
        auto changed = sync;
        changed.full_snapshot = false;
        changed.conversations[0].messages[0].document_media = regular;
        loaded.apply_incremental_sync(changed);
        require(message(loaded, "sticker").document_media == regular,
                "Sticker type did not retire");
        loaded.apply_message_deleted("room", "sticker");
        loaded.apply_incremental_sync(sync);
        require(message(loaded, "sticker").deleted, "Sticker replay resurrected tombstone");
        loaded.set_current_user("other");
        require(loaded.conversation_view().empty(), "Actor change retained sticker state");
        auto legacy = sync;
        legacy.conversations[0].messages[0].document_media.reset();
        store.apply_sync(legacy);
        require(store.save_to_file(argv[1], &error), "Legacy cache save failed");
        std::ifstream file(argv[1]);
        const std::string cache((std::istreambuf_iterator<char>(file)), {});
        require(cache.find("document_media") == std::string::npos,
                "Absent metadata changed legacy cache");
        std::cout << "[ok] portable sticker formats/sets/flags/opaque escaping/strict "
                     "errors/legacy bytes/source area/MIME "
                     "boundaries/sync-pending-ACK-push-history-cache/tombstone/account scope\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
