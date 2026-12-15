#include "chat/chat_store.h"
#include "media/media_group.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;
namespace media = telegram_like::client::media;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

void verify() {
    const std::string group = "media_group_0123456789abcdef0123456789abcdef";
    require(media::valid_media_group_id(group) && media::valid_media_group_id(""), "Valid identity rejected");
    require(!media::valid_media_group_id("media_group_bad")
        && !media::valid_media_group_id(group + "0"), "Malformed identity accepted");
    backend::SyncResult initial;
    initial.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "opaque-peer";
    peer.participant_user_ids = {"owner", "sender"};
    peer.version = 1;
    for (int index = 0; index < 10; ++index) {
        backend::SyncedMessage message;
        message.message_id = "opaque-" + std::to_string(index);
        message.sender_user_id = "sender";
        message.attachment_id = "attachment-" + std::to_string(index);
        message.mime_type = "image/png";
        message.grouped_id = group;
        peer.messages.push_back(message);
    }
    initial.conversations.push_back(peer);
    chat::ChatStore store;
    store.set_account_scope("scope");
    store.set_current_user("owner");
    store.apply_sync(initial);
    const auto current = [&]() -> const auto& { return store.conversation_view().front(); };
    require(current().messages.size() == 10 && current().messages.back().grouped_id == group,
        "Full snapshot lost groups");
    std::stringstream saved;
    require(store.save_to_stream(saved), "Cache write failed");
    const auto cache = saved.str();
    chat::ChatStore loaded;
    loaded.set_account_scope("scope");
    loaded.set_current_user("owner");
    require(loaded.load_from_stream(saved), "Cache reload failed");
    require(loaded.conversation_view().front().messages.back().grouped_id == group, "Cache lost groups");
    auto invalid = initial;
    invalid.conversations.front().messages.push_back(peer.messages.front());
    invalid.conversations.front().title = "Must not apply";
    store.apply_sync(invalid);
    require(current().title.empty() && current().messages.size() == 10, "Oversize group partly applied");
    invalid = initial;
    invalid.conversations.front().messages[1].grouped_id.clear();
    store.apply_incremental_sync(invalid);
    require(current().messages[1].grouped_id == group, "Noncontiguous group accepted");
    invalid = initial;
    invalid.conversations.front().messages[1].mime_type = "video/mp4";
    store.apply_sync(invalid);
    require(current().messages[1].mime_type == "image/png", "Nonphoto group accepted");
    auto broken = cache;
    const auto position = broken.find(group);
    require(position != std::string::npos, "Group absent from serialized data");
    broken.replace(position, group.size(), "media_group_bad");
    std::stringstream malformed(broken);
    require(!loaded.load_from_stream(malformed)
        && loaded.conversation_view().front().messages.front().grouped_id == group,
        "Malformed cache was partially published");
    backend::SyncResult delta;
    delta.ok = true;
    delta.full_snapshot = false;
    peer.full_snapshot = false;
    peer.version = 2;
    peer.messages = {peer.messages.front()};
    peer.messages.front().text = "Edited caption";
    delta.conversations = {peer};
    store.apply_incremental_sync(delta);
    require(current().messages.front().text == "Edited caption"
        && current().messages.front().grouped_id == group, "Partial delta lost group");
    const std::string push = R"({"payload":{"conversation_id":"opaque-peer","message_id":"new",
        "sender_user_id":"sender","text":"","attachment_id":"new-photo","mime_type":"image/png",
        "grouped_id":"media_group_fedcba9876543210fedcba9876543210"}})";
    store.apply_push("message_deliver", push);
    require(current().messages.size() == 11 && !current().messages.back().grouped_id.empty(), "Push lost group");
    auto bad_push = push;
    bad_push.replace(bad_push.find("media_group_"), group.size(), "invalid");
    store.apply_push("message_deliver", bad_push);
    require(current().messages.size() == 11 && !current().messages.back().grouped_id.empty(),
        "Malformed push altered the store");
}
} // namespace

int main() {
    try {
        verify();
        std::cout << "[ok] group snapshot/delta/push/cache and atomic malformed rejection\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
