#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
using telegram_like::client::transport::ControlPlaneClient;
constexpr auto peer = "conv_alice_bob";
const std::string process_text = "Owned reliable send: "
                                 "\xe4\xb8\xad\xe6\x96\x87"
                                 " "
                                 "\xf0\x9f\x99\x82";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

chat::ChatStore owned_store() {
    chat::ChatStore store;
    store.set_account_scope("owned-text-outbox");
    store.set_current_user("u_alice");
    return store;
}

std::string snapshot(const chat::ChatStore& store) {
    std::ostringstream output;
    require(store.save_to_stream(output), "Core intent save failed");
    return output.str();
}

std::size_t message_count(const chat::ChatStore& store, const std::string& id) {
    std::size_t count = 0;
    for (const auto& conversation : store.conversations()) {
        for (const auto& message : conversation.messages) {
            count += message.message_id == id;
        }
    }
    return count;
}

template <typename Intent>
backend::MessageResult acknowledgement(const Intent& intent) {
    backend::MessageResult result;
    result.ok = true;
    result.message_id = "msg_owned_text";
    result.request_id = intent.request_id;
    result.conversation_id = intent.conversation_id;
    result.sender_user_id = intent.sender_user_id;
    result.text = intent.text;
    result.reply_to_message_id = intent.options.reply_to_message_id;
    result.silent = intent.options.silent;
    result.scheduled_at_ms = intent.options.scheduled_at_ms;
    result.scheduled = intent.options.scheduled_at_ms > 0;
    result.schedule_repeat_period = intent.options.schedule_repeat_period;
    result.formatting = intent.formatting;
    return result;
}

void independent_batch_checks() {
    auto store = owned_store();
    store.ensure_local_conversation(peer, "Owned direct", {"u_alice", "u_bob"});
    store.ensure_local_conversation("owned-saved", "Saved", {"u_alice"});
    backend::MessageSendOptions options;
    options.clear_draft = false;
    const auto control = store.add_pending_text_send(peer, "Delivered control", options);
    const auto control_intent = store.pending_text_send(peer, control);
    require(control_intent.has_value(), "Batch control intent missing");
    store.resolve_pending_message(peer, control, acknowledgement(*control_intent));
    const auto previous_last = store.conversation_view().front().last_message_id;
    const auto previous_unread = store.conversation_view().front().unread_count;
    const auto previous = store.add_pending_text_send(peer, "Existing independent operation", options);
    backend::ConversationDraft draft;
    draft.conversation_id = peer;
    draft.text = "Independent composer draft";
    const auto revision = store.stage_local_draft(draft);
    auto fork = store.fork_view();
    const auto* account = &store.conversation_view();
    const auto before = snapshot(store);
    require(store.add_pending_text_send_batch({peer, "missing"}, "Original", options).empty()
        && store.add_pending_text_send_batch({peer, peer}, "Original", options).empty()
        && store.add_pending_text_send_batch({peer}, "Original", {}).empty()
        && snapshot(store) == before, "Invalid batch partly changed existing account");
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 8, "**"});
    const auto batch = store.add_pending_text_send_batch({peer, "owned-saved"}, "Original rich comment", options, formatting);
    require(batch.size() == 2 && batch[0].request_id != batch[1].request_id
        && batch[0].options == options && batch[0].formatting.spans.size() == 1
        && store.local_draft(peer)->revision == revision && store.local_draft(peer)->draft.text == draft.text
        && store.conversation_view().front().last_message_id == previous_last
        && store.conversation_view().front().unread_count == previous_unread,
        "Independent batch changed drafts, server IDs or unread state");
    auto altered = batch;
    altered.back().text += " changed";
    require(!store.rollback_pending_text_send_batch(altered)
        && store.pending_text_send(peer, batch[0].local_message_id).has_value()
        && store.pending_text_send("owned-saved", batch[1].local_message_id).has_value(),
        "Invalid rollback partly removed original operations");
    auto restored = owned_store();
    std::istringstream input(snapshot(store));
    require(restored.load_from_stream(input), "Independent batch cache failed");
    for (const auto& intent : batch) {
        const auto original = restored.pending_text_send(intent.conversation_id, intent.local_message_id);
        require(original && original->request_id == intent.request_id && original->text == intent.text
            && original->options == intent.options && original->formatting.spans.size() == 1,
            "Batch reload changed immutable message identity/options/comment");
    }
    require(store.rollback_pending_text_send_batch(batch) && &store.conversation_view() == account
        && &fork.conversation_view() == account && message_count(store, batch[0].local_message_id) == 0
        && message_count(fork, batch[1].local_message_id) == 0 && message_count(store, previous) == 1
        && store.local_draft(peer)->draft.text == draft.text
        && store.conversation_view().front().last_message_id == previous_last,
        "Pre-network rollback replaced shared account data or removed unrelated state");
    const auto next = store.add_pending_text_send(peer, "Next original", options);
    require(next != batch[0].local_message_id && next != batch[1].local_message_id,
        "Rollback reused an original local identity");
    store.fail_pending_message(peer, next, "Owned failure");
    require(!store.rollback_pending_text_send_batch({*store.pending_text_send(peer, next)}),
        "Unsubmitted rollback removed a failed retryable operation");
    std::cout << "independent batch admission/rollback/shared views/drafts/cache/original IDs passed\n";
}

void media_outbox_checks() {
    auto store = owned_store();
    backend::MessageSendOptions options{"msg_1", true, 4102444800000LL};
    options.media_clear_draft = false;
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 8, "**"});
    const auto local = store.add_pending_attachment_send(peer, "Original caption", "owned.bin",
        "application/octet-stream", 17, options, formatting);
    const auto intent = store.pending_attachment_send(peer, local);
    require(intent && intent->body_key == intent->request_id && !intent->request_id.empty()
        && intent->options == options && !store.pending_text_send(peer, local), "Typed original media intent lost");
    const auto empty = store.add_pending_attachment_send(peer, "", "empty-caption.bin", "application/octet-stream", 1);
    require(store.pending_attachment_send(peer, empty).has_value(), "Empty media caption refused");
    const auto text = store.add_pending_text_send(peer, "Independent text");
    require(store.pending_text_send(peer, text)->request_id != intent->request_id,
        "Shared operation-key generator reused a media key");
    options.media_clear_draft = true;
    require(store.add_pending_attachment_send(peer, "", "bad.bin", "application/octet-stream", 1, options).empty(),
        "Reliable draft clearing accepted");
    auto restored = owned_store();
    const auto encoded = snapshot(store);
    std::istringstream input(encoded);
    require(restored.load_from_stream(input), "Media cache restore failed");
    const auto recovered = restored.pending_attachment_send(peer, local);
    require(recovered && recovered->request_id == intent->request_id && recovered->text == intent->text
        && recovered->body_key == intent->body_key && recovered->options == intent->options
        && recovered->filename == intent->filename && !recovered->formatting.empty(), "Immutable media cache changed");
    require(restored.retry_pending_attachment_send(peer, local).has_value()
        && !restored.retry_pending_attachment_send(peer, local), "Double media Retry admitted");
    auto ack = acknowledgement(*intent);
    restored.resolve_pending_message(peer, local, ack);
    require(restored.pending_attachment_send(peer, local).has_value(), "Non-media ACK retired a media body");
    ack.attachment_id = "att_owned";
    ack.filename = intent->filename;
    ack.mime_type = intent->mime_type;
    ack.size_bytes = intent->size_bytes;
    restored.resolve_pending_message(peer, local, ack);
    require(!restored.pending_attachment_send(peer, local) && message_count(restored, local) == 0
        && message_count(restored, ack.message_id) == 1, "Media canonical settlement duplicated or retained metadata");
    restored.resolve_pending_message(peer, local, ack);
    require(message_count(restored, ack.message_id) == 1, "Late media ACK recreated a row");
    store.apply_message_deleted(peer, local);
    require(!store.pending_attachment_send(peer, local), "Deleted media retained a retry body reference");
    const auto original = snapshot(restored);
    for (const auto& replacement : {std::string("wrong-key"), std::string("../escape")}) {
        auto invalid = encoded;
        const auto marker = std::string("\"send_body_key\":\"") + intent->body_key + "\"";
        const auto at = invalid.find(marker);
        require(at != std::string::npos, "Owned media cache marker absent");
        invalid.replace(at, marker.size(), "\"send_body_key\":\"" + replacement + "\"");
        std::istringstream corrupt(invalid);
        require(!restored.load_from_stream(corrupt) && snapshot(restored) == original,
            "Invalid media binding changed the existing store");
    }
}

void cache_load_atomicity() {
    const std::string prefix =
        R"({"version":2,"account_scope":"owned-text-outbox","current_user_id":"u_alice","selected_conversation_id":"conv_alice_bob","conversations":[{"conversation_id":"conv_alice_bob",)";
    const std::string invalid =
        R"({"message_id":"local_50","sender_user_id":"u_alice","text":"Late invalid intent","delivery_state":"failed","send_request_id":"_invalid"})";
    backend::MessageResult target;
    target.ok = true;
    target.message_id = "msg_survive";
    target.conversation_id = peer;
    target.sender_user_id = "u_bob";
    target.text = "Keep authoritative body";
    for (bool deleted_row : {false, true}) {
        auto live = owned_store();
        live.apply_sent_message(peer, target);
        const auto local = live.add_pending_message(peer, "Keep existing local state");
        live.apply_message_deleted(peer, "local_77");
        live.set_selected_conversation(peer);
        live.set_selected_read_active(false);
        const auto before = snapshot(live);
        auto baseline = live;
        const auto* original_peer = live.selected_conversation();
        const auto payload =
            prefix +
            (deleted_row ? R"("deleted_message_ids":[],"messages":[{"message_id":"msg_survive","deleted":true},)"
                         : R"("deleted_message_ids":["msg_survive"],"messages":[)") +
            invalid + "]}]}";
        std::istringstream input(payload);
        std::string error;
        require(!live.load_from_stream(input, &error) && error == "invalid_text_send_intent",
                "Malformed tombstone fixture did not reach late intent rejection");
        require(snapshot(live) == before, "Rejected cache leaked deletion markers into current model");
        require(live.account_scope() == "owned-text-outbox" && live.current_user_id() == "u_alice" &&
                    live.selected_conversation_id() == peer && !live.selected_read_active() &&
                    live.selected_conversation() == original_peer && message_count(live, local) == 1,
                "Rejected cache changed identity/read/selection/borrowed data");
        const auto replace_fixture = [](std::string value, const std::string& from, const std::string& to) {
            const auto found = value.find(from);
            require(found != value.npos, "Cache boundary fixture source absent");
            value.replace(found, from.size(), to);
            return value;
        };
        auto duplicate = replace_fixture(payload, "_invalid", "owned_duplicate");
        const auto row = replace_fixture(invalid, "_invalid", "owned_duplicate");
        const auto second = replace_fixture(row, "local_50", "local_51");
        duplicate = replace_fixture(duplicate, row, row + "," + second);
        auto foreign = replace_fixture(payload, "_invalid", "owned_foreign");
        foreign = replace_fixture(foreign, R"("sender_user_id":"u_alice")", R"("sender_user_id":"u_bob")");
        const auto bad_period = replace_fixture(payload, R"("send_request_id":"_invalid")",
                                                R"("send_request_id":"owned_repeat","schedule_repeat_period":"bad")");
        for (const auto& [bytes, expected_error] : std::vector<std::pair<std::string, std::string>>{
                 {duplicate, "invalid_text_send_intent"},
                 {foreign, "invalid_text_send_intent"},
                 {bad_period, "invalid_schedule_repeat_period"},
                 {replace_fixture(payload, "owned-text-outbox", "foreign-text-outbox"), "cache_scope_mismatch"},
                 {payload.substr(0, payload.size() - 1), "invalid_json"}}) {
            std::istringstream rejected(bytes);
            error.clear();
            require(!live.load_from_stream(rejected, &error) && error == expected_error && snapshot(live) == before,
                    "Cache boundary rejection changed the complete published state");
            require(live.selected_conversation() == original_peer && !live.selected_read_active(),
                    "Cache boundary rejection invalidated borrowed data or reading state");
        }
        live.apply_sent_message(peer, target);
        const auto& restored = live.selected_conversation()->messages.front();
        require(!restored.deleted && restored.text == target.text,
                "Rejected cache suppressed a later authoritative same-ID message");
        require(live.add_pending_message(peer, "After rejection") ==
                    baseline.add_pending_message(peer, "After rejection"),
                "Rejected cache changed local ID allocation");
        auto accepted = payload;
        const std::string key = R"(,"send_request_id":"_invalid")";
        const auto position = accepted.find(key);
        require(position != accepted.npos, "Invalid fixture operation key absent");
        accepted.erase(position, key.size());
        std::istringstream valid(accepted);
        require(live.load_from_stream(valid) && !live.selected_read_active(),
                "Valid legacy cache failed or changed read state");
        live.apply_sent_message(peer, target);
        const auto deleted =
            std::find_if(live.selected_conversation()->messages.begin(), live.selected_conversation()->messages.end(),
                         [&](const auto& message) { return message.message_id == target.message_id; });
        require(deleted != live.selected_conversation()->messages.end() && deleted->deleted && deleted->text.empty(),
                "Accepted cache lost deletion/no-resurrection semantics");
        require(live.add_pending_message(peer, "After accepted allocator recovery") == "local_78",
                "Accepted cache lost previous deletion IDs or allocator recovery");
    }
    std::cout << "cache rejection preserves complete model and accepted tombstones/allocator/read state\n";
}
void unit_checks() {
    auto store = owned_store();
    backend::MessageSendOptions options{"msg_reply", true, 123456789, 86400};
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 5, "**"});
    const auto local = store.add_pending_text_send(peer, process_text, options, formatting);
    const auto original = store.pending_text_send(peer, local);
    require(original.has_value() && backend::valid_text_send_request_id(original->request_id), "New intent absent");
    const auto distinct = store.add_pending_text_send(peer, process_text, options, formatting);
    require(store.pending_text_send(peer, distinct)->request_id != original->request_id,
            "Identical new sends collapsed");
    require(!store.retry_pending_text_send(peer, local), "In-flight intent was retried");
    const auto encoded = snapshot(store);
    auto restored = owned_store();
    std::istringstream input(encoded);
    require(restored.load_from_stream(input), "Original intent did not reload");
    const auto recovered = restored.retry_pending_text_send(peer, local);
    require(recovered && recovered->request_id == original->request_id && recovered->text == process_text &&
                recovered->options == options && recovered->formatting.spans.size() == 1 &&
                recovered->formatting.spans[0].tags == "**",
            "Reload changed original send metadata");
    require(!restored.retry_pending_text_send(peer, local), "Repeated retry transition accepted");
    backend::ScheduledMessagesResult queue;
    queue.ok = true;
    queue.conversation_id = peer;
    restored.apply_scheduled_snapshot(queue);
    require(restored.pending_text_send(peer, local).has_value(), "Scheduled list dropped uncertain local operation");
    const auto expected = acknowledgement(*recovered);
    for (int variant = 0; variant < 5; ++variant) {
        auto bad = expected;
        if (variant == 0) {
            bad.request_id = "wrong";
        }
        if (variant == 1) {
            bad.sender_user_id = "u_bob";
        }
        if (variant == 2) {
            bad.conversation_id = "other";
        }
        if (variant == 3) {
            bad.message_id.clear();
        }
        if (variant == 4) {
            bad.ok = false;
        }
        restored.resolve_pending_message(peer, local, bad);
        require(restored.pending_text_send(peer, local).has_value(), "Foreign or failed ACK consumed intent");
    }
    restored.apply_sent_message(peer, expected);
    restored.resolve_pending_message(peer, local, expected);
    require(message_count(restored, expected.message_id) == 1 && message_count(restored, local) == 0,
            "Sync-first keyed ACK duplicated message");
    restored.resolve_pending_message(peer, local, expected);
    require(message_count(restored, expected.message_id) == 1, "Repeated keyed ACK recreated local row");
    auto ordering = owned_store();
    const auto older_local = ordering.add_pending_text_send(peer, "Old original intent");
    auto old_ack = acknowledgement(*ordering.pending_text_send(peer, older_local));
    old_ack.replayed = true;
    old_ack.text = "Current edited text";
    ordering.apply_sent_message(peer, old_ack);
    ordering.apply_message_edited(peer, old_ack.message_id, old_ack.text);
    auto newer = old_ack;
    newer.message_id = "msg_newer";
    newer.replayed = false;
    newer.request_id.clear();
    newer.text = "Newer authoritative message";
    ordering.apply_sent_message(peer, newer);
    ordering.resolve_pending_message(peer, older_local, old_ack);
    require(ordering.conversation_view().front().last_message_id == newer.message_id,
            "Older replay overwrote authoritative latest-message fact");
    bool edited_marker = false;
    for (const auto& value : ordering.conversation_view().front().messages) {
        if (value.message_id == old_ack.message_id) {
            edited_marker = value.edited;
        }
    }
    require(edited_marker, "Replay removed existing authoritative edited marker");
    const auto legacy = restored.add_pending_message(peer, "Legacy pending");
    restored.fail_pending_message(peer, legacy, "Owned failure");
    require(!restored.pending_text_send(peer, legacy) && !restored.retry_pending_text_send(peer, legacy),
            "Legacy pending received a guessed operation key");
    const auto attachment = restored.add_pending_attachment_message(peer, "Caption", "file.txt", "text/plain", 4);
    restored.fail_pending_message(peer, attachment, "Owned failure");
    require(!restored.retry_pending_text_send(peer, attachment), "Attachment entered text retry");
    auto legacy_ack = expected;
    legacy_ack.request_id.clear();
    legacy_ack.message_id = "msg_legacy_order";
    restored.apply_sent_message(peer, legacy_ack);
    restored.resolve_pending_message(peer, legacy, legacy_ack);
    require(message_count(restored, legacy_ack.message_id) == 1, "Original legacy ordering fixture still duplicates");
    auto removed = owned_store();
    const auto removed_id = removed.add_pending_text_send(peer, "Local cleared operation");
    const auto removed_intent = removed.pending_text_send(peer, removed_id);
    removed.apply_message_deleted(peer, removed_id);
    removed.resolve_pending_message(peer, removed_id, acknowledgement(*removed_intent));
    require(!removed.pending_text_send(peer, removed_id) && message_count(removed, "msg_owned_text") == 0,
            "Removed pending operation was resurrected by late ACK");
    auto deleted_reload = owned_store();
    std::istringstream deleted_input(snapshot(removed));
    require(deleted_reload.load_from_stream(deleted_input), "Deleted pending left an invalid cache key");
    removed.set_current_user("u_bob");
    removed.fail_pending_message(peer, removed_id, "Late failure after account/removal");
    require(removed.conversations().empty(), "Late failure recreated a removed peer");
    removed.resolve_pending_message(peer, removed_id, acknowledgement(*removed_intent));
    require(message_count(removed, "msg_owned_text") == 0 && removed.conversations().empty(),
            "Late ACK entered another account");
    for (const auto& replacement : {std::string("_bad"), std::string(129, 'x')}) {
        auto corrupted = encoded;
        const auto position = corrupted.find(original->request_id);
        require(position != corrupted.npos, "Expected operation absent from fixture");
        corrupted.replace(position, original->request_id.size(), replacement);
        auto safe = owned_store();
        const auto kept = safe.add_pending_message(peer, "Keep existing model");
        std::istringstream invalid(corrupted);
        std::string error;
        require(!safe.load_from_stream(invalid, &error) && error == "invalid_text_send_intent" &&
                    message_count(safe, kept) == 1,
                "Invalid cache replaced current model");
    }
    auto duplicate = encoded;
    const auto second_key = store.pending_text_send(peer, distinct)->request_id;
    duplicate.replace(duplicate.find(second_key), second_key.size(), original->request_id);
    std::istringstream duplicate_input(duplicate);
    auto safe = owned_store();
    require(!safe.load_from_stream(duplicate_input), "Duplicate operation IDs accepted from cache");
    auto foreign = owned_store();
    foreign.set_current_user("u_bob");
    std::istringstream foreign_input(encoded);
    require(!foreign.load_from_stream(foreign_input), "Foreign keyed cache owner accepted");
    backend::MessageSendOptions invalid_options;
    invalid_options.scheduled_at_ms = -1;
    require(store.add_pending_text_send(peer, "Invalid", invalid_options).empty(), "Invalid options created intent");
    std::ostringstream failed;
    failed.setstate(std::ios::badbit);
    require(!store.save_to_stream(failed), "Failed durable write reported success");
    std::cout << "portable text outbox ownership/intent/retry/cache/ACK/order/legacy/deletion boundaries passed\n";
}

void process_flow(const std::string& host, unsigned short port, const std::string& phase, const std::string& cache,
                  const std::string& credentials) {
    ControlPlaneClient client;
    client.set_timeout_ms(1500);
    require(client.connect(host, port), "Core process connection failed");
    auto store = owned_store();
    if (phase == "first" || phase == "first-scheduled") {
        const auto login = client.login("alice", "alice_pw", "owned-core-text-outbox");
        require(login.ok, "Core process login failed");
        const auto reply = client.send_message(peer, "Owned durable reply target");
        require(reply.ok, "Owned reply target unavailable");
        backend::MessageSendOptions options{reply.message_id, true, 0};
        if (phase == "first-scheduled") {
            options.scheduled_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count() +
                                      3600000;
        }
        backend::TextFormatting formatting;
        formatting.spans.push_back({0, 5, "**"});
        const auto local = store.add_pending_text_send(peer, process_text, options, formatting);
        const auto intent = store.pending_text_send(peer, local);
        require(intent && store.save_to_file(cache), "Original intent not durable before network send");
        std::ofstream secret(credentials, std::ios::trunc);
        secret << login.session_id << '\n' << login.user_id << '\n' << local << '\n';
        secret.close();
        require(secret.good(), "Owned recovery credential write failed");
        const auto sent =
            client.send_text_once(peer, intent->text, intent->request_id, intent->options, intent->formatting);
        require(!sent.ok && sent.error_code == "transport_error", "Committed response-loss fixture not exercised");
        store.fail_pending_message(peer, local, sent.error_code);
        require(store.save_to_file(cache), "Failed pending intent not saved");
    } else {
        require(phase == "recover", "Unknown Core phase");
        std::ifstream secret(credentials);
        std::string session, actor, local;
        require(static_cast<bool>(std::getline(secret, session)) && static_cast<bool>(std::getline(secret, actor)) &&
                    static_cast<bool>(std::getline(secret, local)),
                "Owned recovery fixture missing");
        require(client.resume_session(session, actor).ok && store.load_from_file(cache), "Core recovery failed");
        const auto intent = store.retry_pending_text_send(peer, local);
        require(intent.has_value(), "Restored failed text is not retryable");
        const auto sent =
            client.send_text_once(peer, intent->text, intent->request_id, intent->options, intent->formatting);
        require(sent.ok && sent.replayed && sent.silent &&
                    sent.reply_to_message_id == intent->options.reply_to_message_id &&
                    sent.scheduled_at_ms == intent->options.scheduled_at_ms && !sent.formatting.empty(),
                "Recovered original intent did not replay authoritative operation");
        const auto sync = client.conversation_sync();
        require(sync.ok, "Core recovery sync failed");
        store.apply_sync(sync);
        store.resolve_pending_message(peer, local, sent);
        require(message_count(store, sent.message_id) == 1 && message_count(store, local) == 0 &&
                    !store.pending_text_send(peer, local),
                "Recovered sync/ACK left duplicate outbox message");
        require(store.save_to_file(cache), "Resolved model not durable");
    }
    client.disconnect();
    std::cout << "actual Qt-free persistent text outbox process flow passed\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        independent_batch_checks();
        media_outbox_checks();
        cache_load_atomicity();
        unit_checks();
        if (argc != 1) {
            require(argc == 6, "Expected host port phase cache credentials");
            process_flow(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), argv[3], argv[4], argv[5]);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
