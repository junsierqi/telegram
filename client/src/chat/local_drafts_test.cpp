#include "chat/chat_store.h"

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;

namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

chat::ChatStore fixture() {
    chat::ChatStore store;
    store.set_account_scope("owned-local-drafts");
    store.set_current_user("alice");
    store.ensure_local_conversation("private", "Private", {"alice"});
    return store;
}

std::string encode(const chat::ChatStore& store) {
    std::ostringstream output;
    require(store.save_to_stream(output), "Local draft snapshot save failed");
    return output.str();
}

void replace(std::string& text, const std::string& before, const std::string& after) {
    const auto position = text.find(before);
    require(position != std::string::npos, "Malformed snapshot fixture target missing");
    text.replace(position, before.size(), after);
}

void versions_and_sharing() {
    auto store = fixture();
    auto view = store.fork_view();
    backend::ConversationDraft draft{"private", "first", "reply-id", 123, {}};
    draft.formatting.spans.push_back({0, 5, "**"});
    const auto first = store.stage_local_draft(draft);
    require(first != 0 && view.local_draft("private")->revision == first,
            "Shared view did not observe the canonical intent");
    draft.updated_at_ms = 999;
    require(view.stage_local_draft(draft) == first, "Clock-only change created another intent");
    draft.text = "newer";
    const auto second = view.stage_local_draft(draft);
    require(second > first && !store.acknowledge_local_draft("private", first)
                && store.has_dirty_local_drafts(), "Old ACK consumed newer input");
    require(store.acknowledge_local_draft("private", second) && !view.has_dirty_local_drafts(),
            "Exact ACK did not settle shared intent");
    auto cloud = draft;
    cloud.text = "remote change";
    store.merge_cloud_drafts({cloud});
    require(store.local_draft("private")->draft.text == cloud.text && !store.has_dirty_local_drafts(),
            "Accepted cloud did not replace the clean canonical draft");
    const auto edited_back = store.stage_local_draft(draft);
    require(edited_back > second && store.has_dirty_local_drafts(),
            "Editing back to a previously confirmed body reused a clean obsolete revision");
    store.merge_cloud_drafts({cloud});
    require(store.local_draft("private")->draft.text == draft.text && store.has_dirty_local_drafts(),
            "Older cloud replaced unconfirmed local input");
    auto copy = store;
    draft.text.clear();
    draft.reply_to_message_id.clear();
    draft.formatting = {};
    const auto clear = store.stage_local_draft(draft);
    require(clear > edited_back && store.local_draft("private")->draft.text.empty()
                && store.local_draft("private")->dirty && copy.local_draft("private")->draft.text == "newer",
            "Clear tombstone was lost or a value snapshot shared mutable data");
    backend::SyncResult sync;
    sync.ok = true;
    store.apply_sync(sync);
    require(store.local_draft("private") && store.local_draft("private")->revision == clear,
            "Same-account full sync discarded an unsaved clear");
    store.clear();
    store.set_current_user("alice");
    draft.text = "recreated";
    const auto recreated = store.stage_local_draft(draft);
    require(recreated > clear && !store.acknowledge_local_draft("private", clear),
            "Clear/recreate allowed a revision ABA");
    store.set_current_user("bob");
    require(store.local_drafts().empty(), "User replacement retained another user's local intent");
    (void)store.stage_local_draft(draft);
    store.set_account_scope("another-service");
    require(store.local_drafts().empty(), "Service scope replacement retained local intent");
}

void codec_and_rollback() {
    auto store = fixture();
    backend::ConversationDraft draft{"private", "rich text", "reply-id", 0, {}};
    draft.formatting.spans.push_back({0, 4, "**"});
    draft.formatting.blocks.push_back({0, 9, "blockquote", 3});
    const auto revision = store.stage_local_draft(draft);
    (void)store.stage_local_draft({"empty", "", "", 0, {}});
    auto bytes = encode(store);
    auto decoded = fixture();
    std::istringstream input(bytes);
    require(decoded.load_from_stream(input), "Versioned local draft snapshot could not load");
    const auto* rich = decoded.local_draft("private");
    require(rich && rich->revision == revision && rich->dirty && rich->draft.text == "rich text"
                && rich->draft.reply_to_message_id == "reply-id"
                && rich->draft.formatting.spans.size() == 1 && rich->draft.formatting.blocks.size() == 1
                && decoded.local_draft("empty")->draft.text.empty()
                && decoded.local_draft("empty")->dirty,
            "Snapshot changed rich Reply data or discarded the empty tombstone");
    for (const auto& mutation : {
            std::pair<std::string, std::string>{"\"dirty\":true", "\"dirty\":\"true\""},
            {"\"version\":1,\"revision\"", "\"version\":2,\"revision\""},
            {"\"revision\":\"2\"", "\"revision\":\"0\""},
            {"\"revision\":\"2\"", "\"revision\":\"18446744073709551616\""},
            {"\"length\":4", "\"length\":-1"},
            {"\"reply_to_message_id\":\"reply-id\"", "\"reply_to_message_id\":false"}}) {
        auto malformed = bytes;
        replace(malformed, mutation.first, mutation.second);
        const auto before = encode(decoded);
        std::istringstream broken(malformed);
        std::string error;
        require(!decoded.load_from_stream(broken, &error) && error == "invalid_local_drafts"
                    && encode(decoded) == before,
                "Malformed draft snapshot partially replaced the published account model");
    }
    auto duplicate = bytes;
    const auto entries = duplicate.find("\"entries\":[") + std::string("\"entries\":[").size();
    const auto end = duplicate.find("},{", entries) + 1;
    duplicate.insert(end, "," + duplicate.substr(entries, end - entries));
    std::istringstream repeated(duplicate);
    require(!decoded.load_from_stream(repeated), "Duplicate local peer was silently accepted");
    auto foreign = fixture();
    foreign.set_account_scope("foreign");
    std::istringstream cross_scope(bytes);
    require(!foreign.load_from_stream(cross_scope), "Foreign-service local draft was loaded");
    auto legacy = bytes;
    const auto begin = legacy.find(",\"local_drafts\":");
    legacy.erase(begin, legacy.find(",\"conversations\":", begin) - begin);
    std::istringstream old(legacy);
    require(decoded.load_from_stream(old) && decoded.local_drafts().empty(),
            "Compatible legacy snapshot retained an unrelated local draft");
}
void empty_reply_and_cancel() {
    for (const auto& text : {std::string(), std::string(" \n ")}) {
        auto store = fixture();
        auto view = store.fork_view();
        backend::ConversationDraft reply{"private", text, "reply-id", 0, {}};
        const auto reply_revision = store.stage_local_draft(reply);
        auto decoded = fixture();
        std::istringstream input(encode(store));
        require(decoded.load_from_stream(input), "Empty Reply snapshot did not load");
        const auto* local = decoded.local_draft("private");
        require(local && local->draft.text == text && local->draft.reply_to_message_id == "reply-id"
                    && local->revision == reply_revision && local->dirty,
                "Empty Reply text or target changed in the local codec");
        reply.reply_to_message_id.clear();
        const auto cancel_revision = view.stage_local_draft(reply);
        require(cancel_revision > reply_revision && !store.acknowledge_local_draft("private", reply_revision)
                    && store.local_draft("private")->dirty
                    && store.local_draft("private")->draft.reply_to_message_id.empty(),
                "Old Reply ACK consumed the newer cancellation intent");
        store.merge_cloud_drafts({{"private", text, "reply-id", 0, {}}});
        require(store.local_draft("private")->draft.reply_to_message_id.empty(),
                "Old cloud Reply resurrected a cancelled target");
        require(store.acknowledge_local_draft("private", cancel_revision), "Cancel revision did not settle");
        store.merge_cloud_drafts({});
        require(store.local_draft("private")->draft.text.empty()
                    && store.local_draft("private")->draft.reply_to_message_id.empty(),
                "Accepted cloud clear retained blank Reply contents");
    }
}

chat::PendingTextSend pending_reply(chat::ChatStore& store) {
    backend::ConversationDraft draft{"private", "Bound Reply", "reply-id", 0, {}};
    draft.formatting.spans.push_back({0, 5, "**"});
    (void)store.stage_local_draft(draft);
    const auto id = store.add_pending_text_send("private", draft.text, {"reply-id"}, draft.formatting);
    const auto pending = store.pending_text_send("private", id);
    require(bool(pending), "Reliable Reply fixture did not produce an original request");
    return *pending;
}

backend::MessageResult acknowledged(const chat::PendingTextSend& pending) {
    backend::MessageResult result;
    result.ok = true;
    result.message_id = "authoritative-reply";
    result.conversation_id = pending.conversation_id;
    result.sender_user_id = pending.sender_user_id;
    result.request_id = pending.request_id;
    result.text = pending.text;
    result.reply_to_message_id = pending.options.reply_to_message_id;
    result.formatting = pending.formatting;
    return result;
}

void bound_send_recovery() {
    auto store = fixture();
    const auto pending = pending_reply(store);
    const auto revision = store.local_draft("private")->revision;
    auto forged = pending;
    forged.text = "Another payload";
    require(!store.link_local_draft_send(forged, revision)
                && !store.link_local_draft_send(pending, revision + 1),
            "Binding trusted a foreign payload or revision");
    require(store.link_local_draft_send(pending, revision), "Exact original Reply could not bind");
    auto decoded = fixture();
    std::istringstream input(encode(store));
    require(decoded.load_from_stream(input), "Bound draft/outbox snapshot could not restore");
    require(decoded.local_draft("private")->submitted_request_id == pending.request_id,
            "Cold snapshot lost the explicit original-request binding");
    decoded.fail_pending_message("private", pending.local_message_id, "network_error");
    const auto retry = decoded.retry_pending_text_send("private", pending.local_message_id);
    require(retry && retry->request_id == pending.request_id, "Cold retry changed the original request");
    auto invalid = acknowledged(*retry);
    invalid.sender_user_id = "foreign";
    decoded.resolve_pending_message("private", retry->local_message_id, invalid);
    require(decoded.local_draft("private")->revision == revision, "Foreign ACK consumed the bound input");
    invalid = acknowledged(*retry);
    invalid.request_id[0] = invalid.request_id[0] == '0' ? '1' : '0';
    decoded.resolve_pending_message("private", retry->local_message_id, invalid);
    require(decoded.local_draft("private")->revision == revision, "Wrong request ACK consumed the bound input");
    invalid = acknowledged(*retry);
    invalid.ok = false;
    decoded.resolve_pending_message("private", retry->local_message_id, invalid);
    require(decoded.local_draft("private")->revision == revision, "Failed ACK consumed the bound input");
    const auto result = acknowledged(*retry);
    decoded.apply_sent_message("private", result);
    decoded.resolve_pending_message("private", retry->local_message_id, result);
    const auto* clear = decoded.local_draft("private");
    require(clear->revision > revision && clear->draft.text.empty() && clear->draft.reply_to_message_id.empty()
                && clear->submitted_request_id.empty() && clear->dirty
                && decoded.conversation_view().front().messages.size() == 1,
            "Push-before-ACK/cold retry duplicated the message or failed to stage its dirty clear");
    const auto newer = decoded.stage_local_draft({"private", pending.text, "reply-id", 0, pending.formatting});
    decoded.resolve_pending_message("private", retry->local_message_id, result);
    require(decoded.local_draft("private")->revision == newer
                && decoded.local_draft("private")->draft.text == pending.text,
            "Repeated old ACK consumed a new input");
}

void bound_send_counterexamples() {
    for (const auto& change : {std::string("newer"), std::string("aba"), std::string("deleted")}) {
        auto store = fixture();
        const auto pending = pending_reply(store);
        const auto revision = store.local_draft("private")->revision;
        require(store.link_local_draft_send(pending, revision), "Counterexample could not bind");
        if (change == "deleted") {
            store.apply_message_deleted("private", pending.local_message_id);
        } else {
            (void)store.stage_local_draft({"private", "B", "reply-id", 0, {}});
            if (change == "aba") {
                (void)store.stage_local_draft({"private", pending.text, "reply-id", 0, pending.formatting});
            }
        }
        const auto before = *store.local_draft("private");
        store.resolve_pending_message("private", pending.local_message_id, acknowledged(pending));
        require(store.local_draft("private")->revision == before.revision
                    && store.local_draft("private")->draft.text == before.draft.text,
                "Deleted pending or a newer/A-to-B-to-A input granted late consumption");
    }
    auto ordinary = fixture();
    const auto unbound = pending_reply(ordinary);
    ordinary.resolve_pending_message("private", unbound.local_message_id, acknowledged(unbound));
    require(ordinary.local_draft("private")->draft.text == unbound.text,
            "Unbound primary/inline intent inferred consume permission from matching contents");
    auto scheduled = fixture();
    (void)scheduled.stage_local_draft({"private", "scheduled", "", 0, {}});
    const auto id = scheduled.add_pending_text_send("private", "scheduled", {"", false, 1000, 86400});
    const auto intent = scheduled.pending_text_send("private", id);
    require(intent && !scheduled.link_local_draft_send(*intent, scheduled.local_draft("private")->revision),
            "A scheduled intent acquired ordinary input consumption rights");
}

void bound_send_codec() {
    auto store = fixture();
    const auto pending = pending_reply(store);
    require(store.link_local_draft_send(pending, store.local_draft("private")->revision), "Codec fixture could not bind");
    const auto bytes = encode(store);
    const auto field = ",\"submitted_request_id\":\"" + pending.request_id + "\"";
    auto legacy = bytes;
    const auto position = legacy.find(field);
    require(position != std::string::npos, "Optional binding field was not serialized");
    legacy.erase(position, field.size());
    auto decoded = fixture();
    std::istringstream old(legacy);
    require(decoded.load_from_stream(old) && decoded.local_draft("private")->submitted_request_id.empty(),
            "Legacy cache inferred a binding");
    decoded.resolve_pending_message("private", pending.local_message_id, acknowledged(pending));
    require(decoded.local_draft("private")->draft.text == pending.text, "Legacy ACK consumed an unbound draft");
    for (const auto& value : {std::string("false"), std::string("\"invalid request\"")}) {
        auto malformed = bytes;
        replace(malformed, field, ",\"submitted_request_id\":" + value);
        const auto before = encode(decoded);
        std::istringstream invalid(malformed);
        require(!decoded.load_from_stream(invalid) && encode(decoded) == before,
                "Malformed binding partially changed the published model");
    }
    auto opaque = bytes;
    replace(opaque, field, ",\"submitted_request_id\":\"valid_opaque_label\"");
    std::istringstream unmatched(opaque);
    require(decoded.load_from_stream(unmatched)
                && decoded.local_draft("private")->submitted_request_id.empty()
                && decoded.local_draft("private")->draft.text == pending.text,
            "A valid opaque but unmatched request label granted rights or discarded input");
    auto orphan = bytes;
    auto other = pending.request_id;
    other[0] = other[0] == '0' ? '1' : '0';
    replace(orphan, "\"send_request_id\":\"" + pending.request_id + "\"",
            "\"send_request_id\":\"" + other + "\"");
    std::istringstream dangling(orphan);
    require(decoded.load_from_stream(dangling)
                && decoded.local_draft("private")->submitted_request_id.empty()
                && decoded.local_draft("private")->draft.text == pending.text
                && decoded.pending_text_send("private", pending.local_message_id)->request_id == other,
            "Orphan binding lost input/outbox data or retained consume authority");
}

void clean_bound_cloud_recovery() {
    for (const bool normalized : {false, true}) {
        for (const auto& cloud_case : {std::string("absent"), std::string("new-body"),
                std::string("reply-only"), std::string("same")}) {
            auto store = fixture();
            backend::ConversationDraft source{"private", normalized ? "**A**" : "A", "reply-id", 0, {}};
            const auto revision = store.stage_local_draft(source);
            require(store.acknowledge_local_draft("private", revision), "Clean pending fixture could not acknowledge");
            backend::TextFormatting formatting;
            if (normalized) {
                formatting.spans.push_back({0, 1, "**"});
            }
            const auto id = store.add_pending_text_send("private", "A", {"reply-id"}, formatting);
            const auto pending = store.pending_text_send("private", id);
            require(pending && store.link_local_draft_send(*pending, revision, source),
                    "Clean pending fixture could not bind its explicit original input");
            std::vector<backend::ConversationDraft> cloud;
            if (cloud_case == "new-body") {
                cloud.push_back({"private", "Cloud input", "", 0, {}});
            } else if (cloud_case == "reply-only") {
                cloud.push_back({"private", "", "new-reply-target", 0, {}});
            } else if (cloud_case == "same") {
                cloud.push_back(source);
            }
            auto decoded = fixture();
            std::istringstream input(encode(store));
            require(decoded.load_from_stream(input), "Clean bound cache could not load");
            decoded.merge_cloud_drafts(cloud);
            const auto* local = decoded.local_draft("private");
            const bool replaced = cloud_case == "new-body" || cloud_case == "reply-only";
            if (replaced) {
                require(local && local->revision > revision && !local->dirty
                            && local->draft.text == cloud.front().text
                            && local->draft.reply_to_message_id == cloud.front().reply_to_message_id
                            && local->submitted_request_id.empty(),
                        "Accepted clean cloud replacement retained old send authority");
            } else {
                require(local && local->revision == revision && !local->dirty && local->draft.text == source.text
                            && local->submitted_request_id == pending->request_id,
                        "Cloud reconciliation discarded an unresolved clean bound operation");
            }
            std::istringstream reconciled(encode(decoded));
            require(decoded.load_from_stream(reconciled), "Reconciled pending cache could not load");
            const auto current_revision = decoded.local_draft("private")->revision;
            const auto retry = decoded.retry_pending_text_send("private", id);
            require(retry && retry->request_id == pending->request_id, "Reconciled retry changed its original request");
            decoded.resolve_pending_message("private", id, acknowledged(*retry));
            local = decoded.local_draft("private");
            require(local && local->submitted_request_id.empty()
                        && (replaced ? local->revision == current_revision && !local->dirty
                                && local->draft.text == cloud.front().text
                                && local->draft.reply_to_message_id == cloud.front().reply_to_message_id
                            : local->revision > current_revision && local->draft.text.empty() && local->dirty),
                    "Old pending completion consumed accepted cloud input or failed to clear its own input");

            auto orphan = store;
            orphan.apply_message_deleted("private", id);
            orphan.merge_cloud_drafts(cloud);
            const auto cloud_text = cloud.empty() ? std::string() : cloud.front().text;
            const auto cloud_reply = cloud.empty() ? std::string() : cloud.front().reply_to_message_id;
            require(orphan.local_draft("private")->draft.text == cloud_text
                        && orphan.local_draft("private")->draft.reply_to_message_id == cloud_reply
                        && orphan.local_draft("private")->submitted_request_id.empty(),
                    "Deleted pending binding blocked ordinary cloud reconciliation");

            (void)store.stage_local_draft({"private", "B", "reply-id", 0, {}});
            const auto newer = store.stage_local_draft(source);
            require(store.acknowledge_local_draft("private", newer), "New ABA fixture could not acknowledge");
            store.merge_cloud_drafts(cloud);
            require(store.local_draft("private")->draft.text == cloud_text
                        && store.local_draft("private")->draft.reply_to_message_id == cloud_reply
                        && store.local_draft("private")->submitted_request_id.empty(),
                    "An old pending request reacquired rights over a newer clean ABA input");
        }
    }
}

void preserving_send_recovery() {
    auto store = fixture();
    backend::ConversationDraft primary{"private", "Primary retained input", "primary-reply", 0, {}};
    primary.formatting.spans.push_back({0, 7, "**"});
    const auto revision = store.stage_local_draft(primary);
    require(store.acknowledge_local_draft("private", revision), "Primary preserve fixture did not confirm");
    const auto id = store.add_pending_text_send("private", "Independent Archive message", {"archive-reply"});
    const auto pending = store.pending_text_send("private", id);
    require(pending && !store.link_local_draft_send(*pending, revision, {}, true)
                && !store.link_local_draft_send(*pending, revision + 1, primary, true),
            "Preservation inferred primary authority without an exact explicit input revision");
    auto forged = *pending;
    forged.text = "Different wire intent";
    require(!store.link_local_draft_send(forged, revision, primary, true),
            "Preservation accepted a forged pending operation");
    require(store.link_local_draft_send(*pending, revision, primary, true),
            "Explicit independent primary input could not receive non-consuming protection");

    auto decoded = fixture();
    std::istringstream input(encode(store));
    require(decoded.load_from_stream(input), "Preserving association could not cold restore");
    decoded.merge_cloud_drafts({});
    const auto* local = decoded.local_draft("private");
    require(local && local->revision == revision && !local->dirty && local->draft.text == primary.text
                && local->submitted_request_id == pending->request_id && local->submitted_preserves_draft,
            "Cloud absence consumed or invalidated the independent primary input");
    const auto retry = decoded.retry_pending_text_send("private", id);
    require(retry && retry->request_id == pending->request_id, "Preserving cold retry changed its request");
    auto wrong = acknowledged(*retry);
    wrong.sender_user_id = "foreign";
    decoded.resolve_pending_message("private", id, wrong);
    wrong = acknowledged(*retry);
    wrong.request_id = "another-request";
    decoded.resolve_pending_message("private", id, wrong);
    wrong = acknowledged(*retry);
    wrong.ok = false;
    decoded.resolve_pending_message("private", id, wrong);
    require(decoded.local_draft("private")->revision == revision
                && decoded.local_draft("private")->submitted_preserves_draft,
            "A wrong or failed ACK reasserted the independent primary input");
    const auto result = acknowledged(*retry);
    decoded.apply_sent_message("private", result);
    decoded.resolve_pending_message("private", id, result);
    local = decoded.local_draft("private");
    require(local && local->revision > revision && local->dirty && local->draft.text == primary.text
                && local->draft.reply_to_message_id == primary.reply_to_message_id
                && local->draft.formatting.spans.size() == primary.formatting.spans.size()
                && local->submitted_request_id.empty() && !local->submitted_preserves_draft
                && !decoded.acknowledge_local_draft("private", revision)
                && decoded.conversation_view().front().messages.size() == 1,
            "Preserve ACK cleared input, retained old rights or accepted an earlier draft acknowledgement");
    const auto reasserted = local->revision;
    decoded.resolve_pending_message("private", id, result);
    decoded.merge_cloud_drafts({});
    require(decoded.local_draft("private")->revision == reasserted
                && decoded.local_draft("private")->draft.text == primary.text,
            "Duplicate send ACK or cloud absence changed an unconfirmed reassertion");
    require(decoded.acknowledge_local_draft("private", reasserted), "Reassertion could not confirm");
    decoded.merge_cloud_drafts({});
    require(decoded.local_draft("private")->draft.text.empty(),
            "Completed preserving association permanently blocked a later authoritative cloud clear");

    for (const auto& change : {std::string("newer"), std::string("aba"), std::string("cancel"),
            std::string("cloud"), std::string("deleted")}) {
        auto changed = store;
        if (change == "cloud") {
            changed.merge_cloud_drafts({{"private", "Accepted cloud input", "", 0, {}}});
        } else if (change == "deleted") {
            changed.apply_message_deleted("private", id);
        } else {
            auto next = primary;
            if (change == "cancel") {
                next.reply_to_message_id.clear();
            } else {
                next.text = "Newer primary input";
            }
            (void)changed.stage_local_draft(next);
            if (change == "aba") {
                (void)changed.stage_local_draft(primary);
            }
        }
        const auto before = *changed.local_draft("private");
        changed.resolve_pending_message("private", id, acknowledged(*pending));
        require(changed.local_draft("private")->revision == before.revision
                    && changed.local_draft("private")->draft.text == before.draft.text
                    && changed.local_draft("private")->draft.reply_to_message_id == before.draft.reply_to_message_id,
                "An old preserve operation reasserted or consumed a newer/cancelled/deleted input");
    }
    auto retired = store;
    retired.set_account_scope("another-account");
    retired.set_current_user("bob");
    retired.ensure_local_conversation("private", "Other private", {"bob"});
    const auto next = retired.stage_local_draft({"private", "Other account input", "", 0, {}});
    retired.resolve_pending_message("private", id, acknowledged(*pending));
    require(retired.local_draft("private")->revision == next
                && retired.local_draft("private")->draft.text == "Other account input",
            "Retired preserving operation changed a new account's ordinary input");
}

void nonclearing_send_recovery() {
    for (const bool dirty : {false, true}) {
        auto store = fixture();
        backend::ConversationDraft primary{"private", "Retained rich input", "primary-reply", 123, {}};
        primary.formatting.spans.push_back({0, 8, "**"});
        const auto revision = store.stage_local_draft(primary);
        if (!dirty) {
            require(store.acknowledge_local_draft("private", revision), "Could not confirm nonclearing fixture");
        }
        backend::MessageSendOptions options;
        options.clear_draft = false;
        const auto id = store.add_pending_text_send("private", "Independent message", options);
        const auto pending = store.pending_text_send("private", id);
        require(pending && !pending->options.clear_draft
                    && !store.link_local_draft_send(*pending, revision, primary)
                    && store.link_local_draft_send(*pending, revision, primary, true),
                "Nonclearing operation acquired consuming authority or lost explicit preservation");
        const auto bytes = encode(store);
        auto decoded = fixture();
        std::istringstream input(bytes);
        require(decoded.load_from_stream(input), "Nonclearing original intent could not cold restore");
        const auto retry = decoded.retry_pending_text_send("private", id);
        require(retry && retry->request_id == pending->request_id && !retry->options.clear_draft,
                "Cold retry changed the original nonclearing policy");
        decoded.merge_cloud_drafts({primary});
        const auto before = *decoded.local_draft("private");
        auto wrong = acknowledged(*retry);
        wrong.request_id = "another-request";
        decoded.resolve_pending_message("private", id, wrong);
        wrong = acknowledged(*retry);
        wrong.sender_user_id = "foreign";
        decoded.resolve_pending_message("private", id, wrong);
        wrong = acknowledged(*retry);
        wrong.ok = false;
        decoded.resolve_pending_message("private", id, wrong);
        require(decoded.local_draft("private")->submitted_request_id == retry->request_id,
                "Wrong or failed nonclearing ACK revoked original rights");
        const auto result = acknowledged(*retry);
        decoded.resolve_pending_message("private", id, result);
        const auto* local = decoded.local_draft("private");
        require(local && local->revision == before.revision && local->dirty == before.dirty
                    && local->draft.text == primary.text && local->draft.reply_to_message_id == primary.reply_to_message_id
                    && local->draft.formatting.spans.size() == 1 && local->draft.updated_at_ms == before.draft.updated_at_ms
                    && local->submitted_request_id.empty() && !local->submitted_preserves_draft,
                "Nonclearing ACK consumed or reasserted independent input");
        const auto settled = encode(decoded);
        decoded.resolve_pending_message("private", id, result);
        require(encode(decoded) == settled, "Duplicate nonclearing ACK changed settled state");

        for (const auto& change : {std::string("absence"), std::string("cloud"), std::string("aba"),
                std::string("deleted")}) {
            auto changed = store;
            if (change == "absence") {
                changed.merge_cloud_drafts({});
                const auto* next = changed.local_draft("private");
                require(next && (dirty ? next->revision == revision && next->draft.text == primary.text
                                          && next->submitted_request_id == pending->request_id
                                      : next->revision > revision && next->draft.text.empty()
                                          && next->submitted_request_id.empty() && !next->dirty),
                        "Nonclearing operation incorrectly blocked full snapshot absence or lost dirty input");
            } else if (change == "cloud") {
                changed.merge_cloud_drafts({{"private", "New cloud input", "new-reply", 456, {}}});
                require(changed.local_draft("private")->draft.text == (dirty ? primary.text : "New cloud input"),
                        "Cloud replacement ignored ordinary dirty precedence");
            } else if (change == "aba") {
                (void)changed.stage_local_draft({"private", "New input", "", 0, {}});
                (void)changed.stage_local_draft(primary);
            } else {
                changed.apply_message_deleted("private", id);
            }
            const auto snapshot = *changed.local_draft("private");
            changed.resolve_pending_message("private", id, acknowledged(*pending));
            local = changed.local_draft("private");
            require(local && local->revision == snapshot.revision && local->dirty == snapshot.dirty
                        && local->draft.text == snapshot.draft.text
                        && local->draft.reply_to_message_id == snapshot.draft.reply_to_message_id,
                    "Old nonclearing ACK changed a replacement or reasserted input");
        }

        for (const auto& value : {std::string("null"), std::string("0"), std::string("\"false\"")}) {
            auto malformed = bytes;
            replace(malformed, ",\"send_clear_draft\":false", ",\"send_clear_draft\":" + value);
            const auto original = encode(store);
            std::istringstream bad(malformed);
            require(!store.load_from_stream(bad) && encode(store) == original,
                    "Malformed draft policy partially published a cache");
        }
        auto unkeyed = bytes;
        replace(unkeyed, ",\"send_request_id\":\"" + pending->request_id + "\"", "");
        std::istringstream bad(unkeyed);
        require(!store.load_from_stream(bad), "Unkeyed false policy became a retryable operation");
        auto orphan = bytes;
        replace(orphan, ",\"submitted_request_id\":\"" + pending->request_id + "\"",
                ",\"submitted_request_id\":\"orphan-request\"");
        std::istringstream dangling(orphan);
        require(decoded.load_from_stream(dangling)
                    && decoded.local_draft("private")->submitted_request_id.empty()
                    && decoded.local_draft("private")->draft.text == primary.text,
                "Orphan nonclearing binding retained authority or discarded input");
    }
}

void preserving_send_codec() {
    auto store = fixture();
    const auto pending = pending_reply(store);
    const auto draft = *store.local_draft("private");
    require(store.link_local_draft_send(pending, draft.revision, draft.draft, true),
            "Preserving codec fixture could not associate");
    const auto bytes = encode(store);
    const std::string effect = ",\"submitted_preserves_draft\":true";
    for (const auto& malformed : {std::string("1"), std::string("\"true\"")}) {
        auto bad = bytes;
        replace(bad, effect, ",\"submitted_preserves_draft\":" + malformed);
        const auto before = encode(store);
        std::istringstream input(bad);
        require(!store.load_from_stream(input) && encode(store) == before,
                "Malformed preserve effect partially published a cache");
    }
    const auto nonce = ",\"submitted_request_id\":\"" + pending.request_id + "\"";
    auto no_nonce = bytes;
    replace(no_nonce, nonce, "");
    std::istringstream invalid(no_nonce);
    require(!store.load_from_stream(invalid), "Preserve effect without a real nonce acquired authority");
    auto orphan = bytes;
    replace(orphan, nonce, ",\"submitted_request_id\":\"unmatched-valid-request\"");
    auto decoded = fixture();
    std::istringstream dangling(orphan);
    require(decoded.load_from_stream(dangling) && decoded.local_draft("private")->submitted_request_id.empty()
                && !decoded.local_draft("private")->submitted_preserves_draft
                && decoded.local_draft("private")->draft.text == draft.draft.text,
            "Orphan preservation retained effect or discarded ordinary input");
    auto legacy = bytes;
    replace(legacy, effect, "");
    std::istringstream old(legacy);
    require(decoded.load_from_stream(old) && !decoded.local_draft("private")->submitted_preserves_draft,
            "Absent preserve effect changed legacy consuming association semantics");
    decoded.resolve_pending_message("private", pending.local_message_id, acknowledged(pending));
    require(decoded.local_draft("private")->draft.text.empty(), "Legacy consuming association stopped consuming");
}

void binding_permissions_are_stable() {
    for (const bool preserve : {false, true}) {
        auto store = fixture();
        const backend::ConversationDraft source{"private", "Original input", "reply-id", 0, {}};
        const auto revision = store.stage_local_draft(source);
        const auto id = store.add_pending_text_send("private", source.text, {source.reply_to_message_id});
        const auto pending = store.pending_text_send("private", id);
        require(pending && store.link_local_draft_send(*pending, revision, source, preserve),
                "Stable permission fixture could not bind");
        require(store.link_local_draft_send(*pending, revision, source, preserve),
                "Exact association could not be checked idempotently");
        const auto original = encode(store);
        require(!store.link_local_draft_send(*pending, revision, source, !preserve) && encode(store) == original,
                "An existing association changed its consumption permission");
        const auto other_id = store.add_pending_text_send("private", source.text, {source.reply_to_message_id});
        const auto other = store.pending_text_send("private", other_id);
        const auto before = encode(store);
        require(other && other->request_id != pending->request_id
                    && !store.link_local_draft_send(*other, revision, source, preserve)
                    && !store.link_local_draft_send(*other, revision, source, !preserve)
                    && encode(store) == before,
                "Another real pending operation took an existing revision's permission");
        auto decoded = fixture();
        std::istringstream input(before);
        require(decoded.load_from_stream(input), "Stable association could not cold restore");
        decoded.merge_cloud_drafts({});
        const auto* local = decoded.local_draft("private");
        require(local && local->revision == revision && local->submitted_request_id == pending->request_id
                    && local->submitted_preserves_draft == preserve,
                "Cold validation or cloud absence changed the original association");
        const auto retry = decoded.retry_pending_text_send("private", id);
        require(retry && retry->request_id == pending->request_id
                    && decoded.link_local_draft_send(*retry, revision, source, preserve),
                "An unchanged original request could not retry");
        decoded.resolve_pending_message("private", id, acknowledged(*retry));
        require(decoded.local_draft("private")->draft.text == (preserve ? source.text : ""),
                "Original retry changed its bound consumption permission");

        auto unrelated = store;
        unrelated.apply_message_deleted("private", other_id);
        require(unrelated.local_draft("private")->submitted_request_id == pending->request_id
                    && unrelated.local_draft("private")->submitted_preserves_draft == preserve,
                "Removing another pending operation revoked the original association");
        auto removed = store;
        const auto dirty = removed.local_draft("private")->dirty;
        removed.apply_message_deleted("private", id);
        local = removed.local_draft("private");
        require(local && local->revision == revision && local->dirty == dirty && local->draft.text == source.text
                    && local->draft.reply_to_message_id == source.reply_to_message_id
                    && local->submitted_request_id.empty() && !local->submitted_preserves_draft,
                "Removing the bound outbox operation left stale authority or changed its input");
        const auto removed_bytes = encode(removed);
        removed.resolve_pending_message("private", id, acknowledged(*pending));
        removed.apply_message_deleted("private", id);
        require(encode(removed) == removed_bytes,
                "An old ACK or repeated removal changed an already removed association");
        require(removed.link_local_draft_send(*other, revision, source, preserve),
                "Explicit replacement could not bind after the old operation was removed");
        removed.apply_message_deleted("private", "nonexistent");
        removed.resolve_pending_message("private", id, acknowledged(*pending));
        require(removed.local_draft("private")->revision == revision
                    && removed.local_draft("private")->submitted_request_id == other->request_id,
                "A missing operation or old ACK revoked the explicit replacement");
    }
}

void normalized_input_binding() {
    for (const bool edited_again : {false, true}) {
        auto store = fixture();
        backend::ConversationDraft source{"private", "**A**", "reply-id", 0, {}};
        const auto revision = store.stage_local_draft(source);
        backend::TextFormatting formatting;
        formatting.spans.push_back({0, 1, "**"});
        const auto id = store.add_pending_text_send("private", "A", {"reply-id"}, formatting);
        const auto pending = store.pending_text_send("private", id);
        require(pending && !store.link_local_draft_send(*pending, revision),
                "Different editor/wire contents inferred an association without explicit input");
        auto wrong = source;
        wrong.reply_to_message_id = "another-target";
        require(!store.link_local_draft_send(*pending, revision, wrong),
                "Transformed input changed the Reply target");
        wrong = source;
        wrong.formatting.spans.push_back({0, 5, "__"});
        require(!store.link_local_draft_send(*pending, revision, wrong),
                "Transformed input accepted the wrong original formatting");
        require(store.link_local_draft_send(*pending, revision, source),
                "Explicit original Markdown input could not bind to its normalized operation");
        auto decoded = fixture();
        std::istringstream input(encode(store));
        require(decoded.load_from_stream(input)
                    && decoded.local_draft("private")->submitted_request_id == pending->request_id,
                "Cold load discarded the explicit original/normalized association");
        if (edited_again) {
            (void)decoded.stage_local_draft({"private", "B", "reply-id", 0, {}});
            (void)decoded.stage_local_draft(source);
        }
        const auto current = decoded.local_draft("private")->revision;
        const auto retry = decoded.retry_pending_text_send("private", id);
        require(retry && retry->request_id == pending->request_id, "Normalized retry changed its original request");
        decoded.resolve_pending_message("private", id, acknowledged(*retry));
        require(edited_again ? decoded.local_draft("private")->revision == current
                                && decoded.local_draft("private")->draft.text == source.text
                            : decoded.local_draft("private")->revision > current
                                && decoded.local_draft("private")->draft.text.empty()
                                && decoded.local_draft("private")->dirty,
                "Normalized completion lost newer original input or failed to clear its own original input");
    }
}
} // namespace

int main() {
    try {
        versions_and_sharing();
        codec_and_rollback();
        empty_reply_and_cancel();
        bound_send_recovery();
        bound_send_counterexamples();
        bound_send_codec();
        clean_bound_cloud_recovery();
        preserving_send_recovery();
        nonclearing_send_recovery();
        preserving_send_codec();
        binding_permissions_are_stable();
        normalized_input_binding();
        std::cout << "local drafts: versions/shared ownership/tombstones/scope/strict codec passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
