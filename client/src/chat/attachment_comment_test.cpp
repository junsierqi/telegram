#include "chat/chat_store.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

chat::ChatStore fixture() {
    chat::ChatStore store;
    store.set_account_scope("qr-photo-tests");
    store.set_current_user("alice");
    backend::SyncResult sync;
    sync.ok = true;
    for (const auto* id : {"room-a", "room-b"}) {
        backend::SyncedConversation room;
        room.conversation_id = id;
        room.participant_user_ids = {"alice", "bob"};
        sync.conversations.push_back(room);
    }
    store.apply_sync(sync);
    return store;
}

std::string encoded(const chat::ChatStore& store) {
    std::ostringstream out;
    require(store.save_to_stream(out), "Could not save original QR intent");
    return out.str();
}

chat::PendingAttachmentSend photo(chat::ChatStore& store, const std::string& room, long long when = 0) {
    backend::MessageSendOptions options;
    options.media_clear_draft = false;
    options.silent = true;
    options.scheduled_at_ms = when;
    const auto local = store.add_pending_attachment_send(room, "telegram-like://business/original",
        "qr-code.png", "image/png", 100, options);
    const auto result = store.pending_attachment_send(room, local);
    require(result.has_value(), "Could not admit original photo");
    return *result;
}

backend::MessageResult acknowledgement(const chat::PendingTextSend& text) {
    backend::MessageResult result;
    result.ok = true;
    result.request_id = text.request_id;
    result.sender_user_id = text.sender_user_id;
    result.conversation_id = text.conversation_id;
    result.message_id = "confirmed-comment";
    result.text = text.text;
    result.formatting = text.formatting;
    result.silent = text.options.silent;
    result.scheduled_at_ms = text.options.scheduled_at_ms;
    result.scheduled = result.scheduled_at_ms != 0;
    result.created_at_ms = 2000;
    return result;
}

void verify(const std::string& output) {
    for (const long long when : {0LL, 253402300000000LL}) {
        auto store = fixture();
        auto ordinary = photo(store, "room-a", when);
        require(store.attachment_comment_confirmed(ordinary), "Independent old photo blocked");
        if (!output.empty() && !when) {
            std::ofstream(output + "/ordinary.json") << encoded(store);
        }
        backend::MessageSendOptions options;
        options.clear_draft = false;
        options.silent = true;
        options.scheduled_at_ms = when;
        const auto comments = store.add_pending_text_send_batch({"room-a", "room-b"}, "Original rich comment", options);
        require(comments.size() == 2, "Fanout comment identities missing");
        auto first = photo(store, "room-a", when);
        auto second = photo(store, "room-b", when);
        require(store.link_attachment_comment(first, comments[0])
            && store.link_attachment_comment(second, comments[1]), "Photo comment association refused");
        first = *store.pending_attachment_send(first.conversation_id, first.local_message_id);
        second = *store.pending_attachment_send(second.conversation_id, second.local_message_id);
        require(first.body_key == first.request_id + ".comment-photo"
            && first.request_id != comments[0].request_id && chat::valid_pending_attachment_send(first),
            "Original wire identity or tagged old-reader refusal missing");
        require(!store.attachment_comment_confirmed(first)
            && store.pending_attachment_comment(first)->request_id == comments[0].request_id
            && !store.rollback_pending_text_send_batch(comments), "Unconfirmed photo lost its original comment");
        auto bad = first;
        bad.comment.reset();
        require(!chat::valid_pending_attachment_send(bad), "Missing dependency downgraded to standalone photo");
        bad = first;
        bad.body_key = bad.request_id;
        require(!chat::valid_pending_attachment_send(bad), "Untagged dependency accepted");
        const auto saved = encoded(store);
        const auto reopened = [](const std::string& bytes) {
            chat::ChatStore result;
            std::istringstream input(bytes);
            require(result.load_from_stream(input), "Original outbox snapshot could not reopen");
            return result;
        };
        for (const bool remove_comment : {false, true}) {
            auto removed = reopened(saved);
            removed.apply_message_deleted(first.conversation_id,
                remove_comment ? comments[0].local_message_id : first.local_message_id);
            auto restored_removal = reopened(encoded(removed));
            require(!restored_removal.pending_attachment_send(first.conversation_id, first.local_message_id)
                && !restored_removal.pending_text_send(comments[0].conversation_id, comments[0].local_message_id)
                && restored_removal.pending_attachment_send(second.conversation_id, second.local_message_id)
                && restored_removal.pending_attachment_send(ordinary.conversation_id, ordinary.local_message_id),
                "Outbox removal orphaned its dependency or removed another original recipient");
            restored_removal.resolve_pending_message(comments[0].conversation_id, comments[0].local_message_id,
                acknowledgement(comments[0]));
            require(!restored_removal.pending_attachment_send(first.conversation_id, first.local_message_id)
                && !restored_removal.pending_text_send(comments[0].conversation_id, comments[0].local_message_id),
                "A late acknowledgement resurrected a cancelled QR operation");
            (void)reopened(encoded(restored_removal));
        }
        auto shared = reopened(saved);
        const auto third = photo(shared, first.conversation_id, when);
        require(shared.link_attachment_comment(third, comments[0]), "Shared original comment could not link");
        shared.apply_message_deleted(first.conversation_id, first.local_message_id);
        require(shared.pending_text_send(comments[0].conversation_id, comments[0].local_message_id)
            && shared.pending_attachment_send(third.conversation_id, third.local_message_id),
            "Removing one image cancelled a comment still required by another image");
        shared = reopened(encoded(shared));
        shared.apply_message_deleted(third.conversation_id, third.local_message_id);
        require(!shared.pending_text_send(comments[0].conversation_id, comments[0].local_message_id),
            "Last image removal retained its orphaned unconfirmed local comment");
        (void)reopened(encoded(shared));
        auto edited = reopened(saved);
        edited.apply_message_edited(comments[0].conversation_id, comments[0].local_message_id, "Changed", {});
        const auto preserved_comment = edited.pending_attachment_comment(first);
        require(preserved_comment && preserved_comment->text == comments[0].text,
            "Local editing changed the original dependent comment once payload");
        if (!output.empty() && !when) {
            std::ofstream(output + "/dependent.json") << saved;
        }
        chat::ChatStore restored;
        std::istringstream input(saved);
        std::string error;
        require(restored.load_from_stream(input, &error), "Valid dependency did not survive restart");
        const auto retry = restored.retry_pending_attachment_send(first.conversation_id, first.local_message_id);
        require(retry && retry->request_id == first.request_id && retry->body_key == first.body_key
            && !restored.attachment_comment_confirmed(*retry), "Restart changed original photo identity/order");
        auto ack = acknowledgement(comments[0]);
        ack.request_id = comments[1].request_id;
        restored.resolve_pending_message("room-a", comments[0].local_message_id, ack);
        require(!restored.attachment_comment_confirmed(first), "Wrong request unlocked photo");
        ack = acknowledgement(comments[0]);
        ack.text = "Changed";
        restored.resolve_pending_message("room-a", comments[0].local_message_id, ack);
        require(!restored.attachment_comment_confirmed(first), "Different comment unlocked photo");
        ack = acknowledgement(comments[0]);
        ack.replayed = true;
        restored.resolve_pending_message("room-a", comments[0].local_message_id, ack);
        require(restored.attachment_comment_confirmed(first)
            && !restored.pending_attachment_comment(first)
            && !restored.attachment_comment_confirmed(second), "Replay did not confirm only its original recipient");
        chat::ChatStore after_ack;
        std::istringstream confirmed(encoded(restored));
        require(after_ack.load_from_stream(confirmed, &error) && after_ack.attachment_comment_confirmed(first),
            "Confirmed comment attestation lost on restart");
        after_ack.apply_message_deleted(first.conversation_id, first.local_message_id);
        bool confirmed_comment_survived = false;
        for (const auto& peer : after_ack.conversation_view()) {
            for (const auto& row : peer.messages) {
                confirmed_comment_survived |= row.message_id == "confirmed-comment" && !row.deleted;
            }
        }
        require(confirmed_comment_survived && !after_ack.pending_attachment_send(first.conversation_id, first.local_message_id),
            "Image removal deleted its already confirmed service comment");
        (void)reopened(encoded(after_ack));
        require(!restored.rollback_pending_attachment_sends({first}), "Confirmed admission was rolled back");
        require(store.rollback_pending_attachment_sends({first, second})
            && store.rollback_pending_text_send_batch(comments), "Unsent batch rollback left linked rows");
        auto malformed = saved;
        const auto field = malformed.find("send_attachment_comment");
        require(field != std::string::npos, "Dependency not persisted");
        malformed.replace(field, std::string("send_attachment_comment").size(), "unknown_attachment_comment");
        chat::ChatStore rejected;
        std::istringstream missing(malformed);
        require(!rejected.load_from_stream(missing, &error), "Missing metadata permitted independent replay");
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        verify(argc == 2 ? argv[1] : "");
        std::cout << "[ok] original photo/comment dependency, rollback, replay, restart and refusal\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
