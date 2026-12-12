#include "backend/chat_backend.h"
#include "chat/chat_store.h"
#include "calls/call_transition.h"
#include "transport/control_plane_client.h"
#include "transfers/attachment_download.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace media = telegram_like::client::media;
constexpr auto peer = "conv_alice_bob";
constexpr auto edited_text = "edited while C++ disconnected";

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message); // Remains active in Release.
}

std::string original_text() {
    constexpr auto value = u8"core \u4e2d\u6587 \U0001f642 \"quoted\" \\path\nsecond line";
    return {reinterpret_cast<const char*>(value)};
}

const chat::Conversation& conversation(const chat::ChatStore& store) {
    const auto& list = store.conversation_view();
    const auto found = std::find_if(list.begin(), list.end(), [](const auto& c) { return c.conversation_id == peer; });
    require(found != list.end(), "Shared Store lost conversation");
    return *found;
}

std::size_t count(const chat::ChatStore& store, const std::string& id) {
    const auto& messages = conversation(store).messages;
    return std::count_if(messages.begin(), messages.end(), [&](const auto& m) { return m.message_id == id; });
}

const chat::Message& message(const chat::ChatStore& store, const std::string& id) {
    require(count(store, id) == 1, "Canonical message missing or duplicated");
    const auto& messages = conversation(store).messages;
    return *std::find_if(messages.begin(), messages.end(), [&](const auto& m) { return m.message_id == id; });
}

struct Client {
    // The callback queue outlives backend disconnect/join, including exceptions.
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::pair<std::string, std::string>> events;
    std::shared_ptr<backend::ChatBackend> api = backend::make_backend();
    Client() {
        require(bool(api), "Project provider unavailable");
        api->set_timeout_ms(5000);
        api->set_push_handler([this](const std::string& type, const std::string& json) {
            { std::lock_guard lock(mutex); events.emplace_back(type, json); }
            ready.notify_one();
        });
    }
    ~Client() { api->disconnect(); }
    void await_message(chat::ChatStore& store, const std::string& id) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (count(store, id) == 0) {
            std::unique_lock lock(mutex);
            require(ready.wait_until(lock, deadline, [&] { return !events.empty(); }), "Actual C++ push timed out");
            auto event = std::move(events.front()); events.pop_front(); lock.unlock();
            store.apply_push(event.first, event.second); // Only this thread mutates Store.
        }
    }
};

void initialize(Client& client, chat::ChatStore& store, unsigned short port, const std::string& user) {
    require(client.api->connect("127.0.0.1", port), "Initial connection failed");
    require(client.api->login(user, user + "_pw", "core-chain-" + user).ok, "Real login failed");
    store.set_account_scope("core-chain/" + user);
    store.set_current_user("u_" + user);
    store.set_selected_read_active(false);
    const auto sync = client.api->conversation_sync();
    require(sync.ok && sync.full_snapshot, "Initial real snapshot failed");
    for (const auto& room : sync.conversations) {
        require(room.unread_count && *room.unread_count >= 0,
                "Real service sync omitted its authoritative unread total");
    }
    store.apply_sync(sync);
    store.set_selected_conversation(peer);
}

void catch_up(Client& client, chat::ChatStore& store) {
    const auto delta = client.api->conversation_sync_since(store.sync_cursors());
    require(delta.ok && !delta.full_snapshot, "Cursor catchup did not return incremental response");
    store.apply_incremental_sync(delta);
}

std::string avatar_fixture_image() {
    constexpr unsigned char pixels[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
        0x0c, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x10, 0x55, 0x58, 0x0b,
        0x00, 0x01, 0x30, 0x00, 0xe3, 0xef, 0x08, 0x14, 0x12, 0x00, 0x00, 0x00,
        0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
    };
    return {reinterpret_cast<const char*>(pixels), sizeof(pixels)};
}

void verify_profile_photos(Client& alice, Client& bob) {
    const auto image = avatar_fixture_image();
    const auto first = alice.api->upload_avatar({}, image);
    const auto second = alice.api->upload_avatar({}, image);
    require(first.ok && second.ok && first.attachment_id != second.attachment_id, "Avatar upload failed");
    const auto photos = alice.api->profile_photos();
    require(photos.ok && photos.user_id == "u_alice"
                && photos.photo_ids == std::vector<std::string>{second.attachment_id, first.attachment_id},
            "C++ provider lost the actual ordered photo history");
    require(alice.api->fetch_attachment(first.attachment_id).content == image,
            "C++ provider cannot read its previous photo");
    require(!bob.api->fetch_attachment(first.attachment_id).ok, "Previous photo leaked to another account");
    require(alice.api->update_profile_avatar(first.attachment_id).ok, "Restoring a previous photo failed");
    require(alice.api->delete_profile_photo(first.attachment_id, photos.revision).error_code == "profile_photos_conflict",
            "C++ provider lost the photo revision conflict");
    const auto restored = alice.api->profile_photos();
    const auto deleted = alice.api->delete_profile_photo(first.attachment_id, restored.revision);
    require(deleted.ok && deleted.current_photo_id == second.attachment_id
                && deleted.photo_ids == std::vector<std::string>{second.attachment_id},
            "Deleting the current photo did not restore the next one");
    require(alice.api->update_profile_avatar({}).ok && alice.api->profile_photos().photo_ids.empty(),
            "Clearing the profile left stale history");
}

std::pair<std::string, std::string> verify_sticker_library(Client& alice, Client& bob, unsigned short port) {
    namespace media = telegram_like::client::media;
    Client observer;
    require(observer.api->connect("127.0.0.1", port)
                && observer.api->login("alice", "alice_pw", "core-sticker-observer").ok,
            "The second sticker device could not authenticate");
    const auto sequence = observer.api->sticker_catalog_change_sequence();
    const media::StickerRequest request{"u_alice", "Core sticker library", {}, {}, 1};
    const auto page = alice.api->sticker_catalog_query(request);
    require(page.state == media::StickerCatalogState::Ready && page.request == request,
            "The pure C++ provider could not load the real sticker directory");
    const auto pack = std::find_if(page.groups.begin(), page.groups.end(), [](const auto& group) {
        return group.kind == media::StickerGroupKind::Pack;
    });
    require(pack != page.groups.end() && pack->items.size() == 1, "The published core sticker pack was missing");
    const auto item = pack->items.front();
    require(media::valid_sticker_item(item) && item.document.sticker->set_id == pack->id,
            "The sticker directory did not retain the published set identity");
    require(alice.api->sticker_catalog_query({"u_bob", {}, {}, {}, 1}).state
                == media::StickerCatalogState::Unavailable,
            "The sticker directory accepted a different actor");
    const auto canonical = alice.api->sticker_catalog_item("u_alice", page.scope, page.revision, item.id);
    require(canonical && *canonical == item, "The real sticker item metadata changed during lookup");
    require(alice.api->sticker_catalog_action({"u_alice", page.scope, item.id, page.revision,
                media::StickerActionKind::SetFavorite, true}).status == media::StickerActionStatus::Applied,
            "The pure C++ provider could not favorite a real sticker");
    {
        std::unique_lock lock(observer.mutex);
        require(observer.ready.wait_for(lock, std::chrono::seconds(5), [&] {
            return observer.api->sticker_catalog_change_sequence() > sequence;
        }), "The second device did not receive the sticker library change");
    }
    require(alice.api->sticker_catalog_action({"u_alice", page.scope, item.id, page.revision,
                media::StickerActionKind::SetFavorite, false}).status == media::StickerActionStatus::Stale,
            "The sticker provider accepted a stale mutation");
    const auto favorites = observer.api->sticker_catalog_query({"u_alice", {}, {}, {}, 2});
    require(favorites.state == media::StickerCatalogState::Ready && !favorites.groups.empty()
                && favorites.groups.front().kind == media::StickerGroupKind::Favorites
                && favorites.groups.front().items.size() == 1 && favorites.groups.front().items.front().favorite,
            "The second device did not read the saved sticker favorite");
    require(alice.api->sticker_catalog_action({"u_alice", favorites.scope, item.id, favorites.revision,
                media::StickerActionKind::RecordRecent, true}).status == media::StickerActionStatus::Applied,
            "The provider did not retain a recent sticker selection");
    const auto bob_page = bob.api->sticker_catalog_query({"u_bob", {}, {}, {}, 1});
    require(bob_page.state == media::StickerCatalogState::Ready
                && bob.api->sticker_catalog_action({"u_bob", bob_page.scope, pack->id, bob_page.revision,
                    media::StickerActionKind::SetInstalled, true}).status == media::StickerActionStatus::Applied,
            "The provider did not install the published sticker set");
    const auto contents = alice.api->fetch_attachment(item.attachment_id);
    require(contents.ok && contents.mime_type == "image/webp" && contents.content.starts_with("RIFF"),
            "The pure C++ provider did not download the published WebP bytes");
    return {item.id, contents.content};
}

constexpr auto template_private_key = "26600000000000000000000000000001";
constexpr auto template_cleared_key = "26600000000000000000000000000002";

struct PhotoTemplateSnapshot {
    backend::QuickReplyPhotoUploadResult uploaded;
    backend::QuickReplyUpdate update;
    backend::MessageResult delivered;
};

void verify_template_ranges(Client& alice, Client& bob, const std::string& private_id,
                            const std::string& bytes, const std::string& filename,
                            const std::string& mime_type) {
    std::string downloaded;
    const auto ranged = telegram_like::client::transfers::download_attachment(*alice.api, private_id,
        [&](std::string_view chunk) {
            downloaded += chunk;
            return true;
        }, {}, {}, 17);
    const auto metadata = alice.api->fetch_attachment_chunk(private_id, 0, 17);
    require(ranged.ok && downloaded == bytes && ranged.filename == filename
        && ranged.mime_type == mime_type && ranged.received_bytes == static_cast<long long>(bytes.size())
        && metadata.ok && metadata.conversation_id.empty() && metadata.uploader_user_id == alice.api->user_id()
        && !bob.api->fetch_attachment_chunk(private_id, 0, 17).ok,
        "Existing bounded downloader lost private template bytes, metadata or owner isolation");
}

PhotoTemplateSnapshot prepare_photo_template(Client& alice, Client& bob, unsigned short port) {
    const auto bytes = avatar_fixture_image();
    std::string body = bytes;
    std::string filename = "core-photo.png";
    std::string key = "photo.core.complete";
    backend::QuickReplyUpdate update;
    update.operation = backend::QuickReplyOperation::Create;
    update.revision = 1;
    update.name = "core_photo_reply";
    update.text = "Core photo caption";
    update.formatting.spans.push_back({0, 4, "**"});
    const auto frozen_update = update;
    {
        Client retired;
        require(retired.api->connect("127.0.0.1", port)
            && retired.api->login("alice", "alice_pw", "core-photo-retirement").ok,
            "The photo account-retirement client could not authenticate");
        const auto stopped = retired.api->upload_quick_reply_photo(
            "local:26900000-0000-4000-8000-000000000007", update, filename, body, "photo.retired",
            [&](std::size_t received, std::size_t) {
                if (received == 0) {
                    retired.api->disconnect();
                    require(retired.api->connect("127.0.0.1", port)
                        && retired.api->login("bob", "bob_pw", "core-photo-switched").ok,
                        "The photo callback could not switch its actual account");
                }
            });
        require(!stopped.ok && stopped.error_code == "invalid_session",
            "The typed photo upload continued after its account changed");
        require(alice.api->quick_reply("local:26900000-0000-4000-8000-000000000007").error_code
            == "quick_reply_not_found", "A retired upload created a template");
    }
    std::size_t progress_calls = 0;
    const auto uploaded = alice.api->upload_quick_reply_photo(
        "local:26900000-0000-4000-8000-000000000001", update, filename, body, key,
        [&](std::size_t received, std::size_t total) {
            require(total == bytes.size() && received <= total, "Photo upload progress changed its frozen size");
            ++progress_calls;
            body.clear();
            filename = "changed.png";
            key = "changed.key";
            update.text = "changed caption";
        }, 16);
    require(uploaded.ok && !uploaded.replayed && uploaded.messages.size() == 1 && progress_calls > 2,
        "The typed Core photo upload failed or skipped its actual chunks");
    const auto& item = uploaded.messages.front();
    require(item.photo && media::valid_photo_item(*item.photo) && item.text == frozen_update.text
        && item.photo->filename == "core-photo.png" && item.photo->size_bytes == bytes.size()
        && uploaded.upload_request_id == "photo.core.complete" && uploaded.uploaded_photo_id == item.photo->id,
        "The typed photo upload failed to retain its original intent");
    const auto fetched = alice.api->fetch_attachment(item.photo->attachment_id);
    require(fetched.ok && fetched.content == bytes && !bob.api->fetch_attachment(item.photo->attachment_id).ok,
        "The private Core photo lost its bytes or account boundary");
    const auto replayed = alice.api->upload_quick_reply_photo(uploaded.id, frozen_update,
        "core-photo.png", bytes, "photo.core.complete", {}, 16);
    require(replayed.ok && replayed.replayed && replayed.revision == uploaded.revision
        && replayed.messages.size() == 1 && replayed.messages.front().photo == item.photo,
        "The typed Core photo retry duplicated the committed template");
    const auto mismatched = alice.api->upload_quick_reply_photo(uploaded.id, frozen_update,
        "other.png", bytes, "photo.core.complete");
    require(!mismatched.ok && mismatched.error_code == "quick_reply_conflict",
        "The photo operation key accepted different upload metadata");
    const auto sent = alice.api->send_quick_reply(peer, uploaded.id, uploaded.revision,
        "26900000000000000000000000000001");
    require(sent.ok && sent.messages.size() == 1 && sent.messages.front().text == item.text
        && sent.messages.front().attachment_id != item.photo->attachment_id
        && !sent.messages.front().document_media,
        "The photo template did not create an independent ordinary photo message");
    const auto received = bob.api->fetch_attachment(sent.messages.front().attachment_id);
    require(received.ok && received.content == bytes && received.mime_type == "image/png",
        "The recipient did not receive the actual Core photo bytes");
    verify_template_ranges(alice, bob, item.photo->attachment_id, bytes, "core-photo.png", "image/png");
    return {uploaded, frozen_update, sent.messages.front()};
}

void verify_photo_template_restart(Client& alice, Client& bob, const PhotoTemplateSnapshot& expected) {
    const auto& uploaded = expected.uploaded;
    const auto restored = alice.api->quick_reply(uploaded.id);
    require(restored.ok && restored.revision == uploaded.revision && restored.messages.size() == 1
        && restored.messages.front().photo == uploaded.messages.front().photo,
        "Actual process restart changed the typed photo template");
    const auto bytes = avatar_fixture_image();
    const auto retry = alice.api->upload_quick_reply_photo(uploaded.id, expected.update,
        "core-photo.png", bytes, "photo.core.complete");
    require(retry.ok && retry.replayed && retry.revision == uploaded.revision,
        "Actual process restart lost the durable photo upload receipt");
    const auto private_id = uploaded.messages.front().photo->attachment_id;
    require(alice.api->fetch_attachment(private_id).content == bytes
        && !bob.api->fetch_attachment(private_id).ok
        && bob.api->fetch_attachment(expected.delivered.attachment_id).content == bytes,
        "Actual process restart lost photo bytes or ownership");
    verify_template_ranges(alice, bob, private_id, bytes, "core-photo.png", "image/png");
    backend::QuickReplyUpdate replace;
    replace.operation = backend::QuickReplyOperation::Edit;
    replace.revision = restored.revision;
    replace.message_id = restored.messages.front().id;
    replace.text = "Photo replaced after restart";
    const auto replaced = alice.api->quick_reply(uploaded.id, replace);
    require(replaced.ok && !replaced.messages.front().photo && !alice.api->fetch_attachment(private_id).ok,
        "Replacing the last photo reference retained its private bytes");
    require(!alice.api->fetch_attachment_chunk(private_id, static_cast<long long>(bytes.size()), 17).ok,
        "The private EOF range remained authorized after its last reference was removed");
    const auto replaced_retry = alice.api->upload_quick_reply_photo(uploaded.id, expected.update,
        "core-photo.png", bytes, "photo.core.complete");
    require(replaced_retry.ok && replaced_retry.replayed && replaced_retry.revision == replaced.revision
        && replaced_retry.messages.size() == 1 && !replaced_retry.messages.front().photo
        && replaced_retry.messages.front().text == replace.text,
        "The typed retry restored a removed photo instead of returning current template state");
    backend::QuickReplyUpdate remove;
    remove.operation = backend::QuickReplyOperation::Delete;
    remove.revision = replaced.revision;
    require(alice.api->quick_reply(uploaded.id, remove).ok, "Core photo template deletion failed");
    const auto deleted_retry = alice.api->upload_quick_reply_photo(uploaded.id, expected.update,
        "core-photo.png", bytes, "photo.core.complete");
    require(!deleted_retry.ok && deleted_retry.error_code == "quick_reply_not_found"
        && !alice.api->fetch_attachment(private_id).ok
        && bob.api->fetch_attachment(expected.delivered.attachment_id).content == bytes,
        "A delayed upload recreated a deleted template or destroyed its recipient copy");
    std::cout << "photo template restart verified" << std::endl;
    std::cout << "private template range restart verified" << std::endl;
}

struct FileTemplateSnapshot {
    backend::QuickReplyMediaUploadResult uploaded;
    backend::QuickReplyUpdate update;
    backend::MessageResult delivered;
};

FileTemplateSnapshot prepare_file_template(Client& alice, Client& bob) {
    const auto original = avatar_fixture_image();
    auto bytes = original;
    std::string filename = "core-file.png", mime_type = "image/png";
    backend::QuickReplyUpdate update;
    update.operation = backend::QuickReplyOperation::Create;
    update.revision = 1;
    update.name = "core_file_reply";
    update.text = "Core original file caption";
    update.formatting.spans.push_back({0, 4, "**"});
    const auto frozen = update;
    bool mutated = false;
    const auto uploaded = alice.api->upload_quick_reply_file(
        "local:27100000-0000-4000-8000-000000000010", update, filename, mime_type, bytes,
        "file.core.complete", [&](std::size_t received, std::size_t total) {
            require(total == original.size() && received <= total, "File progress lost its original byte count");
            if (!mutated) {
                mutated = true;
                filename = "changed.txt";
                mime_type = "text/plain";
                bytes = "Changed caller body";
                update.text = "Changed caller caption";
                update.revision = 999;
            }
        }, 32);
    require(mutated && uploaded.ok && uploaded.messages.size() == 1 && uploaded.messages.front().file
        && uploaded.messages.front().file->filename == "core-file.png"
        && uploaded.messages.front().file->mime_type == "image/png"
        && uploaded.messages.front().text == frozen.text
        && uploaded.messages.front().formatting.spans.size() == 1
        && uploaded.messages.front().formatting.spans.front().offset == 0
        && uploaded.messages.front().formatting.spans.front().length == 4
        && uploaded.messages.front().formatting.spans.front().tags == "**"
        && uploaded.uploaded_media_id == uploaded.messages.front().file->id,
        "Typed file upload did not freeze original body, filename, MIME and caption");
    verify_template_ranges(alice, bob, uploaded.uploaded_media_id, original, "core-file.png", "image/png");
    const auto sent = alice.api->send_quick_reply(peer, uploaded.id, uploaded.revision,
        "27100000000000000000000000000010");
    require(sent.ok && sent.messages.size() == 1 && media::is_sent_as_file(sent.messages.front().document_media)
        && sent.messages.front().attachment_id != uploaded.uploaded_media_id
        && bob.api->fetch_attachment(sent.messages.front().attachment_id).content == original,
        "The private PNG file template was converted inline or shared its owner asset");
    return {uploaded, frozen, sent.messages.front()};
}

void verify_file_template_restart(Client& alice, Client& bob, const FileTemplateSnapshot& expected) {
    const auto& uploaded = expected.uploaded;
    const auto bytes = avatar_fixture_image();
    const auto restored = alice.api->quick_reply(uploaded.id);
    require(restored.ok && restored.revision == uploaded.revision && restored.messages.size() == 1
        && restored.messages.front().file == uploaded.messages.front().file,
        "Actual process restart changed the private file descriptor");
    verify_template_ranges(alice, bob, uploaded.uploaded_media_id, bytes, "core-file.png", "image/png");
    require(bob.api->fetch_attachment(expected.delivered.attachment_id).content == bytes,
        "The independent recipient file bytes did not survive restart");
    const auto retry = alice.api->upload_quick_reply_file(uploaded.id, expected.update,
        "core-file.png", "image/png", bytes, "file.core.complete");
    require(retry.ok && retry.replayed && retry.revision == uploaded.revision,
        "The actual service restart lost the file operation receipt");
    backend::QuickReplyUpdate edit;
    edit.operation = backend::QuickReplyOperation::Edit;
    edit.revision = restored.revision;
    edit.message_id = restored.messages.front().id;
    edit.file_id = uploaded.uploaded_media_id;
    edit.text = "File caption after restart";
    const auto edited = alice.api->quick_reply(uploaded.id, edit);
    require(edited.ok && edited.messages.front().file == uploaded.messages.front().file,
        "Editing the file caption replaced its owned bytes");
    const auto edited_retry = alice.api->upload_quick_reply_file(uploaded.id, expected.update,
        "core-file.png", "image/png", bytes, "file.core.complete");
    require(edited_retry.ok && edited_retry.replayed && edited_retry.revision == edited.revision
        && edited_retry.messages.front().text == edit.text,
        "A delayed file retry restored stale template contents");
    backend::QuickReplyUpdate remove;
    remove.operation = backend::QuickReplyOperation::Delete;
    remove.revision = edited.revision;
    require(alice.api->quick_reply(uploaded.id, remove).ok, "Core file shortcut deletion failed");
    const auto deleted_retry = alice.api->upload_quick_reply_file(uploaded.id, expected.update,
        "core-file.png", "image/png", bytes, "file.core.complete");
    require(!deleted_retry.ok && deleted_retry.error_code == "quick_reply_not_found"
        && !alice.api->fetch_attachment_chunk(uploaded.uploaded_media_id, bytes.size(), 17).ok
        && bob.api->fetch_attachment(expected.delivered.attachment_id).content == bytes,
        "The deleted file template was resurrected or its recipient copy was lost");
    std::cout << "file template restart verified" << std::endl;
}

struct TemplateRestartSnapshot {
    backend::QuickReply reply;
    std::string saved_peer;
    std::vector<backend::MessageResult> delivered;
    std::string cleared_attachment;
    backend::BusinessAutomation automatic;
    std::vector<backend::SyncedMessage> automatic_messages;
    std::string gif_source_bytes;
    std::string cleared_gif_attachment;
};

void verify_template_gif_copy(Client& recipient, const auto& copy,
                             const backend::QuickReplyMessage& source, const std::string& bytes) {
    require(source.gif && copy.sender_user_id == "u_alice" && copy.text == source.text
        && copy.document_media == source.gif->document && copy.attachment_id != source.gif->attachment_id
        && copy.formatting.blocks.empty() && copy.formatting.spans.size() == 1
        && copy.formatting.spans[0].offset == 0 && copy.formatting.spans[0].length == 4
        && copy.formatting.spans[0].tags == "__",
        "The typed GIF copy changed its caption, formatting, document or ownership");
    const auto fetched = recipient.api->fetch_attachment(copy.attachment_id);
    require(fetched.ok && fetched.content == bytes && fetched.mime_type == source.gif->mime_type,
        "The typed GIF recipient copy lost its actual bytes");
}

TemplateRestartSnapshot prepare_template_restart(Client& alice, Client& bob,
        const std::string& source_id, const std::string& gif_source_id) {
    const auto own = alice.api->open_direct_conversation("u_alice");
    require(own.ok, "The Core template Saved target could not be opened");
    const auto saved_peer = own.conversation.conversation_id;
    const auto before = alice.api->conversation_history_page(saved_peer);
    require(before.ok && before.conversations.size() == 1
        && before.conversations.front().messages.empty(), "The template restart fixture needs empty Saved history");
    constexpr auto id = "local:26600000-0000-4000-8000-000000000001";
    backend::QuickReplyUpdate update;
    update.operation = backend::QuickReplyOperation::Create;
    update.revision = 1;
    update.name = "core_process_reply";
    update.text = "Core persisted reply";
    update.formatting.spans.push_back({0, 4, "**"});
    auto reply = alice.api->quick_reply(id, update);
    require(reply.ok && reply.premium && reply.messages.size() == 1,
        "The Core could not create its rich template through the real service");
    update = {};
    update.operation = backend::QuickReplyOperation::Append;
    update.revision = reply.revision;
    update.sticker_id = source_id;
    reply = alice.api->quick_reply(id, update);
    require(reply.ok && reply.messages.size() == 2 && reply.messages[1].sticker
        && reply.messages[1].sticker->id == source_id,
        "The Core did not save the canonical sticker template");
    const auto gif_source = alice.api->fetch_attachment(gif_source_id);
    require(gif_source.ok, "The existing Core GIF source is unavailable");
    update = {};
    update.operation = backend::QuickReplyOperation::Append;
    update.revision = reply.revision;
    update.gif_id = gif_source_id;
    update.text = "Core GIF caption";
    update.formatting.spans.push_back({0, 4, "__"});
    reply = alice.api->quick_reply(id, update);
    require(reply.ok && reply.messages.size() == 3 && reply.messages[2].gif
        && reply.messages[2].gif->id == reply.messages[2].gif->attachment_id
        && reply.messages[2].gif->id != gif_source_id && !reply.messages[2].gif->saved,
        "The typed GIF template did not create its own canonical asset");
    const auto owned_gif = alice.api->fetch_attachment(reply.messages[2].gif->attachment_id);
    require(owned_gif.ok && owned_gif.content == gif_source.content
        && !bob.api->fetch_attachment(owned_gif.attachment_id).ok,
        "The typed GIF template asset changed bytes or leaked to a different owner");
    const auto unsent = alice.api->conversation_history_page(saved_peer);
    require(unsent.ok && unsent.conversations.size() == 1
        && unsent.conversations.front().messages.empty(), "Template save created a hidden Saved message");
    const auto delivered = alice.api->send_quick_reply(peer, id, reply.revision, template_private_key);
    const auto cleared = alice.api->send_quick_reply(saved_peer, id, reply.revision, template_cleared_key);
    require(delivered.ok && !delivered.replayed && delivered.messages.size() == 3
        && cleared.ok && !cleared.replayed && cleared.messages.size() == 3,
        "The Core template did not send its two independent batches");
    require(delivered.messages[0].text == reply.messages[0].text && delivered.messages[1].text.empty()
        && !delivered.messages[1].attachment_id.empty()
        && delivered.messages[1].attachment_id != source_id
        && cleared.messages[1].attachment_id != source_id
        && cleared.messages[1].attachment_id != delivered.messages[1].attachment_id,
        "The mixed template changed order or shared an attachment identity");
    verify_template_gif_copy(bob, delivered.messages[2], reply.messages[2], gif_source.content);
    verify_template_gif_copy(alice, cleared.messages[2], reply.messages[2], gif_source.content);
    require(delivered.messages[2].attachment_id != cleared.messages[2].attachment_id,
        "The two typed GIF batches shared an ordinary recipient attachment");
    require(alice.api->clear_saved_messages(saved_peer, false).ok,
        "The pre-restart Saved template batch could not be cleared");
    const auto empty = alice.api->conversation_history_page(saved_peer);
    require(empty.ok && empty.conversations.size() == 1 && empty.conversations.front().messages.empty(),
        "The pre-restart clear left rows that could mask a missing durable receipt");
    const auto initial = alice.api->business_automation("away");
    require(initial.ok && !initial.rule.enabled, "The Core automatic restart rule was not initially disabled");
    auto rule = initial.rule;
    rule.enabled = true;
    rule.template_id = reply.id;
    const auto automatic = alice.api->business_automation("away", rule);
    require(automatic.ok && automatic.rule.enabled && automatic.template_available,
        "The Core could not enable its mixed automatic template");
    const auto incoming = bob.api->send_message(peer, "Core customer before service replacement");
    const auto automatic_history = bob.api->conversation_history_page(peer, {}, 100);
    require(incoming.ok && automatic_history.ok && automatic_history.conversations.size() == 1,
        "The Core customer could not trigger the mixed automatic template");
    const auto& rows = automatic_history.conversations.front().messages;
    const auto customer = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
        return row.message_id == incoming.message_id;
    });
    require(customer != rows.end() && std::distance(customer, rows.end()) == 4,
        "The Core automatic reply was missing, duplicated or recursive");
    const auto text = std::next(customer);
    const auto sticker = std::next(text);
    const auto gif = std::next(sticker);
    require(text->sender_user_id == "u_alice" && text->text == reply.messages[0].text
        && text->formatting.spans.size() == 1 && text->formatting.spans[0].tags == "**"
        && sticker->sender_user_id == "u_alice" && sticker->text.empty()
        && sticker->document_media == reply.messages[1].sticker->document
        && sticker->attachment_id != source_id && sticker->attachment_id != delivered.messages[1].attachment_id,
        "The Core automatic template changed formatting, order or copy identity");
    verify_template_gif_copy(bob, *gif, reply.messages[2], gif_source.content);
    return {std::move(reply), saved_peer, delivered.messages, cleared.messages[1].attachment_id,
        automatic, {*text, *sticker, *gif}, gif_source.content, cleared.messages[2].attachment_id};
}

void verify_template_restart(Client& alice, Client& bob, const TemplateRestartSnapshot& expected,
                             const std::string& source_bytes) {
    const auto restored = alice.api->quick_reply(expected.reply.id);
    require(restored.ok && restored.premium && restored.id == expected.reply.id
        && restored.name == expected.reply.name && restored.revision == expected.reply.revision
        && restored.messages.size() == 3,
        "Actual service process restart lost template identity, entitlement or revision");
    const auto& text = restored.messages[0];
    require(text.id == expected.reply.messages[0].id && text.text == expected.reply.messages[0].text
        && !text.sticker && text.formatting.blocks.empty() && text.formatting.spans.size() == 1
        && text.formatting.spans[0].offset == 0 && text.formatting.spans[0].length == 4
        && text.formatting.spans[0].tags == "**", "Actual process restart changed template rich text");
    const auto& sticker = restored.messages[1];
    require(sticker.id == expected.reply.messages[1].id && sticker.text.empty()
        && sticker.formatting.empty() && sticker.sticker == expected.reply.messages[1].sticker,
        "Actual process restart changed the canonical template sticker");
    const auto& gif = restored.messages[2];
    require(gif.id == expected.reply.messages[2].id && gif.gif == expected.reply.messages[2].gif
        && gif.text == expected.reply.messages[2].text && gif.formatting.blocks.empty()
        && gif.formatting.spans.size() == 1 && gif.formatting.spans[0].offset == 0
        && gif.formatting.spans[0].length == 4 && gif.formatting.spans[0].tags == "__",
        "Actual process restart changed the canonical GIF template or rich caption");
    const auto owned_gif = alice.api->fetch_attachment(gif.gif->attachment_id);
    require(owned_gif.ok && owned_gif.content == expected.gif_source_bytes
        && !bob.api->fetch_attachment(gif.gif->attachment_id).ok,
        "Actual process restart lost the private GIF asset or its owner boundary");
    const auto original = alice.api->fetch_attachment(sticker.sticker->attachment_id);
    require(original.ok && original.content == source_bytes,
        "Actual process restart changed template source bytes");
    require(bob.api->quick_reply(restored.id).error_code == "quick_reply_not_found",
        "A different account could read the restarted template");
    const auto received = bob.api->conversation_history_page(peer);
    require(received.ok && received.conversations.size() == 1,
        "The recipient could not read the restarted mixed batch");
    const auto& rows = received.conversations.front().messages;
    const auto first = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
        return row.message_id == expected.delivered[0].message_id;
    });
    require(first != rows.end() && std::next(first) != rows.end()
        && first->text == text.text && first->formatting.spans.size() == 1
        && first->formatting.spans[0].tags == "**"
        && std::next(first)->message_id == expected.delivered[1].message_id
        && std::next(first)->document_media == sticker.sticker->document
        && std::next(first)->attachment_id == expected.delivered[1].attachment_id,
        "Actual process restart changed ordered recipient IDs, formatting or media");
    const auto cloned = bob.api->fetch_attachment(expected.delivered[1].attachment_id);
    require(cloned.ok && cloned.content == source_bytes && cloned.mime_type == sticker.sticker->mime_type,
        "Actual process restart lost independently owned recipient bytes");
    require(std::distance(first, rows.end()) >= 3
        && std::next(first, 2)->message_id == expected.delivered[2].message_id
        && std::next(first, 2)->attachment_id == expected.delivered[2].attachment_id,
        "Actual process restart changed the ordered manual GIF recipient identity");
    verify_template_gif_copy(bob, *std::next(first, 2), gif, expected.gif_source_bytes);
    const auto retained_replay = alice.api->send_quick_reply(peer, restored.id, restored.revision, template_private_key);
    const auto cleared_replay = alice.api->send_quick_reply(
        expected.saved_peer, restored.id, restored.revision, template_cleared_key);
    require(retained_replay.ok && retained_replay.replayed && retained_replay.messages.empty()
        && cleared_replay.ok && cleared_replay.replayed && cleared_replay.messages.empty(),
        "Actual process restart resent an already committed template batch");
    require(alice.api->send_quick_reply(peer, restored.id, restored.revision, template_cleared_key).error_code
        == "quick_reply_conflict", "The restarted receipt accepted a different destination");
    const auto saved = alice.api->conversation_history_page(expected.saved_peer);
    require(saved.ok && saved.conversations.size() == 1 && saved.conversations.front().messages.empty()
        && !alice.api->fetch_attachment(expected.cleared_attachment).ok
        && !alice.api->fetch_attachment(expected.cleared_gif_attachment).ok,
        "Actual process restart recreated cleared template rows or attachment bytes");
    const auto replayed_history = bob.api->conversation_history_page(peer);
    require(replayed_history.ok && replayed_history.conversations.size() == 1
        && replayed_history.conversations.front().messages.size() == rows.size(),
        "A template retry changed recipient message count");
    for (std::size_t index = 0; index < rows.size(); ++index) {
        require(replayed_history.conversations.front().messages[index].message_id == rows[index].message_id,
            "A template retry changed recipient message order");
    }
    std::cout << "template restart verified" << std::endl;
    const auto automatic = alice.api->business_automation("away");
    require(automatic.ok && automatic.rule.enabled && automatic.template_available
        && automatic.rule.template_id == restored.id
        && automatic.rule.revision == expected.automatic.rule.revision,
        "Actual process restart lost the automatic rule or template binding");
    const auto automatic_text = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
        return row.message_id == expected.automatic_messages[0].message_id;
    });
    require(automatic_text != rows.end() && std::next(automatic_text) != rows.end()
        && automatic_text->text == text.text && automatic_text->formatting.spans.size() == 1
        && automatic_text->formatting.spans[0].tags == "**"
        && std::next(automatic_text)->message_id == expected.automatic_messages[1].message_id
        && std::next(automatic_text)->attachment_id == expected.automatic_messages[1].attachment_id
        && std::next(automatic_text)->document_media == sticker.sticker->document,
        "Actual process restart changed the ordered automatic reply");
    const auto automatic_bytes = bob.api->fetch_attachment(expected.automatic_messages[1].attachment_id);
    require(automatic_bytes.ok && automatic_bytes.content == source_bytes,
        "Actual process restart lost the automatic recipient copy");
    require(std::distance(automatic_text, rows.end()) >= 3
        && std::next(automatic_text, 2)->message_id == expected.automatic_messages[2].message_id
        && std::next(automatic_text, 2)->attachment_id == expected.automatic_messages[2].attachment_id,
        "Actual process restart changed the automatic GIF copy identity");
    verify_template_gif_copy(bob, *std::next(automatic_text, 2), gif, expected.gif_source_bytes);
    const auto follow_up = bob.api->send_message(peer, "Core customer after service replacement");
    const auto cooled = bob.api->conversation_history_page(peer);
    require(follow_up.ok && cooled.ok && cooled.conversations.size() == 1
        && cooled.conversations.front().messages.size() == rows.size() + 1
        && cooled.conversations.front().messages.back().message_id == follow_up.message_id,
        "Actual process restart lost the automatic reply cooldown");
    auto disabled = automatic.rule;
    disabled.enabled = false;
    require(alice.api->business_automation("away", disabled).ok,
        "The automatic restart rule could not be disabled");
    std::cout << "automatic sticker restart verified" << std::endl;
    std::cout << "GIF template restart verified" << std::endl;
}

std::string verify_gif_library(Client& alice, Client& bob, unsigned short port) {
    namespace media = telegram_like::client::media;
    Client observer;
    require(observer.api->connect("127.0.0.1", port)
                && observer.api->login("alice", "alice_pw", "core-gif-observer").ok,
            "The second GIF device could not authenticate");
    const auto observed_sequence = observer.api->gif_catalog_change_sequence();
    static constexpr unsigned char bytes[] = {0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0x21, 0xf9, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x01, 0x44, 0x00, 0x3b};
    const std::string contents(reinterpret_cast<const char*>(bytes), sizeof(bytes));
    const auto sent = bob.api->send_attachment(peer, "Core GIF library fixture", "core-gif.gif", "image/gif", contents);
    require(sent.ok, "The GIF library source upload failed");
    const media::GifRequest search{"u_alice", "core-gif", {}, 1};
    const auto page = alice.api->gif_catalog_query(search);
    require(page.state == media::GifState::Ready && page.request == search && page.items.size() == 1
                && !page.items.front().saved && page.items.front().attachment_id == sent.attachment_id,
            "The pure C++ provider did not query a real accessible GIF");
    require(alice.api->gif_catalog_query({"u_bob", {}, {}, 1}).state == media::GifState::Unavailable,
            "The GIF catalogue accepted a different actor");
    require(!alice.api->gif_catalog_set_saved("u_alice", "wrong-scope", page.revision, page.items.front(), true),
            "The GIF catalogue accepted a different scope");
    const auto current = alice.api->gif_catalog_item("u_alice", page.scope, page.revision, page.items.front().id);
    require(current && *current == page.items.front(), "The GIF item lookup changed its canonical metadata");
    require(alice.api->gif_catalog_set_saved("u_alice", page.scope, page.revision, *current, true),
            "The pure C++ provider could not save a real GIF");
    {
        std::unique_lock lock(observer.mutex);
        require(observer.ready.wait_for(lock, std::chrono::seconds(5), [&] {
            return observer.api->gif_catalog_change_sequence() > observed_sequence;
        }), "The second device did not observe a real GIF library change");
    }
    const auto observed = observer.api->gif_catalog_query({"u_alice", {}, {}, 1});
    require(observed.state == media::GifState::Ready && observed.items.size() == 1,
            "The second device could not read the changed GIF library");
    const auto saved = alice.api->gif_catalog_query({"u_alice", {}, {}, 2});
    require(saved.state == media::GifState::Ready && saved.items.size() == 1 && saved.items.front().saved
                && saved.items.front().attachment_id != sent.attachment_id,
            "The saved GIF did not become an account-owned copy");
    const auto copy = alice.api->fetch_attachment(saved.items.front().attachment_id);
    require(copy.ok && copy.content == contents && !bob.api->fetch_attachment(copy.attachment_id).ok,
            "The saved GIF bytes or account authorization were incorrect");
    require(bob.api->delete_message(peer, sent.message_id).ok,
            "The source author could not remove the GIF message");
    require(alice.api->fetch_attachment(copy.attachment_id).ok,
            "Deleting a source message removed the account's saved GIF copy");
    require(!alice.api->gif_catalog_set_saved("u_alice", page.scope, page.revision, *current, false),
            "The saved GIF accepted a stale catalogue revision");
    return copy.attachment_id;
}

std::string verify_personal_channel(Client& alice, Client& bob) {
    const auto initial = alice.api->personal_channel();
    require(initial.ok && !initial.channel && initial.choices.empty(), "Initial personal channel is not empty");
    const auto created = alice.api->create_channel("Core personal channel", "Profile fixture", "core_personal");
    require(created.ok, "Personal channel fixture could not be created");
    const auto id = created.conversation.conversation_id;
    const auto avatar = alice.api->upload_avatar(id, avatar_fixture_image());
    require(avatar.ok, "Personal channel avatar could not be uploaded");
    const auto available = alice.api->personal_channel();
    require(available.ok && available.choices.size() == 1 && available.choices.front().conversation_id == id,
            "C++ provider did not receive the eligible personal channel");
    require(available.choices.front().avatar_attachment_id == avatar.attachment_id
                && bob.api->fetch_attachment(avatar.attachment_id).content == avatar_fixture_image(),
            "C++ personal channel avatar was missing or inaccessible to a public viewer");
    require(bob.api->update_personal_channel(id, 0).error_code == "invalid_personal_channel",
            "Another account could assign a channel without management permission");
    const auto selected = alice.api->update_personal_channel(id, available.revision);
    require(selected.ok && selected.channel && selected.channel->conversation_id == id,
            "C++ personal channel selection failed");
    require(alice.api->update_personal_channel({}, available.revision).error_code == "personal_channel_conflict",
            "C++ personal channel selection lost the revision conflict");
    const auto post = alice.api->send_message(id, "Core profile channel post");
    const auto updated = alice.api->personal_channel();
    require(post.ok && updated.ok && updated.channel && updated.channel->latest_message_id == post.message_id
                && updated.channel->latest_message_text == "Core profile channel post",
            "C++ personal channel did not expose the latest published post");
    const auto published = bob.api->peer_profile_details(peer);
    require(published.ok && published.personal_channel && published.personal_channel->conversation_id == id,
            "C++ peer profile omitted the associated public channel");
    return id;
}

void recover(Client& client, chat::ChatStore& store, const std::filesystem::path& cache,
             unsigned short port, const std::string& original, const std::string& offline) {
    store.set_selected_read_active(false);
    require(store.load_from_file(cache.string()), "Real cache reload failed");
    require(message(store, original).text == original_text(), "Cached UTF8/escaping did not survive");
    const auto& cached = message(store, original).formatting.spans;
    require(cached.size() == 1 && cached.front().tags == "**", "Cache lost message formatting");
    require(count(store, offline) == 0, "Offline message appeared in pre-restart cache");
    const auto previous_version = conversation(store).sync_version;
    require(previous_version >= 0, "Cache contained invalid sync version");
    require(client.api->connect("127.0.0.1", port), "Reconnect failed");
    // No login: this existing backend retains its issued credential in memory.
    const auto delta = client.api->conversation_sync_since(store.sync_cursors());
    require(delta.ok && !delta.full_snapshot, "Persisted session/incremental recovery failed");
    for (const auto& c : delta.conversations) {
        if (c.conversation_id == peer) require(!c.full_snapshot, "Recovery silently replaced full conversation");
    }
    store.apply_incremental_sync(delta);
    const auto size = conversation(store).messages.size();
    store.apply_incremental_sync(delta);
    require(conversation(store).messages.size() == size, "Repeated delta duplicated messages");
    require(conversation(store).sync_version > previous_version, "Recovery did not advance sync version");
    const auto& edit = message(store, original);
    require(edit.edited && edit.text == edited_text, "Offline edit was not merged");
    require(edit.formatting.spans.size() == 1 && edit.formatting.spans.front().tags == "__", "Incremental edit lost formatting");
    const auto& reply = message(store, offline);
    require(reply.text == "offline silent reply" && reply.silent && reply.reply_to_message_id == original,
            "Persisted reply/silent metadata was not recovered");
    const auto& markers = conversation(store).read_markers;
    require(std::any_of(markers.begin(), markers.end(), [&](const auto& m) {
        return m.user_id == "u_bob" && m.last_read_message_id == offline;
    }), "Persisted read marker was not recovered");
    const auto quiet = client.api->conversation_sync_since(store.sync_cursors());
    if (!quiet.ok || quiet.full_snapshot || !quiet.conversations.empty()) {
        std::cerr << "nonquiet recovery actor=" << client.api->user_id() << '\n';
        for (const auto& entry : quiet.conversations) {
            std::cerr << "returned " << entry.conversation_id << " version=" << entry.version
                << " rows=" << entry.messages.size() << " full=" << entry.full_snapshot << '\n';
        }
        for (const auto& cursor : store.sync_cursors()) {
            std::cerr << "cursor " << cursor.conversation_id << " version=" << cursor.version << '\n';
        }
    }
    require(quiet.ok && !quiet.full_snapshot && quiet.conversations.empty(), "Caught-up cursor was not quiet");
}

unsigned short port_number(const std::string& text) {
    std::size_t end = 0;
    const auto n = std::stoul(text, &end);
    require(end == text.size() && n > 0 && n <= 65535, "Invalid fixture port");
    return static_cast<unsigned short>(n);
}

void verify_conference_media_contract(unsigned short port) {
    Client alice, bob, guest;
    std::string users[3];
    Client* clients[] = {&alice, &bob, &guest};
    const std::string names[] = {"alice", "bob", "conference_guest"};
    for (int index = 0; index < 3; ++index) {
        require(clients[index]->api->connect("127.0.0.1", port), "Conference connection failed");
        const auto login = clients[index]->api->login(
            names[index], names[index] + "_pw", "core-conference-" + names[index]);
        require(login.ok, "Conference login failed");
        users[index] = login.user_id;
    }
    const auto conference = alice.api->create_conference("Core media", {users[1]});
    require(conference.ok && conference.media_available, "Conference media capability missing");
    require(guest.api->preview_conference(conference.conference_id, "wrong").error_code == "call_participant_denied",
            "The core preview bypassed invitation access");
    const auto preview = guest.api->preview_conference(conference.conference_id, conference.link_token);
    require(preview.ok && preview.conference_id == conference.conference_id && preview.owner_user_id == users[0]
                && preview.title == "Core media" && !preview.owner_display_name.empty()
                && preview.participant_count == 1 && preview.media_available,
            "The portable core lost the invitation summary");
    require(alice.api->get_conference(conference.conference_id).participants.size() == 1,
            "Reading the invitation summary joined the guest");
    const auto ownership_call = alice.api->create_conference_link("Core membership ownership");
    const auto first_claim = guest.api->join_conference(ownership_call.conference_id, ownership_call.link_token);
    const auto second_claim = guest.api->join_conference(ownership_call.conference_id, ownership_call.link_token);
    require(first_claim.ok && second_claim.ok && first_claim.local_membership_id
                && second_claim.local_membership_id != first_claim.local_membership_id,
            "Separate views did not receive distinct local membership claims");
    guest.api->disconnect();
    require(guest.api->connect("127.0.0.1", port), "The membership owner could not reconnect");
    require(guest.api->release_conference_membership(ownership_call.conference_id, first_claim.local_membership_id).ok
                && guest.api->release_conference_membership(ownership_call.conference_id, first_claim.local_membership_id).ok,
            "Releasing an obsolete local claim was not idempotent");
    require(alice.api->get_conference(ownership_call.conference_id).participants.size() == 1,
            "Releasing one local claim removed the retained view");
    require(guest.api->release_conference_membership(ownership_call.conference_id, second_claim.local_membership_id).ok
                && alice.api->get_conference(ownership_call.conference_id).participants.empty(),
            "Releasing the final local claim did not leave the service");
    require(alice.api->end_conference(ownership_call.conference_id, ownership_call.revision).ok,
            "The membership ownership fixture did not end");
    require(bob.api->conference_media_rendezvous(conference.conference_id).error_code == "call_participant_denied",
            "An unjoined invitee obtained media credentials");
    require(bob.api->join_conference(conference.conference_id, {}).ok
                && guest.api->join_conference(conference.conference_id, conference.link_token).ok,
            "Conference participants could not join");
    backend::ConferenceMediaResult routes[3];
    for (int index = 0; index < 3; ++index) {
        routes[index] = clients[index]->api->conference_media_rendezvous(conference.conference_id);
        require(routes[index].ok && routes[index].peers.size() == 2, "The core lost a media peer");
    }
    for (int first = 0; first < 3; ++first) {
        for (int second = first + 1; second < 3; ++second) {
            const auto a = std::find_if(routes[first].peers.begin(), routes[first].peers.end(),
                [&](const auto& peer) { return peer.peer_user_id == users[second]; });
            const auto b = std::find_if(routes[second].peers.begin(), routes[second].peers.end(),
                [&](const auto& peer) { return peer.peer_user_id == users[first]; });
            require(a != routes[first].peers.end() && b != routes[second].peers.end()
                        && a->route.ok && b->route.ok && a->route.call_id == b->route.call_id
                        && a->route.key_b64 == b->route.key_b64
                        && a->route.sender_id == b->route.recipient_id
                        && a->route.registration != b->route.registration,
                    "The C++ peers received inconsistent conference assignments");
        }
    }
    require(guest.api->leave_conference(conference.conference_id).ok, "Conference media leave failed");
    const auto after_leave = alice.api->conference_media_rendezvous(conference.conference_id);
    require(after_leave.ok && after_leave.peers.size() == 1
                && after_leave.peers.front().peer_user_id == users[1], "The core retained a departed media peer");
    require(alice.api->end_conference(conference.conference_id, conference.revision).ok,
            "Conference media end failed");
    require(bob.api->conference_media_rendezvous(conference.conference_id).error_code == "call_participant_denied",
            "An ended conference still issued media credentials");
    std::cout << "[ok] portable conference media assignments and participant cleanup" << std::endl;
}
void verify_call_replacement(unsigned short port, bool fail_storage) {
    Client alice, bob, mirror;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port)
                && mirror.api->connect("127.0.0.1", port), "Call replacement clients could not connect");
    require(alice.api->login("alice", "alice_pw", "replacement-alice").ok
                && bob.api->login("bob", "bob_pw", "replacement-bob").ok
                && mirror.api->login("alice", "alice_pw", "replacement-alice").ok,
            "Call replacement clients could not authenticate");
    namespace calls = telegram_like::client::calls;
    const auto call = alice.api->call_invite_with_options("u_bob", {}, "audio", {.request_id = "replacement-intent"});
    require(call.ok, "Call replacement could not ring");
    if (fail_storage) {
        require(bob.api->call_accept(call.call_id).ok, "The failed replacement fixture could not connect");
    }
    const calls::CallReplacement request{{}, "replacement-intent", alice.api->session_id()};
    const auto replaced = calls::finish_call_for_replacement(*alice.api, request);
    if (fail_storage) {
        require(!replaced.ok && alice.api->get_call(call.call_id).state == "accepted"
                    && alice.api->list_call_history({}, 20).entries.empty(),
                "Failed durable termination falsely completed call replacement");
        std::cout << "[ok] call replacement retained the live call after durable end failed\n";
        return;
    }
    require(replaced.ok && replaced.call_id == call.call_id
                && alice.api->get_call(call.call_id).state == "canceled",
            "A pending outgoing request was not ended before replacement");
    require(calls::finish_call_for_replacement(*alice.api, request).ok,
            "An already terminal call blocked replacement");
    const auto incoming = bob.api->call_invite("u_alice", {}, "audio");
    require(incoming.ok && calls::finish_call_for_replacement(*alice.api,
                {incoming.call_id, {}, alice.api->session_id()}).ok
                && bob.api->get_call(incoming.call_id).state == "declined",
            "Replacing an incoming ring tried to end it instead of declining it");
    const auto live = alice.api->call_invite("u_bob", {}, "audio");
    require(live.ok && bob.api->call_accept(live.call_id).ok, "Live replacement fixture could not connect");
    require(!calls::finish_call_for_replacement(*mirror.api,
                {live.call_id, {}, mirror.api->session_id()}).ok
                && alice.api->get_call(live.call_id).state == "accepted",
            "Another login sharing the device ID terminated the active call");
    require(!calls::finish_call_for_replacement(*alice.api,
                {live.call_id, {}, mirror.api->session_id()}).ok,
            "A stale UI session replaced a current login's call");
    require(calls::finish_call_for_replacement(*alice.api,
                {live.call_id, {}, alice.api->session_id()}).ok,
            "The exact caller could not finish its accepted call");
    std::cout << "[ok] shared call replacement handled ringing, accepted, terminal and exact-session ownership\n";
}

void verify_call_request_recovery(unsigned short port) {
    Client alice, bob;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port),
            "Lost-reply clients could not connect");
    require(alice.api->login("alice", "alice_pw", "recovery-alice").ok
                && bob.api->login("bob", "bob_pw", "recovery-bob").ok,
            "Lost-reply clients could not authenticate");
    alice.api->set_timeout_ms(300);
    const backend::CallOptions options{.request_id = "committed-without-reply"};
    const auto missing = alice.api->call_invite_with_options("u_bob", "recovery-bob", "audio", options);
    require(!missing.ok && missing.error_code == "transport_error", "The fixture did not drop the creation reply");
    alice.api->set_timeout_ms(5000);
    const auto recovered = alice.api->get_call_request(options.request_id);
    require(recovered.ok && recovered.state == "ringing" && recovered.owned_here,
            "A committed call could not be recovered after its reply was lost");
    const auto pending = bob.api->pending_calls();
    require(pending.ok && pending.calls.size() == 1 && pending.calls.front().call_id == recovered.call_id,
            "Lost-reply recovery duplicated or lost the incoming call");
    require(alice.api->call_end(recovered.call_id).ok, "The recovered call could not end");
    std::cout << "[ok] committed phone call recovered after a real TCP reply was dropped\n";
}

void verify_incoming_calls(unsigned short port) {
    Client alice, bob, mirror, caller_mirror;
    for (auto* client : {&alice, &bob, &mirror, &caller_mirror}) {
        require(client->api->connect("127.0.0.1", port), "Incoming call client could not connect");
    }
    require(alice.api->login("alice", "alice_pw", "incoming-core-alice").ok
                && caller_mirror.api->login("alice", "alice_pw", "incoming-core-alice").ok
                && bob.api->login("bob", "bob_pw", "incoming-core-bob").ok
                && mirror.api->login("bob", "bob_pw", "incoming-core-bob").ok,
            "Incoming call clients could not authenticate");
    const backend::CallOptions options{.request_id = "core-incoming-intent"};
    const auto call = alice.api->call_invite_with_options("u_bob", "incoming-core-bob", "audio", options);
    require(call.ok && call.session_ownership_known && call.owned_here && call.request_id == options.request_id,
            "Typed call creation lost its request or session identity");
    const auto replay = alice.api->call_invite_with_options("u_bob", "incoming-core-bob", "audio", options);
    require(replay.ok && replay.call_id == call.call_id, "Repeating a creation made another phone call");
    const auto request = alice.api->get_call_request(options.request_id);
    require(request.ok && request.call_id == call.call_id && request.owned_here,
            "The creator could not recover a committed call request");
    require(caller_mirror.api->get_call_request(options.request_id).error_code == "unknown_call",
            "Another login recovered a private caller request");
    const auto pending = bob.api->pending_calls();
    require(pending.ok && pending.calls.size() == 1 && !pending.has_more
                && pending.calls.front().call_id == call.call_id && !pending.calls.front().owned_here
                && pending.calls.front().caller_display_name == "Alice" && pending.calls.front().request_id.empty(),
            "Typed incoming recovery lost metadata or exposed the caller's request identity");
    const auto accepted = bob.api->call_accept(call.call_id);
    require(accepted.ok && accepted.owned_here && accepted.request_id.empty(),
            "The accepting session lost ownership or received the private request id");
    const auto elsewhere = mirror.api->get_call(call.call_id);
    const auto caller_elsewhere = caller_mirror.api->get_call(call.call_id);
    require(elsewhere.ok && elsewhere.session_ownership_known && !elsewhere.owned_here
                && caller_elsewhere.ok && !caller_elsewhere.owned_here && caller_elsewhere.request_id.empty(),
            "Logins sharing a device ID were mistaken for the participating sessions");
    require(bob.api->pending_calls().calls.empty(), "An accepted call remained in the incoming queue");
    require(alice.api->call_end(call.call_id).ok, "The recovered call could not end");
    const auto terminal = alice.api->call_invite_with_options("u_bob", "incoming-core-bob", "audio", options);
    require(terminal.ok && terminal.call_id == call.call_id && terminal.state == "ended",
            "Repeating a finished request revived the call");
    const auto separate = caller_mirror.api->call_invite_with_options("u_bob", "incoming-core-bob", "audio", options);
    require(separate.ok && separate.call_id != call.call_id, "Different login sessions shared a creation key");
    require(alice.api->call_end(separate.call_id).error_code == "call_participant_denied",
            "A login sharing the device ID ended another login's call");
    require(caller_mirror.api->call_end(separate.call_id).ok, "The separate caller could not end its call");
    std::cout << "[ok] typed incoming recovery, exact-login ownership and private idempotent requests\n";
}

void verify_call_membership(unsigned short port) {
    Client alice, bob, mirror;
    for (auto* client : {&alice, &bob, &mirror}) {
        require(client->api->connect("127.0.0.1", port), "Call membership client could not connect");
    }
    require(alice.api->login("alice", "alice_pw", "lease-alice").ok
                && bob.api->login("bob", "bob_pw", "lease-bob").ok
                && mirror.api->login("bob", "bob_pw", "lease-bob").ok,
            "Call membership clients could not authenticate");
    const auto call = alice.api->call_invite_with_options("u_bob", {}, "audio", {.membership_lease = true});
    require(call.ok && call.lease_timeout_ms == 45000, "The caller lease was not negotiated");
    const auto accepted = bob.api->call_accept_with_options(call.call_id, {.membership_lease = true});
    require(accepted.ok && accepted.lease_timeout_ms == 45000, "The callee lease was not negotiated");
    require(mirror.api->call_heartbeat(call.call_id).error_code == "call_participant_denied",
            "A login sharing the device ID renewed another session's membership");
    const auto caller_pulse = alice.api->call_heartbeat(call.call_id);
    const auto callee_pulse = bob.api->call_heartbeat(call.call_id);
    require(caller_pulse.ok && callee_pulse.ok && caller_pulse.state == "accepted"
                && callee_pulse.state == "accepted" && caller_pulse.lease_timeout_ms == 45000,
            "The typed authenticated membership heartbeat failed");
    require(alice.api->call_end(call.call_id).ok, "The leased call could not end");
    const auto legacy = alice.api->call_invite("u_bob", {}, "audio");
    require(legacy.ok && legacy.lease_timeout_ms == 0, "The original call API silently enabled leases");
    const auto legacy_accept = bob.api->call_accept(legacy.call_id);
    require(legacy_accept.ok && legacy_accept.lease_timeout_ms == 0,
            "The original accept API silently enabled leases");
    require(alice.api->call_end(legacy.call_id).ok, "The legacy call could not end");
    std::cout << "[ok] typed negotiated phone membership and unchanged legacy API behavior\n";
}

void verify_call_busy(unsigned short port) {
    Client alice, bob;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port),
            "Busy call fixture could not connect");
    require(alice.api->login("alice", "alice_pw", "busy-alice").ok
                && bob.api->login("bob", "bob_pw", "busy-bob").ok,
            "Busy call fixture could not authenticate");
    const auto call = alice.api->call_invite("u_bob", {}, "audio");
    require(call.ok, "The busy call fixture could not ring");
    require(bob.api->call_decline_with_reason(call.call_id, "invalid").error_code == "invalid_input_payload",
            "An unknown decline reason was accepted");
    const auto declined = bob.api->call_decline_with_reason(call.call_id, "busy");
    require(declined.ok && declined.state == "declined" && declined.detail == "busy_by_callee",
            "The busy result lost its terminal state or reason");
    bool notified = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!notified) {
        std::unique_lock lock(alice.mutex);
        require(alice.ready.wait_until(lock, deadline, [&] { return !alice.events.empty(); }),
                "The caller did not receive busy signaling");
        auto event = std::move(alice.events.front());
        alice.events.pop_front();
        lock.unlock();
        if (event.first == "call_state") {
            const auto state = telegram_like::client::transport::parse_call_state_event(event.second);
            notified = state.ok && state.call_id == call.call_id
                && state.state == "declined" && state.detail == "busy_by_callee";
        }
    }
    const auto history = alice.api->list_call_history({}, 20);
    require(history.ok && history.entries.size() == 1 && history.entries.front().outcome == "declined",
            "Busy signaling did not retain compatible call history");
    std::cout << "[ok] typed busy signaling and compatible durable decline history\n";
}

void verify_conference_invitation_replacement(unsigned short port) {
    Client alice, bob, mirror;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port)
                && mirror.api->connect("127.0.0.1", port), "Invitation replacement clients could not connect");
    require(alice.api->login("alice", "alice_pw", "invitation-receiver").ok
                && bob.api->login("bob", "bob_pw", "invitation-caller").ok
                && mirror.api->login("alice", "alice_pw", "invitation-receiver").ok,
            "Invitation replacement clients could not authenticate");
    namespace calls = telegram_like::client::calls;
    const auto room = bob.api->create_conference("Invitation replacement fixture", {"u_alice"});
    require(room.ok, "The invitation replacement fixture could not ring");
    const auto pending = alice.api->pending_conference_invitations();
    require(pending.ok && pending.invitations.size() == 1, "The pending invitation is missing");
    const auto id = pending.invitations.front().invitation_id;
    require(!calls::finish_conference_invitation_for_replacement(*alice.api, id, mirror.api->session_id()).ok,
            "A stale login declined an invitation");
    require(!calls::finish_conference_invitation_for_replacement(*alice.api, id, alice.api->session_id()).ok
                && alice.api->get_conference_invitation(id).state == "ringing",
            "A failed decline did not retain the ringing invitation");
    require(calls::finish_conference_invitation_for_replacement(*alice.api, id, alice.api->session_id()).ok
                && alice.api->get_conference_invitation(id).state == "declined"
                && !alice.api->get_conference_membership(room.conference_id).member_here,
            "A lost decline reply did not recover authoritative terminal state");
    require(bob.api->end_conference(room.conference_id, room.revision).ok, "The first invitation fixture did not end");
    for (const bool accepted_here : {false, true}) {
        const auto next = bob.api->create_conference("Accepted invitation replacement fixture", {"u_alice"});
        const auto ringing = alice.api->pending_conference_invitations();
        require(next.ok && ringing.ok && ringing.invitations.size() == 1, "The accepted invitation fixture did not ring");
        const auto invitation = ringing.invitations.front().invitation_id;
        auto& receiver = accepted_here ? alice : mirror;
        require(receiver.api->accept_conference_invitation(invitation).ok, "The fixture invitation did not accept");
        const auto result = calls::finish_conference_invitation_for_replacement(
            *alice.api, invitation, alice.api->session_id());
        require(result.ok != accepted_here
                    && receiver.api->get_conference_membership(next.conference_id).member_here,
                "Invitation replacement disturbed accepted membership or raced local presentation");
        require(bob.api->end_conference(next.conference_id, next.revision).ok, "The accepted fixture did not end");
    }
    std::cout << "[ok] invitation replacement checked decline failure, lost replies and exact-session acceptance\n";
}

void verify_conference_replacement(unsigned short port, bool fail_leave) {
    Client alice, bob, mirror;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port)
                && mirror.api->connect("127.0.0.1", port), "Conference departure clients could not connect");
    require(alice.api->login("alice", "alice_pw", "departure-owner").ok
                && bob.api->login("bob", "bob_pw", "departure-guest").ok
                && mirror.api->login("bob", "bob_pw", "departure-guest").ok,
            "Conference departure clients could not authenticate");
    const auto room = alice.api->create_conference("Conference replacement fixture", {});
    require(room.ok, "The old conference could not create");
    const auto joined = bob.api->join_conference(room.conference_id, room.link_token);
    require(joined.ok && joined.local_membership_id, "The old guest view did not join");
    const auto revoked = alice.api->revoke_conference_link(room.conference_id, room.revision);
    require(revoked.ok, "The old invitation could not revoke");
    namespace calls = telegram_like::client::calls;
    require(!calls::finish_conference_for_replacement(*bob.api,
                {room.conference_id, room.link_token, mirror.api->session_id()}).ok
                && bob.api->get_conference_membership(room.conference_id).member_here,
            "A stale UI login departed the current conference");
    const auto result = calls::finish_conference_for_replacement(*bob.api,
        {room.conference_id, {}, bob.api->session_id()});
    if (fail_leave) {
        require(!result.ok && result.recovered.ok && result.recovered.member_here
                    && result.recovered.local_membership_id
                    && result.recovered.local_membership_id != joined.local_membership_id
                    && bob.api->get_conference_membership(room.conference_id).member_here,
                "A failed departure did not recover the old view claim after token revocation");
        require(bob.api->release_conference_membership(room.conference_id,
                    result.recovered.local_membership_id).ok,
                "The recovered old view could not release its own claim");
    } else {
        require(result.ok && !bob.api->get_conference_membership(room.conference_id).member_here
                    && bob.api->get_conference(room.conference_id).error_code == "call_participant_denied",
                "Lost departure ACK recovery depended on reading revoked guest metadata");
    }
    require(!bob.api->get_conference_membership(room.conference_id).member_here,
            "The old guest retained live membership");
    require(alice.api->end_conference(room.conference_id, revoked.revision).ok,
            "The departure fixture could not end");
    std::cout << "[ok] checked conference departure, private status recovery and revoked-link view restoration\n";
}

void verify_conference_media_state(unsigned short port) {
    Client alice, bob, mirror;
    for (auto* client : {&alice, &bob, &mirror}) {
        require(client->api->connect("127.0.0.1", port), "Media state client could not connect");
    }
    require(alice.api->login("alice", "alice_pw", "media-state-alice").ok &&
                bob.api->login("bob", "bob_pw", "shared-media-device").ok &&
                mirror.api->login("bob", "bob_pw", "shared-media-device").ok,
            "Media state client could not log in");
    const auto room = alice.api->create_conference("Typed media state", {"u_bob"});
    require(room.ok && room.media_state_supported && room.participants.size() == 1 &&
                !room.participants.front().media_state_known,
            "The typed initial media state fabricated a published preference");
    require(bob.api->join_conference(room.conference_id, {}).ok, "The second media participant could not join");
    alice.api->set_timeout_ms(300);
    const auto lost = alice.api->update_conference_media_state(room.conference_id, 1, true, false);
    alice.api->set_timeout_ms(5000);
    require(!lost.ok && lost.error_code == "transport_error", "The committed media reply was not dropped");
    const auto readback = bob.api->get_conference(room.conference_id);
    const auto own = std::find_if(readback.participants.begin(), readback.participants.end(), [](const auto& member) {
        return member.user_id == "u_alice";
    });
    require(readback.ok && own != readback.participants.end() && own->media_state_known && own->media_sequence == 1 &&
                own->muted && !own->camera_enabled,
            "A lost media reply lost its committed remote state");
    require(alice.api->update_conference_media_state(room.conference_id, 1, true, false).ok,
            "An exact media replay was not idempotent");
    require(!alice.api->update_conference_media_state(room.conference_id, 1, false, true).ok,
            "Conflicting media replay overwrote the current state");
    require(alice.api->update_conference_media_state(room.conference_id, 2, false, true).ok,
            "A newer typed camera state could not save");
    require(alice.api->get_conference(room.conference_id).error_code == "bad_response",
            "The typed parser accepted a malformed media boolean");
    const auto legacy = alice.api->get_conference(room.conference_id);
    require(legacy.ok && !legacy.media_state_supported &&
                std::none_of(legacy.participants.begin(), legacy.participants.end(),
                             [](const auto& participant) {
                                 return participant.media_state_known;
                             }),
            "A legacy response fabricated supported media state");
    require(alice.api->get_conference(room.conference_id).media_state_supported,
            "The client did not recover after rejecting a malformed state");
    require(mirror.api->update_conference_media_state(room.conference_id, 2, true, true).error_code ==
                "call_participant_denied",
            "A shared device ID bypassed exact-session media permissions");
    require(alice.api->end_conference(room.conference_id, room.revision).ok,
            "The typed media state fixture could not end");
    std::cout
        << "[ok] typed ordered media state, committed reply loss, malformed response and exact-session permissions\n";
}

void verify_conference_session_membership(unsigned short port) {
    Client alice, bob, mirror;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port)
                && mirror.api->connect("127.0.0.1", port), "Conference membership clients could not connect");
    require(alice.api->login("alice", "alice_pw", "conference-owner").ok
                && bob.api->login("bob", "bob_pw", "conference-guest").ok
                && mirror.api->login("bob", "bob_pw", "conference-guest").ok,
            "Conference membership clients could not authenticate");
    const auto room = alice.api->create_conference("Typed exact membership", {});
    require(room.ok && room.membership_known && room.member_here, "Conference creation lost exact membership");
    const auto joined = bob.api->join_conference(room.conference_id, room.link_token);
    require(joined.ok && joined.membership_known && joined.member_here,
            "The joining login did not acquire membership");
    const auto own_membership = bob.api->get_conference_membership(room.conference_id);
    const auto other_membership = mirror.api->get_conference_membership(room.conference_id);
    require(own_membership.ok && own_membership.member_here && other_membership.ok && !other_membership.member_here,
            "The typed own-membership query confused exact sessions");
    const auto elsewhere = mirror.api->get_conference(room.conference_id);
    require(elsewhere.ok && elsewhere.membership_known && !elsewhere.member_here,
            "A shared device ID was mistaken for the participating login");
    const auto revoked = alice.api->revoke_conference_link(room.conference_id, room.revision);
    require(revoked.ok && !revoked.link_available, "The owner could not revoke its invitation");
    const auto recovered = bob.api->join_conference(room.conference_id, room.link_token);
    require(recovered.ok && recovered.member_here && recovered.participants.size() == 2,
            "An existing exact member could not restore its view after link revocation");
    require(mirror.api->join_conference(room.conference_id, room.link_token).error_code == "call_participant_denied",
            "Another login reused a revoked link to acquire membership");
    require(!bob.api->leave_conference(room.conference_id).member_here,
            "A successful leave kept its exact membership flag");
    const auto absent = bob.api->get_conference_membership(room.conference_id);
    require(absent.ok && !absent.member_here, "The departed link guest could not verify its own absence");
    require(bob.api->join_conference(room.conference_id, room.link_token).error_code == "call_participant_denied",
            "Leaving retained a right to rejoin through the revoked link");
    require(alice.api->end_conference(room.conference_id, revoked.revision).ok,
            "The typed membership fixture could not end");
    std::cout << "[ok] typed conference session ownership and live-member recovery after link revocation\n";
}

void verify_conference_invitations(unsigned short port) {
    Client alice, bob, mirror;
    for (auto* client : {&alice, &bob, &mirror}) {
        require(client->api->connect("127.0.0.1", port), "Conference invitation client could not connect");
    }
    require(alice.api->login("alice", "alice_pw", "conference-ring-alice").ok
                && bob.api->login("bob", "bob_pw", "conference-ring-bob").ok
                && mirror.api->login("bob", "bob_pw", "conference-ring-bob").ok,
            "Conference invitation clients could not authenticate");
    const auto room = alice.api->create_conference_with_options("Typed ringing", {"u_bob"}, {"u_bob"});
    require(room.ok && room.local_membership_id && room.pending_invited_user_ids.size() == 1,
            "Typed conference creation did not ring its participant");
    const auto pending = bob.api->pending_conference_invitations();
    require(pending.ok && pending.invitations.size() == 1 && pending.invitations.front().video,
            "Typed conference pending invitations lost video intent");
    require(pending.invitations.front().other_participants.size() == 1
                && pending.invitations.front().other_participants.front().user_id == "u_alice"
                && pending.invitations.front().other_participants.front().display_name == "Alice",
            "Typed incoming conference lost its other participant identities");
    const auto id = pending.invitations.front().invitation_id;
    const auto accepted = bob.api->accept_conference_invitation(id);
    require(accepted.ok && accepted.local_membership_id && accepted.participants.size() == 2
                && accepted.pending_invited_user_ids.empty(), "Typed invitation acceptance did not join");
    const auto here = bob.api->get_conference_invitation(id);
    const auto elsewhere = mirror.api->get_conference_invitation(id);
    require(here.ok && here.accepted_here && elsewhere.ok && !elsewhere.accepted_here,
            "Typed invitation ownership confused sessions sharing a device ID");
    require(mirror.api->accept_conference_invitation(id).error_code == "call_not_ringing",
            "A second session stole the accepted invitation");
    require(bob.api->release_conference_membership(room.conference_id, accepted.local_membership_id).ok,
            "Accepted invitation did not participate in local membership ownership");
    require(alice.api->get_conference(room.conference_id).participants.size() == 1,
            "Closing the accepted invitation left a phantom member");
    const auto declined_room = alice.api->create_conference("Typed decline", {"u_bob"});
    const auto second = bob.api->pending_conference_invitations();
    require(declined_room.ok && second.ok && second.invitations.size() == 1,
            "The second typed invitation did not ring");
    const auto declined = bob.api->decline_conference_invitation(second.invitations.front().invitation_id, "busy");
    require(declined.ok && declined.state == "declined" && declined.detail == "busy"
                && bob.api->pending_conference_invitations().invitations.empty(),
            "Typed busy response did not clear ringing");
    bool decoded = false;
    {
        std::lock_guard lock(bob.mutex);
        for (const auto& [type, envelope] : bob.events) {
            if (type == "conference_invitation") {
                const auto event = telegram_like::client::transport::parse_conference_invitation_event(envelope);
                require(event.ok, "Typed conference push could not decode");
                decoded = true;
            }
        }
    }
    require(decoded, "The C++ client did not receive a real conference invitation push");
    require(alice.api->end_conference(room.conference_id, room.revision).ok
                && alice.api->end_conference(declined_room.conference_id, declined_room.revision).ok,
            "Typed conference fixture could not end");
    std::cout << "[ok] typed conference invitations and exact-session membership ownership\n";
}

void verify_account_call_cleanup(unsigned short port) {
    Client alice, bob;
    require(alice.api->connect("127.0.0.1", port) && bob.api->connect("127.0.0.1", port),
            "Account call cleanup clients could not connect");
    require(alice.api->login("alice", "alice_pw", "account-call-alice").ok
                && bob.api->login("bob", "bob_pw", "account-call-bob").ok,
            "Account call cleanup clients could not authenticate");
    const auto completed = alice.api->call_invite("u_bob", {}, "audio");
    require(completed.ok && bob.api->call_accept(completed.call_id).ok
                && alice.api->call_end(completed.call_id).ok,
            "The completed call fixture did not persist");
    const auto active = alice.api->call_invite("u_bob", {}, "audio");
    require(active.ok && bob.api->call_accept(active.call_id).ok,
            "The active call fixture did not connect");
    require(alice.api->account_delete("alice_pw").ok, "The caller account did not delete");
    bool ended = false;
    bool history_changed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!ended || !history_changed) {
        std::unique_lock lock(bob.mutex);
        require(bob.ready.wait_until(lock, deadline, [&] { return !bob.events.empty(); }),
                "Account removal did not notify the surviving C++ client");
        auto event = std::move(bob.events.front());
        bob.events.pop_front();
        lock.unlock();
        if (event.first == "call_state") {
            const auto state = telegram_like::client::transport::parse_call_state_event(event.second);
            if (state.ok && state.call_id == active.call_id && state.state == "ended") {
                ended = true;
            }
        } else if (event.first == "call_history_changed") {
            history_changed = true;
        }
    }
    const auto history = bob.api->list_call_history({}, 20);
    require(history.ok && history.entries.empty(), "The C++ peer retained deleted-account call history");
    std::cout << "[ok] typed account removal ended the peer call and invalidated its history\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--history-page-scope") {
            Client alice;
            require(alice.api->connect("127.0.0.1", port_number(argv[2]))
                        && alice.api->login("alice", "alice_pw", "history-page-scope").ok,
                    "The history scope client could not sign in");
            const auto first = alice.api->conversation_history_page(peer, {}, 25);
            require(first.ok && first.conversations.size() == 1
                        && first.conversations.front().conversation_id == peer
                        && first.conversations.front().messages.size() == 25
                        && first.conversations.front().has_more
                        && !first.conversations.front().next_before_message_id.empty(),
                    "The shared provider returned an unrelated conversation");
            const auto other = alice.api->conversation_history_page("history_scope_other", {}, 15);
            require(other.ok && other.conversations.size() == 1
                        && other.conversations.front().has_more,
                    "The second history page has no independent cursor");
            chat::ChatStore store;
            store.set_account_scope("history-page-scope");
            store.set_current_user("u_alice");
            store.apply_history_page(first);
            store.apply_history_page(other);
            const auto cursor = other.conversations.front().next_before_message_id;
            const auto second = alice.api->conversation_history_page(
                peer, first.conversations.front().next_before_message_id, 25);
            require(second.ok && second.conversations.size() == 1,
                    "The next history page widened its scope");
            store.apply_history_page(second);
            require(conversation(store).messages.size() == 50,
                    "The shared provider repeated the first history page");
            require(store.history_has_more("history_scope_other")
                        && store.history_next_before_message_id("history_scope_other") == cursor,
                    "Loading one history page reset another conversation's pagination");
            const auto legacy = alice.api->conversation_history_page(peer, "legacy-broad", 25);
            require(legacy.ok && legacy.conversations.size() == 1,
                    "A legacy broad reply escaped the shared provider's scope filter");
            for (const auto* marker : {"duplicate-scope", "missing-scope", "malformed-scope"}) {
                const auto invalid = alice.api->conversation_history_page(peer, marker, 25);
                require(!invalid.ok, "The shared provider accepted an invalid scoped history reply");
            }
            std::cout << "[ok] scoped history, independent cursors and legacy/malformed reply handling\n";
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--call-history-batch") {
            Client alice;
            const auto port = port_number(argv[2]);
            require(alice.api->connect("127.0.0.1", port)
                        && alice.api->login("alice", "alice_pw", "typed-call-history").ok,
                    "The typed history client could not sign in");
            const auto before = alice.api->list_call_history({}, 100);
            require(before.ok && before.entries.size() == 3, "The typed history fixture is incomplete");
            const std::vector<std::string> selected{before.entries[0].call_id, before.entries[1].call_id};
            const auto incomplete = alice.api->delete_call_history_entries(selected, false);
            require(!incomplete.ok && incomplete.error_code == "bad_response",
                    "The shared provider accepted an incomplete delete acknowledgement");
            require(alice.api->list_call_history({}, 100).entries.size() == 3,
                    "The malformed-reply fixture changed durable data");
            require(alice.api->delete_call_history_entries(selected, false).ok,
                    "The shared provider could not delete the complete selection");
            const auto after = alice.api->list_call_history({}, 100);
            require(after.ok && after.entries.size() == 1, "The shared provider left part of the selection visible");
            std::cout << "[ok] typed batch deletion rejected partial ACK and applied the complete durable selection\n";
            return 0;
        }
        if (argc == 3 && (std::string(argv[1]) == "--call-replacement"
                || std::string(argv[1]) == "--call-replacement-failure")) {
            verify_call_replacement(port_number(argv[2]), std::string(argv[1]) == "--call-replacement-failure");
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--call-request-recovery") {
            verify_call_request_recovery(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--incoming-calls") {
            verify_incoming_calls(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--call-membership") {
            verify_call_membership(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--call-busy") {
            verify_call_busy(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--conference-invitation-replacement") {
            verify_conference_invitation_replacement(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && (std::string(argv[1]) == "--conference-replacement"
                || std::string(argv[1]) == "--conference-replacement-failure")) {
            verify_conference_replacement(port_number(argv[2]), std::string(argv[1]) == "--conference-replacement-failure");
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--conference-media-state") {
            verify_conference_media_state(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--conference-session-membership") {
            verify_conference_session_membership(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--conference-invitations") {
            verify_conference_invitations(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--account-call-cleanup") {
            verify_account_call_cleanup(port_number(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--conference-media") {
            verify_conference_media_contract(port_number(argv[2]));
            return 0;
        }
        require(argc == 3, "Usage: core_service_chain_test port owned-cache-directory");
        const auto directory = std::filesystem::path(argv[2]);
        require(std::filesystem::is_directory(directory), "Owned cache directory missing");
        Client alice, bob;
        chat::ChatStore a, b;
        initialize(alice, a, port_number(argv[1]), "alice");
        initialize(bob, b, port_number(argv[1]), "bob");
        const auto link_only = alice.api->create_conference_link("Core invitation");
        require(link_only.ok && link_only.participants.empty() && link_only.link_available,
                "Creating a call link joined the microphone session");
        const auto rotated_link = alice.api->rotate_conference_link(link_only.conference_id, link_only.revision);
        require(rotated_link.ok && rotated_link.link_token != link_only.link_token
                    && rotated_link.revision == link_only.revision + 1,
                "The core could not replace a conference invitation");
        require(bob.api->join_conference(link_only.conference_id, link_only.link_token).error_code
                    == "call_participant_denied", "The old conference link survived rotation");
        require(bob.api->join_conference(link_only.conference_id, rotated_link.link_token).ok,
                "The replacement conference link could not join");
        require(alice.api->end_conference(link_only.conference_id, rotated_link.revision).ok,
                "The link-only conference could not end");
        const auto conference = alice.api->create_conference("Core conference", {"u_bob"});
        require(conference.ok && conference.link_available && !conference.media_available
                    && conference.link_token.size() == 43 && conference.participants.size() == 1,
                "The core did not create a real conference invitation");
        const auto joined_conference = bob.api->join_conference(conference.conference_id, {});
        require(joined_conference.ok && joined_conference.participants.size() == 2,
                "The real conference roster lost an invited participant");
        require(bob.api->end_conference(conference.conference_id, conference.revision).error_code
                    == "call_participant_denied", "A participant ended the owner's conference");
        require(bob.api->leave_conference(conference.conference_id).ok,
                "The shared core could not leave the conference");
        require(bob.api->join_conference(conference.conference_id, {}).ok,
                "The shared core could not rejoin the conference");
        verify_profile_photos(alice, bob);
        const auto personal_channel_id = verify_personal_channel(alice, bob);
        const auto saved_gif_id = verify_gif_library(alice, bob, port_number(argv[1]));
        const auto saved_sticker = verify_sticker_library(alice, bob, port_number(argv[1]));
        const auto alice_policy = alice.api->account_inactivity_get();
        const auto bob_policy = bob.api->account_inactivity_get();
        require(alice_policy.ok && alice_policy.snapshot && !alice_policy.snapshot->configured
                    && bob_policy.ok && bob_policy.snapshot && !bob_policy.snapshot->configured,
                "Existing accounts must start with a proposed period and no enforced expiry");
        auto other_scope = *alice_policy.snapshot;
        other_scope.account_scope = bob_policy.snapshot->account_scope;
        require(alice.api->account_inactivity_update(other_scope, 90).error_code == "account_inactivity_conflict",
                "The service accepted an inactivity update from a different session scope");
        const auto saved_policy = alice.api->account_inactivity_update(*alice_policy.snapshot, 90);
        require(saved_policy.ok && saved_policy.snapshot && saved_policy.snapshot->days == 90
                    && saved_policy.snapshot->configured && saved_policy.snapshot->expiration_enforced,
                "The real provider did not save the active inactivity policy");
        backend::TextFormatting format;
        format.spans.push_back({0, 1, "**"});
        const auto pending = a.add_pending_message(peer, original_text(), 1234, {}, format);
        require(count(a, pending) == 1, "Pending state missing");
        const auto sent = alice.api->send_formatted_message(peer, {}, original_text(), format, false, 0);
        require(sent.ok && sent.text == original_text() && sent.created_at_ms > 0, "Canonical UTF8 send failed");
        a.resolve_pending_message(peer, pending, sent);
        require(count(a, pending) == 0 && count(a, sent.message_id) == 1, "ACK did not replace pending exactly once");
        bob.await_message(b, sent.message_id);
        require(message(b, sent.message_id).text == original_text(), "Actual push changed text");
        require(message(b, sent.message_id).formatting.spans.size() == 1, "Actual push lost message formatting");
        const telegram_like::client::media::DocumentMedia animation{
            telegram_like::client::media::DocumentMediaKind::Animation, 64, 48, 1000, std::nullopt};
        const std::string animation_bytes = "opaque upload fixture for document attributes";
        const backend::MessageSendOptions attachment_options{sent.message_id, true, 0};
        const auto typed_attachment = alice.api->send_attachment_with_options(
            peer, "Animation caption", "animation.mp4", "video/mp4", animation_bytes,
            attachment_options, animation);
        require(typed_attachment.ok && typed_attachment.document_media == animation
                    && typed_attachment.silent && typed_attachment.reply_to_message_id == sent.message_id,
                "Typed upload did not return canonical attributes");
        bob.await_message(b, typed_attachment.message_id);
        require(message(b, typed_attachment.message_id).document_media == animation
                    && message(b, typed_attachment.message_id).silent
                    && message(b, typed_attachment.message_id).reply_to_message_id == sent.message_id,
                "Typed upload push lost attributes");
        auto file_media = animation;
        file_media.kind = telegram_like::client::media::DocumentMediaKind::File;
        const auto file_attachment = alice.api->send_attachment_with_options(
            peer, "Video as file", "original.mp4", "video/mp4", animation_bytes,
            attachment_options, file_media);
        require(file_attachment.ok && file_attachment.document_media == file_media &&
                    file_attachment.mime_type == "video/mp4", "File upload lost its presentation or MIME type");
        bob.await_message(b, file_attachment.message_id);
        const auto& pushed_file = message(b, file_attachment.message_id);
        require(pushed_file.document_media == file_media && pushed_file.mime_type == "video/mp4" &&
                    telegram_like::client::media::inline_media_mime(pushed_file.document_media, pushed_file.mime_type).empty(),
                "Receiving the file push changed its presentation or MIME type");
        struct AudioFixture {
            media::DocumentMediaKind kind;
            const char* filename;
            const char* mime;
            int side;
        };
        const AudioFixture audio_fixtures[] = {
            {media::DocumentMediaKind::Voice, "recording.wav", "audio/wav", 0},
            {media::DocumentMediaKind::Music, "voice-message.wav", "audio/wav", 0},
            {media::DocumentMediaKind::VideoNote, "clip.mp4", "video/mp4", 64},
        };
        std::vector<std::pair<std::string, media::DocumentMedia>> typed_audio;
        for (const auto& fixture : audio_fixtures) {
            const media::DocumentMedia document{fixture.kind, fixture.side, fixture.side, 1000};
            const auto uploaded = alice.api->send_attachment_with_document_media(
                peer, "", fixture.filename, fixture.mime, animation_bytes, document);
            require(uploaded.ok && uploaded.document_media == document,
                "A normalized voice/music/video-note upload lost its attributes");
            bob.await_message(b, uploaded.message_id);
            require(message(b, uploaded.message_id).document_media == document,
                "A normalized voice/music/video-note push lost its attributes");
            typed_audio.emplace_back(uploaded.message_id, document);
            const auto category = fixture.kind == media::DocumentMediaKind::Music ? "music" : "voice";
            const auto directory = bob.api->shared_media_page(peer, category, 0, 100);
            const auto photos = bob.api->shared_media_page(peer, "media", 0, 100);
            require(directory.ok && std::any_of(directory.entries.begin(), directory.entries.end(),
                    [&](const auto& entry) { return entry.attachment_id == uploaded.attachment_id; })
                && photos.ok && std::none_of(photos.entries.begin(), photos.entries.end(),
                    [&](const auto& entry) { return entry.attachment_id == uploaded.attachment_id; }),
                "Normalized audio/video-note shared-media classification ignored document attributes");
        }
        backend::PollSettings settings;
        settings.photo_b64 =
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGMQVVgLAAEwAOPvCBQSAAAAAElFTkSuQmCC";
        settings.option_photos_b64 = {"", settings.photo_b64};
        const auto poll = alice.api->create_configured_poll(peer, "Shared core photo poll", {"Yes", "No"}, false, settings);
        require(poll.ok && poll.poll && poll.created && !poll.attachment_id.empty() && poll.mime_type == "image/png",
                "The real poll response lost its photo descriptor");
        const auto option_photo = poll.poll->options[1].photo_attachment_id;
        require(poll.poll->options[0].photo_attachment_id.empty() && !option_photo.empty()
                && option_photo != poll.attachment_id, "The response assigned the photo to the wrong option");
        a.apply_poll_update(poll);
        bob.await_message(b, poll.message_id);
        const auto& pushed = message(b, poll.message_id);
        require(pushed.attachment_id == poll.attachment_id && pushed.filename == poll.filename
                && pushed.mime_type == poll.mime_type && pushed.size_bytes == poll.size_bytes && pushed.poll,
                "The real poll push lost its photo or voting controls");
        require(pushed.poll->options[1].photo_attachment_id == option_photo, "The poll push dropped the option photo");
        backend::PollSettings quiz_settings;
        quiz_settings.correct_options = {0};
        quiz_settings.explanation_photo_b64 = settings.photo_b64;
        const auto quiz = alice.api->create_configured_poll(peer, "Shared core quiz feedback", {"Yes", "No"}, false, quiz_settings);
        require(quiz.ok && quiz.poll && !quiz.poll->explanation_photo_id.empty(), "The author did not receive the quiz feedback photo");
        const auto explanation_photo = quiz.poll->explanation_photo_id;
        a.apply_poll_update(quiz);
        bob.await_message(b, quiz.message_id);
        require(message(b, quiz.message_id).poll && message(b, quiz.message_id).poll->explanation_photo_id.empty()
                && bob.api->fetch_attachment(explanation_photo).error_code == "attachment_access_denied",
                "The quiz leaked its feedback photo before voting");
        const auto feedback = bob.api->vote_poll(peer, quiz.message_id, {1});
        require(feedback.ok && feedback.poll && feedback.poll->explanation_photo_id == explanation_photo,
                "The valid vote did not reveal the quiz feedback photo");
        b.apply_poll_update(feedback);
        const auto photo_restart = prepare_photo_template(alice, bob, port_number(argv[1]));
        const auto file_restart = prepare_file_template(alice, bob);
        const auto template_restart = prepare_template_restart(alice, bob, saved_sticker.first, saved_gif_id);
        catch_up(alice, a); catch_up(bob, b);
        require(a.save_to_file((directory / "alice.json").string()) && b.save_to_file((directory / "bob.json").string()), "Cache save failed");
        const auto shared_photos = alice.api->shared_media_page(peer, "media", 0, 100);
        const auto shared_files = alice.api->shared_media_page(peer, "files", 0, 100);
        const auto shared_gifs = alice.api->shared_media_page(peer, "gifs", 0, 100);
        require(shared_photos.ok && shared_files.ok && shared_gifs.ok,
                "The core provider could not load shared media categories");
        require(std::none_of(shared_photos.entries.begin(), shared_photos.entries.end(), [&](const auto& entry) {
            return entry.attachment_id == typed_attachment.attachment_id
                || entry.attachment_id == file_attachment.attachment_id || entry.filename == "smile.webp";
        }), "Shared photos/videos included a sticker, animation or explicitly sent file");
        require(std::any_of(shared_files.entries.begin(), shared_files.entries.end(), [&](const auto& entry) {
            return entry.attachment_id == file_attachment.attachment_id;
        }), "The explicitly sent video file was missing from Files");
        require(std::any_of(shared_gifs.entries.begin(), shared_gifs.entries.end(), [&](const auto& entry) {
            return entry.attachment_id == typed_attachment.attachment_id;
        }), "The animation was missing from GIFs");
        alice.api->disconnect(); bob.api->disconnect();
        std::cout << "ready " << sent.message_id << std::endl;
        std::string new_port, original, offline;
        require(bool(std::cin >> new_port >> original >> offline) && original == sent.message_id, "Resume command missing");
        chat::ChatStore restored_a, restored_b;
        recover(alice, restored_a, directory / "alice.json", port_number(new_port), original, offline);
        recover(bob, restored_b, directory / "bob.json", port_number(new_port), original, offline);
        verify_template_restart(alice, bob, template_restart, saved_sticker.second);
        verify_photo_template_restart(alice, bob, photo_restart);
        verify_file_template_restart(alice, bob, file_restart);
        catch_up(alice, restored_a);
        catch_up(bob, restored_b);
        const auto restored_channel = alice.api->personal_channel();
        require(restored_channel.ok && restored_channel.channel
                    && restored_channel.channel->conversation_id == personal_channel_id,
                "Service process restart lost the selected personal channel");
        require(alice.api->fetch_attachment(restored_channel.channel->avatar_attachment_id).content == avatar_fixture_image(),
                "Service process restart lost the personal channel avatar bytes");
        auto channel_state = restored_channel;
        for (const auto& mode : {"before", "foreign", "stale", "after"}) {
            const auto cleared_channel = alice.api->update_personal_channel({}, channel_state.revision);
            const bool recovered = std::string(mode) == "after";
            require(recovered ? cleared_channel.ok && !cleared_channel.channel
                              : !cleared_channel.ok && cleared_channel.error_code == "transport_error",
                    "C++ personal channel clear accepted an unsafe acknowledgement state");
            const auto actual = alice.api->personal_channel();
            const bool committed = std::string(mode) != "before";
            require(actual.ok && actual.user_id == "u_alice"
                        && actual.revision == channel_state.revision + (committed ? 1 : 0)
                        && actual.channel.has_value() == !committed,
                    "C++ personal channel fault changed actual persistence or replayed a write");
            if (committed && !recovered) {
                channel_state = alice.api->update_personal_channel(personal_channel_id, actual.revision);
                require(channel_state.ok && channel_state.channel
                            && channel_state.revision == actual.revision + 1,
                        "C++ personal channel test could not restore its actual selected channel");
            } else {
                channel_state = actual;
            }
            std::cout << "personal channel " << mode << " verified" << std::endl;
        }
        require(!channel_state.channel && channel_state.revision == restored_channel.revision + 5,
                "C++ personal channel recovery changed the exact durable mutation count");
        const auto restored_stickers = alice.api->sticker_catalog_query({"u_alice", {}, {}, {}, 5});
        require(restored_stickers.state == telegram_like::client::media::StickerCatalogState::Ready
                    && !restored_stickers.groups.empty() && !restored_stickers.groups.front().items.empty()
                    && restored_stickers.groups.front().items.front().id == saved_sticker.first,
                "The service restart lost the saved sticker favorite");
        const auto restored_sticker_bytes = alice.api->fetch_attachment(saved_sticker.first);
        require(restored_sticker_bytes.ok && restored_sticker_bytes.content == saved_sticker.second,
                "The service restart changed the sticker asset bytes");
        const auto restored_policy = alice.api->account_inactivity_get();
        require(restored_policy.ok && restored_policy.snapshot &&
                    restored_policy.snapshot->days == saved_policy.snapshot->days &&
                    restored_policy.snapshot->revision == saved_policy.snapshot->revision &&
                    restored_policy.snapshot->expiration_enforced,
                "Service restart lost the account inactivity policy");
        require(restored_a.current_user_id() == "u_alice" && restored_a.account_scope() == "core-chain/alice", "Cache account identity lost");
        require(restored_b.current_user_id() == "u_bob" && restored_b.account_scope() == "core-chain/bob", "Bob cache identity lost");
        chat::ChatStore fresh_upload_sync;
        fresh_upload_sync.set_current_user("u_bob");
        fresh_upload_sync.apply_sync(bob.api->conversation_sync());
        require(message(fresh_upload_sync, typed_attachment.message_id).document_media == animation,
                "Service restart lost the uploaded media attributes");
        for (const auto& [id, document] : typed_audio) {
            const auto& restored = message(fresh_upload_sync, id);
            const auto downloaded = bob.api->fetch_attachment(restored.attachment_id);
            require(message(restored_b, id).document_media == document
                && restored.document_media == document && downloaded.ok && downloaded.content == animation_bytes,
                "Service restart lost normalized voice/music/video-note attributes or file bytes");
        }
        const auto restored_files = alice.api->shared_media_page(peer, "files", 0, 100);
        require(restored_files.ok && std::any_of(restored_files.entries.begin(), restored_files.entries.end(),
                [&](const auto& entry) { return entry.attachment_id == file_attachment.attachment_id; }),
                "The service restart changed the explicit file's shared-media category");
        const auto& restored_file = message(fresh_upload_sync, file_attachment.message_id);
        const auto downloaded_file = bob.api->fetch_attachment(restored_file.attachment_id);
        require(restored_file.document_media == file_media && downloaded_file.ok &&
                    downloaded_file.mime_type == "video/mp4" && downloaded_file.content == animation_bytes,
                "Service restart lost the file presentation, MIME type or bytes");
        const auto downloaded_animation = bob.api->fetch_attachment(typed_attachment.attachment_id);
        require(downloaded_animation.ok && downloaded_animation.content == animation_bytes,
                "Service restart lost the typed upload bytes");
        const auto& saved_poll = message(restored_b, poll.message_id);
        require(saved_poll.attachment_id == poll.attachment_id && saved_poll.poll && saved_poll.size_bytes == poll.size_bytes,
                "The restored poll lost its photo or voting controls");
        const auto photo = bob.api->fetch_attachment(saved_poll.attachment_id);
        require(photo.ok && photo.content.starts_with("\x89PNG\r\n\x1a\n")
                && photo.content.size() == static_cast<std::size_t>(poll.size_bytes),
                "The restarted service could not deliver the poll photo");
        const auto saved_option = bob.api->fetch_attachment(saved_poll.poll->options[1].photo_attachment_id);
        require(saved_poll.poll->options[1].photo_attachment_id == option_photo
                && saved_option.ok && saved_option.content == photo.content, "The option photo did not survive restart");
        const auto& quiz_feedback = message(restored_b, quiz.message_id);
        const auto saved_feedback = bob.api->fetch_attachment(explanation_photo);
        require(quiz_feedback.poll && quiz_feedback.poll->explanation_photo_id == explanation_photo
                && saved_feedback.ok && saved_feedback.content == photo.content, "Quiz feedback did not survive restart");
        const auto vote = bob.api->vote_poll(peer, poll.message_id, {1});
        require(vote.ok && vote.poll && vote.poll->my_choices == std::vector<int>{1},
                "The restored poll rejected a valid vote");
        require(restored_a.delivery_state(peer, original).state == chat::DeliveryState::Read, "Shared core delivery state missed read marker");
        require(message(restored_a, original).formatting.spans.size() == 1
            && message(restored_b, original).formatting.spans.size() == 1, "Cache or restart lost message formatting");
        const auto restored_gifs = alice.api->gif_catalog_query({"u_alice", {}, {}, 3});
        require(restored_gifs.state == telegram_like::client::media::GifState::Ready
                    && restored_gifs.items.size() == 1 && restored_gifs.items.front().attachment_id == saved_gif_id
                    && alice.api->fetch_attachment(saved_gif_id).ok,
                "The saved GIF library or bytes did not survive the actual service restart");
        const auto restored_conference = alice.api->get_conference(conference.conference_id);
        require(restored_conference.ok && restored_conference.participants.empty()
                    && restored_conference.link_available && restored_conference.revision == conference.revision,
                "Restart lost the conference invitation or restored stale live devices");
        require(bob.api->join_conference(conference.conference_id, conference.link_token).ok,
                "The core could not join the persisted conference");
        const auto revoked_conference = alice.api->revoke_conference_link(
            conference.conference_id, conference.revision);
        require(revoked_conference.ok && !revoked_conference.link_available
                    && revoked_conference.participants.size() == 1,
                "Revoking the link removed a current conference participant");
        require(alice.api->end_conference(conference.conference_id, conference.revision).error_code
                    == "invalid_registration_payload", "A stale revision ended the conference");
        const auto ended_conference = alice.api->end_conference(
            conference.conference_id, revoked_conference.revision);
        require(ended_conference.ok && ended_conference.ended && ended_conference.participants.empty(),
                "The core did not end the real conference");
        const auto fresh = alice.api->send_message(peer, "after actual restart");
        require(fresh.ok, "Send after recovery failed");
        restored_a.apply_sent_message(peer, fresh);
        bob.await_message(restored_b, fresh.message_id);
        require(message(restored_b, fresh.message_id).text == "after actual restart", "Post-restart push missing");
        Client other_device;
        require(other_device.api->connect("127.0.0.1", port_number(new_port))
                && other_device.api->login("bob", "bob_pw", "core-chain-revoked-device").ok,
                "The second device could not sign in");
        require(bob.api->revoke_device("core-chain-revoked-device").ok, "The owner could not revoke the second device");
        std::string ended;
        {
            std::unique_lock lock(other_device.mutex);
            const auto event = [&] {
                return std::find_if(other_device.events.begin(), other_device.events.end(),
                    [](const auto& entry) { return entry.first == "session_ended"; });
            };
            require(other_device.ready.wait_for(lock, std::chrono::seconds(5), [&] { return event() != other_device.events.end(); }),
                    "The revoked device did not receive its session end event");
            ended = event()->second;
        }
        namespace wire = telegram_like::client::transport;
        require(wire::parse_session_end_event(ended, other_device.api->session_id(), "u_bob") == wire::SessionEndReason::DeviceRevoked,
                "The shared parser did not recognize a real same-account revocation");
        require(!wire::parse_session_end_event(ended, bob.api->session_id(), "u_bob")
                && !wire::parse_session_end_event(ended, other_device.api->session_id(), "u_alice"),
                "The shared parser accepted a session end event for another session or user");
        require(other_device.api->conversation_sync().error_code == "invalid_session", "The revoked backend could still sync");
        alice.api->disconnect();
        bob.api->disconnect();
        std::cout << "personal channel persistence ready" << std::endl;
        std::string cleared_port;
        require(static_cast<bool>(std::cin >> cleared_port), "Missing personal channel persistence port");
        require(alice.api->connect("127.0.0.1", port_number(cleared_port))
                    && bob.api->connect("127.0.0.1", port_number(cleared_port)),
                "Personal channel persistence reconnect failed");
        const auto durable_channel = alice.api->personal_channel();
        require(durable_channel.ok && durable_channel.user_id == "u_alice" && !durable_channel.channel
                    && durable_channel.revision == channel_state.revision,
                "Lost-acknowledgement clear did not survive another actual service restart");
        require(bob.api->conversation_sync().ok, "The online peer could not resume before account deletion");
        std::cout << "personal channel persistence verified" << std::endl;
        require(alice.api->account_delete("alice_pw", "").ok, "The test account could not be deleted");
        std::string history_update;
        {
            std::unique_lock lock(bob.mutex);
            const auto event = [&] {
                return std::find_if(bob.events.begin(), bob.events.end(),
                    [](const auto& entry) { return entry.first == "conversation_history_updated"; });
            };
            require(bob.ready.wait_for(lock, std::chrono::seconds(5), [&] { return event() != bob.events.end(); }),
                    "The online peer did not receive a history update");
            history_update = event()->second;
        }
        auto online_bob = restored_b;
        online_bob.apply_push("conversation_history_updated", history_update);
        require(message(online_bob, original).deleted && conversation(online_bob).title == "Deleted Account",
                "The shared store did not replace the online peer's cached history");
        catch_up(bob, restored_b);
        const auto& deleted = message(restored_b, original);
        require(deleted.deleted && deleted.text.empty() && deleted.sender_user_id == "u_deleted",
                "An incremental catch-up left the deleted account's message visible");
        require(conversation(restored_b).title == "Deleted Account" && conversation(restored_b).participant_user_ids.size() == 2,
                "The deleted private chat lost its read-only peer identity");
        require(bob.api->send_message(peer, "cannot send").error_code == "unknown_user",
                "A deleted private chat still accepted new messages");
        std::cout << "complete" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "core service chain failed: " << error.what() << '\n';
        return 1;
    }
}
