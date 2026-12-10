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
} // namespace

int main() {
    try {
        versions_and_sharing();
        codec_and_rollback();
        empty_reply_and_cancel();
        std::cout << "local drafts: versions/shared ownership/tombstones/scope/strict codec passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
