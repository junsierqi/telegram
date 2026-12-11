#include "backend/chat_backend.h"
#include "chat/chat_store.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace media = telegram_like::client::media;
namespace {
void require(bool value, const char* text) {
    if (!value) {
        throw std::runtime_error(text);
    }
}
const chat::Message& find(const chat::ChatStore& store, const std::string& id) {
    const auto* room = store.selected_conversation();
    require(room, "Options room missing");
    for (const auto& item : room->messages) {
        if (item.message_id == id) {
            return item;
        }
    }
    throw std::runtime_error("Options message missing");
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 2, "Expected isolated options cache path");
        const backend::MessageSendOptions plain;
        require(plain.is_default() && backend::valid_message_send_options(plain),
                "Default options changed");
        auto preserving = plain;
        preserving.clear_draft = false;
        require(!preserving.is_default() && backend::valid_message_send_options(preserving),
                "Explicit text draft policy was mistaken for default options");
        const backend::MessageSendOptions options{"opaque-parent", true, 4102444800000LL};
        require(!options.is_default() && backend::valid_message_send_options(options),
                "Portable options lost intent");
        auto invalid = options;
        invalid.scheduled_at_ms = -1;
        auto project = backend::make_backend();
        require(project && project->capabilities().attachment_send_options,
                "Project provider omitted media options");
        require(project->send_attachment_with_options("room", "", "f.bin",
                                                      "application/octet-stream", "bytes", options)
                        .error_code == "transport_error",
                "Disconnected project upload did not fail");
        int callbacks = 0;
        require(project->send_attachment_with_options("room", "", "f.bin",
                    "application/octet-stream", "bytes", preserving).error_code == "unsupported_provider"
                    && project->send_attachment_chunked_with_options("room", "", "f.bin",
                        "application/octet-stream", "bytes", preserving, {},
                        [&](auto, auto) { ++callbacks; }).error_code == "unsupported_provider"
                    && project->ChatBackend::send_configured_attachment("room", "", "f.bin",
                        "application/octet-stream", "bytes", preserving, {}).error_code == "unsupported_provider"
                    && callbacks == 0,
                "Unsupported media draft policy reached transport or progress callbacks");
        require(project->send_attachment_chunked_with_options(
                           "room", "", "f.bin", "application/octet-stream", "bytes", options, {},
                           [&](auto, auto) { ++callbacks; })
                            .error_code == "transport_error" &&
                    callbacks == 0,
                "Disconnected chunked options started upload");
        require(project->send_attachment_with_options("room", "", "f.bin",
                                                      "application/octet-stream", "bytes", invalid)
                        .error_code == "invalid_send_options",
                "Negative schedule accepted");
        auto bad = media::DocumentMedia{};
        bad.kind = static_cast<media::DocumentMediaKind>(99);
        require(project->send_attachment_with_options(
                           "room", "", "f.bin", "application/octet-stream", "bytes", plain, bad)
                        .error_code == "invalid_document_media",
                "Default typed delegation lost validation");
        chat::ChatStore store;
        store.set_account_scope("media-options");
        store.set_current_user("alice");
        backend::SyncResult seed;
        seed.ok = true;
        backend::SyncedConversation room;
        room.conversation_id = "room";
        room.title = "Room";
        seed.conversations.push_back(room);
        store.apply_sync(seed);
        store.set_selected_conversation("room");
        const auto before = store.conversation_view().size();
        std::ostringstream before_policy;
        require(store.save_to_stream(before_policy), "Could not snapshot media policy fixture");
        require(store.add_pending_attachment_message("room", "", "f.bin", "application/octet-stream",
                    5, 1, {}, preserving).empty(), "Unsupported media policy created a pending row");
        std::ostringstream after_policy;
        require(store.save_to_stream(after_policy) && before_policy.str() == after_policy.str(),
                "Rejected media draft policy partially mutated model or allocator");
        require(store.add_pending_attachment_message("room", "", "f.bin",
                                                     "application/octet-stream", 5, 1, {}, invalid)
                        .empty() &&
                    store.conversation_view().size() == before,
                "Invalid options partially mutated pending model");
        const media::DocumentMedia animation{media::DocumentMediaKind::Animation, 32, 24, 1000};
        const auto id = store.add_pending_attachment_message(
            "room", "caption", "a.mp4", "video/mp4", 5, 1000, animation, options);
        const auto& pending = find(store, id);
        require(pending.reply_to_message_id == options.reply_to_message_id && pending.silent &&
                    pending.scheduled && pending.scheduled_at_ms == options.scheduled_at_ms &&
                    pending.document_media == animation && pending.delivery_state == "pending",
                "Pending attachment dropped options or metadata");
        const auto old = store.add_pending_attachment_message("room", "", "old.bin",
                                                              "application/octet-stream", 3);
        require(find(store, old).reply_to_message_id.empty() && !find(store, old).silent &&
                    !find(store, old).scheduled && find(store, old).scheduled_at_ms == 0,
                "Legacy pending defaults changed");
        auto recurring = options;
        recurring.schedule_repeat_period = 86400;
        require(backend::valid_message_send_options(recurring), "Valid repeat intent rejected");
        const auto recurring_id = store.add_pending_attachment_message("room", "recurring caption", "repeat.mp4",
                                                                       "video/mp4", 5, 1000, animation, recurring);
        require(!recurring_id.empty(), "Recurring pending attachment missing");
        std::ostringstream encoded;
        require(store.save_to_stream(encoded), "Options cache serialization failed");
        {
            std::ofstream file(argv[1], std::ios::binary | std::ios::trunc);
            require(bool(file), "Options isolated cache unavailable");
            file << encoded.str();
            require(bool(file), "Options cache write failed");
        }
        chat::ChatStore reopened;
        reopened.set_account_scope("media-options");
        std::istringstream input(encoded.str());
        require(reopened.load_from_stream(input), "Existing cache codec rejected options");
        reopened.set_selected_conversation("room");
        const auto& restored = find(reopened, id);
        require(restored.reply_to_message_id == options.reply_to_message_id && restored.silent &&
                    restored.scheduled && restored.scheduled_at_ms == options.scheduled_at_ms &&
                    restored.document_media == animation,
                "Existing cache fields lost pending intent");
        require(find(reopened, recurring_id).schedule_repeat_period == 86400,
                "Cache reload dropped recurring attachment intent");
        backend::MessageResult ack;
        ack.ok = true;
        ack.message_id = "canonical-media";
        ack.sender_user_id = "alice";
        ack.filename = "a.mp4";
        ack.mime_type = "video/mp4";
        ack.attachment_id = "canonical-file";
        ack.size_bytes = 5;
        ack.document_media = animation;
        ack.reply_to_message_id = options.reply_to_message_id;
        ack.silent = true;
        ack.scheduled = true;
        ack.scheduled_at_ms = options.scheduled_at_ms;
        store.resolve_pending_message("room", id, ack);
        require(find(store, ack.message_id).attachment_id == ack.attachment_id &&
                    find(store, ack.message_id).scheduled_at_ms == options.scheduled_at_ms &&
                    find(store, ack.message_id).reply_to_message_id == options.reply_to_message_id,
                "Canonical ACK options reconciliation failed");
        auto recurring_ack = ack;
        recurring_ack.message_id = "canonical-recurring-media";
        recurring_ack.schedule_repeat_period = 86400;
        store.resolve_pending_message("room", recurring_id, recurring_ack);
        require(find(store, recurring_ack.message_id).schedule_repeat_period == 86400,
                "Canonical ACK reconciliation dropped recurrence metadata");
        std::cout << "[ok] portable media send options/project capability and disconnect/negative "
                     "atomicity/pending legacy defaults/existing cache codec/canonical ACK\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << '\n';
        return 1;
    }
}
