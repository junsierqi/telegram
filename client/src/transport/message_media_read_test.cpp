#include "transport/message_media_read.h"

#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace media = telegram_like::client::media;
namespace transport = telegram_like::client::transport;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

const chat::Message& item(const chat::ChatStore& store, const backend::MessageMediaReadTarget& target) {
    for (const auto& conversation : store.conversation_view()) {
        if (conversation.conversation_id == target.conversation_id) {
            for (const auto& message : conversation.messages) {
                if (message.message_id == target.message_id) {
                    return message;
                }
            }
        }
    }
    throw std::runtime_error("Expected loaded message missing");
}

backend::MessageMediaReadResult confirmed(backend::MessageMediaReadTarget target) {
    backend::MessageMediaReadResult result;
    result.ok = true;
    result.target = std::move(target);
    return result;
}

std::string event(const backend::MessageMediaReadTarget& target, const std::string& flag = "false") {
    return "{\"type\":\"message_media_read_update\",\"payload\":{\"conversation_id\":\""
        + target.conversation_id + "\",\"message_id\":\"" + target.message_id
        + "\",\"attachment_id\":\"" + target.attachment_id + "\",\"media_unread\":" + flag + "}}";
}

void units() {
    transport::JsonValue root;
    require(transport::JsonParser("{\"media_unread\":false}").parse(root), "Flag fixture invalid");
    require(transport::read_media_unread(*root.as_object()) == std::optional<bool>(false), "False flag lost");
    require(transport::JsonParser("{\"media_unread\":\"false\"}").parse(root), "Flag fixture invalid");
    require(!transport::read_media_unread(*root.as_object()), "Malformed flag became known");
    backend::MessageMediaReadTarget target {"room", "voice", "body"};
    for (const auto& flag : {"true", "0", "null", "\"false\""}) {
        require(transport::JsonParser(event(target, flag)).parse(root), "Receipt fixture invalid");
        require(!transport::read_media_read_update(*root.as_object()), "Malformed receipt accepted");
    }
    require(transport::JsonParser(event(target)).parse(root), "Receipt fixture invalid");
    require(transport::read_media_read_update(*root.as_object()) == target, "Typed receipt rejected");
    transport::ControlPlaneClient disconnected;
    require(disconnected.mark_message_media_read({}).error_code == "invalid_input_payload", "Empty request escaped preflight");

    chat::ChatStore store;
    store.set_account_scope("owned-service/account");
    store.set_current_user("reader");
    backend::SyncResult sync;
    sync.ok = true;
    backend::SyncedConversation conversation;
    conversation.conversation_id = "room";
    conversation.participant_user_ids = {"sender", "reader"};
    conversation.read_markers = {{"reader", "voice"}};
    backend::SyncedMessage voice;
    voice.message_id = "voice";
    voice.sender_user_id = "sender";
    voice.attachment_id = "body";
    voice.mime_type = "audio/wav";
    voice.document_media = media::DocumentMedia {media::DocumentMediaKind::Voice};
    voice.media_unread = true;
    conversation.messages.push_back(voice);
    auto unknown = voice;
    unknown.message_id = "legacy";
    unknown.media_unread.reset();
    conversation.messages.push_back(unknown);
    auto outgoing = voice;
    outgoing.message_id = "outgoing";
    outgoing.sender_user_id = "reader";
    conversation.messages.push_back(outgoing);
    auto music = voice;
    music.message_id = "music";
    music.document_media->kind = media::DocumentMediaKind::Music;
    conversation.messages.push_back(music);
    auto queued = voice;
    queued.message_id = "scheduled";
    queued.scheduled = true;
    conversation.messages.push_back(queued);
    sync.conversations.push_back(conversation);
    store.apply_sync(sync);
    store.set_selected_conversation("room");
    require(store.media_read_targets("body") == std::vector{target}, "Targets included unknown/own/music/scheduled bodies");
    const auto markers = store.conversation_view().front().read_markers.front().last_read_message_id;
    require(!store.apply_media_read({}), "Failed acknowledgement cleared media");
    require(!store.apply_media_read(confirmed({"room", "voice", "wrong-body"})), "Stale body acknowledgement applied");
    store.apply_push("message_media_read_update", event(target, "\"false\""));
    require(item(store, target).media_unread == std::optional<bool>(true), "Malformed push cleared media");
    require(store.apply_media_read(confirmed(target)), "Valid receipt not applied");
    require(store.media_read_targets("body").empty(), "Confirmed body remained unread");
    store.apply_sync(sync);
    require(item(store, target).media_unread == std::optional<bool>(false), "Stale full snapshot restored unread");
    auto partial = sync;
    partial.conversations.front().full_snapshot = true;
    store.apply_incremental_sync(partial);
    require(item(store, target).media_unread == std::optional<bool>(false), "Stale per-chat snapshot restored unread");
    require(store.conversation_view().front().read_markers.front().last_read_message_id == markers, "Media changed dialog watermark");
    std::stringstream cache;
    require(store.save_to_stream(cache), "Core cache write failed");
    chat::ChatStore restored;
    require(restored.load_from_stream(cache), "Core cache reload failed");
    require(item(restored, target).media_unread == std::optional<bool>(false), "Cache lost false");
    require(!item(restored, {"room", "legacy", "body"}).media_unread, "Cache guessed legacy state");
    require(item(restored, {"room", "outgoing", "body"}).media_unread == std::optional<bool>(true), "Cache lost true");
    sync.conversations.front().messages.front().attachment_id = "replacement";
    store.apply_sync(sync);
    require(item(store, target).media_unread == std::optional<bool>(true), "New attachment inherited read state");
    require(!store.apply_media_read(confirmed(target)), "Old attachment receipt changed replacement");
    target.attachment_id = "replacement";
    store.apply_push("message_media_read_update", event(target));
    require(item(store, target).media_unread == std::optional<bool>(false), "Valid push not applied");
    sync.conversations.front().messages.front().document_media->duration_ms = 2000;
    store.apply_sync(sync);
    require(item(store, target).media_unread == std::optional<bool>(true), "Changed document inherited read state");
    backend::SyncResult delta;
    delta.ok = true;
    backend::SyncedConversation changed;
    changed.conversation_id = "room";
    backend::SyncedChange read;
    read.kind = "media_read";
    read.message_id = "voice";
    read.attachment_id = "replacement";
    read.media_unread = false;
    changed.changes.push_back(read);
    delta.conversations.push_back(changed);
    store.apply_incremental_sync(delta);
    require(item(store, target).media_unread == std::optional<bool>(false), "Delta receipt not applied");
    store.set_current_user("other-reader");
    require(store.conversation_view().empty() && !store.apply_media_read(confirmed(target)), "Receipt crossed owner reset");
    std::cout << "Portable media codec/store/cache/body/owner checks passed\n";
}

void service(int argc, char** argv) {
    require(argc == 6, "Expected port, conversation, message, attachment and mode");
    const backend::MessageMediaReadTarget target {argv[2], argv[3], argv[4]};
    const std::string mode = argv[5];
    const auto port = static_cast<unsigned short>(std::stoi(argv[1]));
    transport::ControlPlaneClient api;
    require(api.connect("127.0.0.1", port), "SDK connection failed");
    require(api.login("bob", "bob_pw", "media-receipt-primary").ok, "SDK login failed");
    chat::ChatStore store;
    store.set_account_scope("real-service/bob");
    store.set_current_user(api.user_id());
    auto sync = api.conversation_sync();
    require(sync.ok, "Real SDK sync failed");
    store.apply_sync(sync);
    require(item(store, target).media_unread == std::optional<bool>(true), "Real SDK lost incoming flag");
    require(store.media_read_targets(target.attachment_id) == std::vector{target}, "Real loaded target missing");
    std::mutex mutex;
    std::condition_variable condition;
    int received = 0;
    auto collect = [&](const std::string& type, const std::string& line) {
        if (type != "message_media_read_update") {
            return;
        }
        transport::JsonValue root;
        if (transport::JsonParser(line).parse(root) && root.is_object()
                && transport::read_media_read_update(*root.as_object()) == target) {
            std::lock_guard lock(mutex);
            ++received;
            condition.notify_all();
        }
    };
    transport::ControlPlaneClient second;
    transport::ControlPlaneClient sender;
    require(second.connect("127.0.0.1", port) && second.login("bob", "bob_pw", "media-receipt-second").ok,
            "Second SDK login failed");
    require(sender.connect("127.0.0.1", port) && sender.login("alice", "alice_pw", "media-receipt-sender").ok,
            "Sender SDK login failed");
    second.set_push_handler(collect);
    sender.set_push_handler(collect);
    const auto first = api.mark_message_media_read(target);
    require(first.ok == (mode == "basic"), "Unexpected first receipt result");
    if (!first.ok) {
        require(first.error_code == (mode == "drop" ? "transport_error" : "bad_response"), "Wrong strict error");
        require(!store.apply_media_read(first)
                && item(store, target).media_unread == std::optional<bool>(true), "Failed reply cleared local state");
    } else {
        require(store.apply_media_read(first), "Confirmed SDK receipt not applied");
    }
    {
        std::unique_lock lock(mutex);
        require(condition.wait_for(lock, std::chrono::seconds(2), [&] { return received >= 2; }), "Real sender/second-device pushes missing");
    }
    const auto retry = api.mark_message_media_read(target);
    require(retry.ok && retry.target == target && store.apply_media_read(retry), "Real receipt retry failed");
    require(store.media_read_targets(target.attachment_id).empty(), "Read body requeued");
    store.apply_incremental_sync(api.conversation_sync_since(store.sync_cursors()));
    require(item(store, target).media_unread == std::optional<bool>(false), "Delta sync lost media state");
    std::stringstream cache;
    require(store.save_to_stream(cache), "SDK cache save failed");
    chat::ChatStore restored;
    require(restored.load_from_stream(cache)
            && item(restored, target).media_unread == std::optional<bool>(false), "SDK cache read state lost");
    second.disconnect();
    sender.disconnect();
    api.disconnect();
    std::cout << "Real SDK receipt/push/delta/cache/retry passed: " << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            units();
        } else {
            service(argc, argv);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
