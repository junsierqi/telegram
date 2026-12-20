#include "accounts/account_session.h"
#include "transport/control_plane_client.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace accounts = telegram_like::client::accounts;
namespace transport = telegram_like::client::transport;
constexpr auto scope = "owned-photo-album-outbox";
constexpr auto source = "source-peer";
constexpr auto target = "conv_alice_bob";
constexpr auto text = "Original album comment";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

chat::ChatStore owned_store() {
    chat::ChatStore result;
    result.set_account_scope(scope);
    result.set_current_user("u_alice");
    return result;
}

std::vector<std::string> identifiers() {
    return {"msg_source_0", "msg_source_1"};
}

backend::TextFormatting formatting() {
    backend::TextFormatting result;
    result.spans.push_back({0, 8, "**"});
    return result;
}

chat::ChatStore source_store() {
    auto result = owned_store();
    for (const auto& id : identifiers()) {
        backend::MessageResult message;
        message.ok = true;
        message.message_id = id;
        message.conversation_id = source;
        message.sender_user_id = "u_bob";
        message.text = "Photo caption";
        message.created_at_ms = 1000;
        message.attachment_id = "owned-fixture-photo";
        message.filename = "photo.png";
        message.mime_type = "image/png";
        message.size_bytes = 3;
        message.grouped_id = "media_group_" + std::string(32, 'a');
        result.apply_sent_message(source, message);
    }
    return result;
}

chat::PendingTextSend add_comment(chat::ChatStore& store, bool silent = false) {
    backend::MessageSendOptions options;
    options.clear_draft = false;
    options.silent = silent;
    const auto local = store.add_pending_text_send(target, text, options, formatting());
    const auto result = store.pending_text_send(target, local);
    require(result.has_value(), "Original comment admission failed");
    return *result;
}

std::string snapshot(const chat::ChatStore& store) {
    std::ostringstream stream;
    require(store.save_to_stream(stream), "Linked snapshot failed");
    return stream.str();
}

const chat::Message* row(const chat::ChatStore& store, const std::string& id) {
    for (const auto& peer : store.conversation_view()) {
        if (peer.conversation_id == target) {
            const auto found = std::find_if(peer.messages.begin(), peer.messages.end(),
                [&](const auto& value) { return value.message_id == id; });
            return found == peer.messages.end() ? nullptr : &*found;
        }
    }
    return nullptr;
}

backend::MessageResult comment_ack(const chat::PendingTextSend& original) {
    backend::MessageResult result;
    result.ok = true;
    result.conversation_id = original.conversation_id;
    result.sender_user_id = original.sender_user_id;
    result.request_id = original.request_id;
    result.message_id = "msg_confirmed_comment";
    result.text = original.text;
    result.formatting = original.formatting;
    result.silent = original.options.silent;
    result.reply_to_message_id = original.options.reply_to_message_id;
    result.created_at_ms = 2000;
    return result;
}

backend::PhotoAlbumForwardResult album_ack(const chat::PendingPhotoAlbumForward& original) {
    backend::PhotoAlbumForwardResult result;
    result.ok = true;
    result.source_conversation_id = original.source_conversation_id;
    result.conversation_id = original.conversation_id;
    result.request_id = original.request_id;
    result.drop_author = original.options.drop_author;
    result.drop_media_captions = original.options.drop_media_captions;
    result.silent = original.options.silent;
    for (std::size_t index = 0; index != original.parts.size(); ++index) {
        const auto& part = original.parts[index];
        result.source_message_ids.push_back(part.source_message_id);
        backend::MessageResult message;
        message.ok = true;
        message.silent = original.options.silent;
        message.message_id = "msg_group_" + std::to_string(index);
        message.conversation_id = original.conversation_id;
        message.sender_user_id = original.sender_user_id;
        message.text = original.options.drop_media_captions ? "" : "Photo caption";
        message.created_at_ms = 2000;
        message.attachment_id = "owned-fixture-photo";
        message.filename = "photo.png";
        message.mime_type = "image/png";
        message.size_bytes = 3;
        message.grouped_id = "media_group_" + std::string(32, 'b');
        if (!original.options.drop_author) {
            message.forwarded_from_conversation_id = original.source_conversation_id;
            message.forwarded_from_message_id = part.source_message_id;
            message.forwarded_from_sender_user_id = "u_bob";
        }
        result.message_ids.push_back(message.message_id);
        result.messages.push_back(std::move(message));
    }
    return result;
}

void verify_distinct_groups() {
    auto store = source_store();
    const auto comment = add_comment(store);
    const auto first = store.add_pending_photo_album_forward(source, identifiers(), target, {}, comment);
    chat::PhotoAlbumForwardSourceSnapshot other{scope, "u_alice", source,
        source_store().conversation_view().front().messages};
    for (auto& message : other.messages) {
        message.message_id += "_second";
        message.grouped_id = "media_group_" + std::string(32, 'c');
    }
    const auto second = store.add_pending_photo_album_forward(other, target, {}, comment);
    require(first && second && first->request_id != second->request_id, "Distinct groups not admitted");
    store.resolve_pending_message(target, comment.local_message_id, comment_ack(comment));
    require(store.photo_album_forward_ready(*first) && store.photo_album_forward_ready(*second),
        "One original comment did not ready both groups");
    auto first_ack = album_ack(*first);
    auto second_ack = album_ack(*second);
    for (std::size_t index = 0; index != second_ack.messages.size(); ++index) {
        auto& message = second_ack.messages[index];
        message.message_id += "_second";
        message.grouped_id = "media_group_" + std::string(32, 'd');
        second_ack.message_ids[index] = message.message_id;
    }
    require(store.fail_pending_photo_album_forward(*first, "owned-lost-reply")
        && store.resolve_pending_photo_album_forward(*second, second_ack), "Partial result control failed");
    auto restored = owned_store();
    std::istringstream input(snapshot(store));
    require(restored.load_from_stream(input), "Two-group snapshot restore failed");
    require(restored.retry_pending_photo_album_forward(target, first->parts.front().local_message_id) == first,
        "Retry changed first original group");
    require(restored.resolve_pending_photo_album_forward(*first, first_ack), "Original first group did not settle");
    std::vector<std::string> actual;
    for (const auto& peer : restored.conversation_view()) {
        if (peer.conversation_id == target) {
            for (const auto& message : peer.messages) {
                actual.push_back(message.message_id);
            }
        }
    }
    std::vector<std::string> expected{comment_ack(comment).message_id};
    expected.insert(expected.end(), first_ack.message_ids.begin(), first_ack.message_ids.end());
    expected.insert(expected.end(), second_ack.message_ids.begin(), second_ack.message_ids.end());
    require(actual == expected && restored.last_message_id(target) == second_ack.message_ids.back(),
        "Equal-time sibling order or last-message fact changed");
    std::cout << "[ok] Shared original comment readies two distinct groups; partial ACK/cache/original retry preserves comment-A-B order and last fact.\n";
}

void verify_silent_comment() {
    for (const auto silent : {false, true}) {
        auto store = source_store();
        const auto comment = add_comment(store, silent);
        const auto before = snapshot(store);
        require(!store.add_pending_photo_album_forward(source, identifiers(), target, {false, false, !silent}, comment)
            && snapshot(store) == before, "Group accepted a comment with another quiet choice");
        const auto intent = store.add_pending_photo_album_forward(source, identifiers(), target,
            {false, false, silent}, comment);
        require(intent && !store.photo_album_forward_ready(*intent), "Quiet linked group bypassed its comment");
        auto restored = owned_store();
        std::istringstream cache(snapshot(store));
        require(restored.load_from_stream(cache), "Linked quiet cache restore failed");
        const auto recovered = restored.pending_photo_album_forward_comment(*intent);
        require(recovered && recovered->request_id == comment.request_id
            && recovered->local_message_id == comment.local_message_id
            && recovered->options == comment.options && recovered->text == comment.text,
            "Linked quiet comment lost across restore");
        restored.resolve_pending_message(target, comment.local_message_id, comment_ack(comment));
        require(restored.photo_album_forward_ready(*intent)
            && restored.resolve_pending_photo_album_forward(*intent, album_ack(*intent)),
            "Matching linked quiet comment/group failed settlement");
    }
    std::cout << "[ok] linked group/comment quiet consistency, cache, ordered settlement\n";
}

void verify_state() {
    auto store = source_store();
    const auto original_comment = add_comment(store);
    const auto before = snapshot(store);
    const std::vector<std::function<void(chat::PendingTextSend&)>> invalid_comments{
        [](auto& value) { value.sender_user_id = "u_bob"; },
        [](auto& value) { value.conversation_id = "foreign"; },
        [](auto& value) { value.local_message_id = "local_missing"; },
        [](auto& value) { value.request_id = "foreign-key"; },
        [](auto& value) { value.text = "Current replacement"; },
        [](auto& value) { value.formatting = {}; },
        [](auto& value) { value.options.clear_draft = true; },
    };
    for (const auto& mutate : invalid_comments) {
        auto invalid = original_comment;
        mutate(invalid);
        require(!store.add_pending_photo_album_forward(source, identifiers(), target, {}, invalid)
            && snapshot(store) == before, "Foreign/replaced original comment admitted");
    }
    const auto intent = store.add_pending_photo_album_forward(source, identifiers(), target, {}, original_comment);
    require(intent && intent->comment && intent->comment->request_id == original_comment.request_id
        && !store.photo_album_forward_ready(*intent), "Original link missing or prematurely ready");
    const auto pending = snapshot(store);
    require(!store.resolve_pending_photo_album_forward(*intent, album_ack(*intent)) && snapshot(store) == pending,
            "Group settled before comment confirmation");
    store.apply_message_edited(target, original_comment.local_message_id, "Changed current input");
    require(snapshot(store) == pending, "Linked original text was edited");
    const std::vector<std::function<void(backend::MessageResult&)>> invalid_acks{
        [](auto& value) { value.request_id = "foreign"; },
        [](auto& value) { value.sender_user_id = "u_bob"; },
        [](auto& value) { value.conversation_id = "foreign"; },
        [](auto& value) { value.message_id = "local_invalid"; },
        [](auto& value) { value.text = "Wrong original"; },
        [](auto& value) { value.formatting = {}; },
        [](auto& value) { value.attachment_id = "foreign-photo"; },
    };
    for (const auto& mutate : invalid_acks) {
        auto invalid = comment_ack(original_comment);
        mutate(invalid);
        store.resolve_pending_message(target, original_comment.local_message_id, invalid);
        require(snapshot(store) == pending && !store.photo_album_forward_ready(*intent),
                "Invalid comment receipt changed or confirmed original operation");
    }
    auto fork = store.fork_view();
    const auto accepted_comment = comment_ack(original_comment);
    fork.resolve_pending_message(target, original_comment.local_message_id, accepted_comment);
    require(store.photo_album_forward_ready(*intent) && !store.pending_photo_album_forward_comment(*intent)
        && store.pending_photo_album_forward(target, intent->parts[0].local_message_id) == intent,
        "Confirmation changed original identity or remained unready");
    auto restored = owned_store();
    std::istringstream confirmed(snapshot(store));
    require(restored.load_from_stream(confirmed) && restored.photo_album_forward_ready(*intent),
            "Confirmed original link lost on reload");
    require(restored.resolve_pending_photo_album_forward(*intent, album_ack(*intent))
        && restored.last_message_id(target) == "msg_group_1", "Equal-time comment/group order lost");
    store.apply_message_deleted(target, intent->parts[0].local_message_id);
    require(row(store, accepted_comment.message_id) && !row(store, accepted_comment.message_id)->deleted,
            "Cancelling a confirmed group removed delivered comment");
    for (bool remove_text : {false, true}) {
        auto cancelled = source_store();
        const auto comment = add_comment(cancelled);
        const auto group = cancelled.add_pending_photo_album_forward(source, identifiers(), target, {}, comment);
        cancelled.apply_message_deleted(target, remove_text ? comment.local_message_id : group->parts[0].local_message_id);
        require(!cancelled.pending_text_send(target, comment.local_message_id)
            && !cancelled.pending_photo_album_forward(target, group->parts[0].local_message_id),
            "Unconfirmed linked cancellation left an orphan");
        const auto deleted = snapshot(cancelled);
        cancelled.resolve_pending_message(target, comment.local_message_id, comment_ack(comment));
        require(snapshot(cancelled) == deleted && !cancelled.resolve_pending_photo_album_forward(*group, album_ack(*group)),
                "Late cancelled receipt resurrected linked data");
    }
    auto shared = source_store();
    const auto shared_comment = add_comment(shared);
    const auto first = shared.add_pending_photo_album_forward(source, identifiers(), target, {}, shared_comment);
    const auto second = shared.add_pending_photo_album_forward(source, identifiers(), target, {}, shared_comment);
    shared.apply_message_deleted(target, first->parts[0].local_message_id);
    require(shared.pending_text_send(target, shared_comment.local_message_id).has_value()
        && shared.pending_photo_album_forward(target, second->parts[0].local_message_id).has_value(),
        "One cancelled group removed a still-referenced original comment");
    shared.apply_message_deleted(target, shared_comment.local_message_id);
    require(!shared.pending_photo_album_forward(target, second->parts[0].local_message_id),
            "Text cancellation missed another linked group");
    auto current = source_store();
    const auto comment = add_comment(current);
    const auto group = current.add_pending_photo_album_forward(source, identifiers(), target, {}, comment);
    auto ack = comment_ack(comment);
    current.apply_sent_message(target, ack);
    current.apply_message_edited(target, ack.message_id, "Newer canonical comment");
    auto newer = ack;
    newer.message_id = "msg_other_equal_time";
    current.apply_sent_message(target, newer);
    current.resolve_pending_message(target, comment.local_message_id, ack);
    require(row(current, ack.message_id)->text == "Newer canonical comment"
        && current.last_message_id(target) == newer.message_id, "Linked text ACK overwrote known current facts");
    require(current.resolve_pending_photo_album_forward(*group, album_ack(*group))
        && current.last_message_id(target) == newer.message_id, "Group overwrote unrelated equal-time last fact");
    auto deleted_comment = source_store();
    const auto deleted_text = add_comment(deleted_comment);
    const auto deleted_group = deleted_comment.add_pending_photo_album_forward(
        source, identifiers(), target, {}, deleted_text);
    const auto delivered = comment_ack(deleted_text);
    deleted_comment.apply_sent_message(target, delivered);
    deleted_comment.apply_message_deleted(target, delivered.message_id);
    deleted_comment.resolve_pending_message(target, deleted_text.local_message_id, delivered);
    require(deleted_comment.photo_album_forward_ready(*deleted_group)
        && row(deleted_comment, delivered.message_id)->deleted
        && row(deleted_comment, delivered.message_id)->text.empty(),
        "Bound late comment ACK resurrected known deletion");
    auto scheduled = source_store();
    backend::MessageSendOptions later;
    later.scheduled_at_ms = 4102444800000LL;
    const auto scheduled_local = scheduled.add_pending_text_send(target, text, later);
    const auto scheduled_text = scheduled.pending_text_send(target, scheduled_local);
    const auto scheduled_before = snapshot(scheduled);
    require(scheduled_text && !scheduled.add_pending_photo_album_forward(
        source, identifiers(), target, {}, *scheduled_text) && snapshot(scheduled) == scheduled_before,
        "Scheduled text was treated as immediate confirmed-first comment");
    std::cout << "[ok] original comment admission/order/identity/confirmation/current facts/shared cancel/reload\n";
}

std::string read_file(const char* path);

void emit_fixtures(const char* directory) {
    const std::filesystem::path root(directory);
    require(std::filesystem::create_directories(root), "Fixture directory already exists");
    auto store = source_store();
    const auto comment = add_comment(store);
    const auto intent = store.add_pending_photo_album_forward(source, identifiers(), target, {}, comment);
    require(intent && store.save_to_file((root / "linked-pending.json").string()), "Linked pending fixture failed");
    store.resolve_pending_message(target, comment.local_message_id, comment_ack(comment));
    require(store.save_to_file((root / "linked-confirmed.json").string()), "Linked confirmed fixture failed");
    require(store.resolve_pending_photo_album_forward(*intent, album_ack(*intent))
        && store.save_to_file((root / "settled.json").string()), "Settled fixture failed");
    auto quiet = source_store();
    const auto quiet_comment = add_comment(quiet, true);
    require(quiet.add_pending_photo_album_forward(source, identifiers(), target,
        {false, false, true}, quiet_comment)
        && quiet.save_to_file((root / "silent-linked-pending.json").string()), "Quiet linked fixture failed");
    auto unlinked = source_store();
    require(unlinked.add_pending_photo_album_forward(source, identifiers(), target).has_value()
        && unlinked.save_to_file((root / "unlinked.json").string()), "Unlinked compatibility fixture failed");
    auto orphan = source_store();
    const auto original = add_comment(orphan);
    require(orphan.add_pending_photo_album_forward(source, identifiers(), target, {}, original).has_value(),
            "Owned orphan preflight control failed");
    auto& rooms = const_cast<std::vector<chat::Conversation>&>(orphan.conversation_view());
    auto& room = *std::find_if(rooms.begin(), rooms.end(), [](const auto& value) {
        return value.conversation_id == target;
    });
    // Deliberate owned corruption: a complete group cannot outlive an unconfirmed text row.
    std::erase_if(room.messages, [&](const auto& value) { return value.message_id == original.local_message_id; });
    std::ostringstream stream;
    stream << "Keep existing output";
    require(!orphan.save_to_stream(stream) && stream.str() == "Keep existing output",
            "Orphaned link wrote before snapshot preflight");
    const auto sentinel = root / "preflight-sentinel.txt";
    {
        std::ofstream output(sentinel);
        output << "Keep existing file";
    }
    require(!orphan.save_to_file(sentinel.string()) && read_file(sentinel.string().c_str()) == "Keep existing file",
            "Orphaned link truncated an existing file");
}

std::string read_file(const char* path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "Missing owned real-path input");
    return {(std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()};
}

void real_checks(int port, const std::string& mode, const char* cache_path, const char* manifest_path,
        const char* first_path, const char* second_path) {
    transport::JsonValue manifest;
    require(transport::JsonParser(read_file(manifest_path)).parse(manifest) && manifest.is_object(),
            "Invalid owned real-path manifest");
    const auto& fields = *manifest.as_object();
    const auto flag = [&](const char* name) {
        const auto* value = transport::find_member(fields, name);
        require(value && std::get_if<bool>(&value->storage), "Missing owned Boolean expectation");
        return std::get<bool>(value->storage);
    };
    auto client = std::dynamic_pointer_cast<transport::ControlPlaneClient>(backend::make_backend());
    require(client && client->connect("127.0.0.1", static_cast<unsigned short>(port)), "Owned connection failed");
    const auto auth = client->login("alice", "alice_pw", "original-forward-comment");
    require(auth.ok, "Owned authentication failed");
    auto root = owned_store();
    if (mode == "resume") {
        require(root.load_from_file(cache_path), "Original linked snapshot unavailable");
    } else {
        const auto sync = client->conversation_sync();
        require(sync.ok, "Owned authoritative source sync failed");
        root.apply_sync(sync);
    }
    auto owner = accounts::AccountSession::adopt("owned-linked-forward", client, auth, std::move(root));
    require(owner && owner->valid(), "Accepted linked-forward owner missing");
    std::optional<chat::PendingPhotoAlbumForward> intent;
    {
        auto view = owner->fork_view();
        if (mode == "resume") {
            for (const auto& peer : view.conversation_view()) {
                for (const auto& message : peer.messages) {
                    if (peer.conversation_id == target && message.send_forward_source) {
                        intent = view.retry_pending_photo_album_forward(target, message.message_id);
                        break;
                    }
                }
                if (intent) {
                    break;
                }
            }
        } else {
            const auto comment = add_comment(view);
            const auto* values = transport::find_member(fields, "ids");
            require(values && values->is_array(), "Missing original source IDs");
            std::vector<std::string> ids;
            for (const auto& value : *values->as_array()) {
                require(value.is_string(), "Invalid owned source ID");
                ids.push_back(*value.as_string());
            }
            intent = view.add_pending_photo_album_forward(transport::string_or_empty(fields, "source"),
                ids, target, {flag("drop_author"), flag("drop_media_captions")}, comment);
        }
        require(intent && intent->comment, "Original comment/group link missing");
        if (const auto comment = view.pending_photo_album_forward_comment(*intent); mode == "resume" && comment) {
            require(view.retry_pending_text_send(target, comment->local_message_id).has_value(),
                    "Original failed comment retry unavailable");
        }
        require(view.stage_local_draft({target, "Newer recipient input", "", 0, {}}) != 0
            && view.save_to_file(cache_path), "Original linked operations were not durably admitted");
    }
    // Retain only accepted account ownership; the frontend view no longer exists.
    const auto original_comment = owner->store().pending_photo_album_forward_comment(*intent);
    backend::MessageResult comment_result;
    backend::PhotoAlbumForwardResult group_result;
    if (mode == "text-drop" || mode == "group-drop") {
        client->set_timeout_ms(300);
    }
    if (original_comment) {
        comment_result = client->send_text_once(original_comment->conversation_id, original_comment->text,
            original_comment->request_id, original_comment->options, original_comment->formatting);
    }
    if (!original_comment || comment_result.ok) {
        std::vector<std::string> ids;
        for (const auto& part : intent->parts) {
            ids.push_back(part.source_message_id);
        }
        group_result = client->forward_photo_album_once(intent->source_conversation_id, ids,
            intent->conversation_id, intent->request_id, intent->options);
    } else {
        group_result.error_code = "comment_unconfirmed";
    }
    if (mode == "text-drop") {
        require(original_comment && !comment_result.ok && comment_result.error_code == "transport_error"
            && !group_result.ok, "Text ACK loss did not stop group transmission");
    } else if (mode == "group-drop") {
        require(original_comment && comment_result.ok && !group_result.ok
            && group_result.error_code == "transport_error", "Group ACK loss not observed");
    } else {
        require(group_result.ok && group_result.replayed == flag("group_replayed"), "Group retry changed identity");
        require(!original_comment || (comment_result.ok && comment_result.replayed == flag("text_replayed")),
                "Original comment was changed or duplicated");
        const auto* count = transport::find_member(fields, "visible_count");
        require(count && std::get_if<double>(&count->storage)
            && group_result.messages.size() == static_cast<std::size_t>(std::get<double>(count->storage)),
            "Current group receipt subset changed");
        const auto first = read_file(first_path);
        const auto second = read_file(second_path);
        for (const auto& message : group_result.messages) {
            const auto found = std::find(group_result.message_ids.begin(), group_result.message_ids.end(), message.message_id);
            const auto index = static_cast<std::size_t>(found - group_result.message_ids.begin());
            const auto bytes = client->fetch_attachment(message.attachment_id);
            require(bytes.ok && bytes.content == (index % 2 ? second : first), "Forwarded original bytes changed");
        }
        const auto sync = client->conversation_sync();
        require(sync.ok, "Current canonical sync unavailable");
        owner->store().apply_sync(sync);
    }
    client->disconnect();
    if (original_comment) {
        const auto before = snapshot(owner->store());
        require(!owner->settle_photo_album_forward_comment("foreign-scope", *intent, comment_result)
            && snapshot(owner->store()) == before, "Foreign scope changed linked owner");
        require(owner->settle_photo_album_forward_comment(scope, *intent, comment_result),
                "Closed accepted owner could not settle original linked comment");
    }
    require(owner->settle_photo_album_forward(scope, *intent, group_result), "Retained group settlement failed");
    if (group_result.ok) {
        require(!owner->store().pending_photo_album_forward(target, intent->parts[0].local_message_id)
            && !owner->store().pending_text_send(target, intent->comment->local_message_id),
            "Successful linked settlement retained placeholders");
    } else {
        require(owner->store().photo_album_forward_ready(*intent) == (mode == "group-drop")
            && row(owner->store(), intent->parts[0].local_message_id)->delivery_state == "failed",
            "Lost ACK changed dependency confirmation or whole-group state");
    }
    require(owner->store().local_draft(target)->draft.text == "Newer recipient input"
        && owner->store().save_to_file(cache_path), "Linked completion lost newer input or cache");
    auto reopened = owned_store();
    require(reopened.load_from_file(cache_path), "Linked state reopen failed");
    require(owner->retire() && !owner->settle_photo_album_forward_comment(scope, *intent, comment_result),
            "Retired owner accepted linked completion");
    std::cout << "[ok] actual original comment/group " << mode << " ordered receipts/cache/closed owner\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            verify_state();
            verify_distinct_groups();
            verify_silent_comment();
        } else if (argc == 3 && std::string(argv[1]) == "emit") {
            emit_fixtures(argv[2]);
        } else if (argc == 4 && std::string(argv[1]) == "decode") {
            auto store = source_store();
            const auto before = snapshot(store);
            const bool accepted = store.load_from_file(argv[2]);
            require(accepted == (std::string(argv[3]) == "accept"), "Unexpected linked snapshot acceptance");
            require(accepted || snapshot(store) == before, "Rejected linked snapshot partially published data");
        } else if (argc == 8 && std::string(argv[1]) == "sdk") {
            const auto port = std::stoi(argv[2]);
            require(port > 0 && port <= 65535, "Invalid owned port");
            real_checks(port, argv[3], argv[4], argv[5], argv[6], argv[7]);
        } else {
            throw std::runtime_error("Unknown owned linked-forward test arguments");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "photo album forward comment: " << error.what() << '\n';
        return 1;
    }
}
