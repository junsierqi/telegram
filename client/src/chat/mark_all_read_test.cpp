#include "chat/mark_all_read.h"
#include "accounts/account_session.h"
#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace accounts = telegram_like::client::accounts;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

class FixtureBackend final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::string owner = "owner";
    std::string sid = "sid";
    backend::SyncResult page;
    backend::ConversationReadResult receipt;
    int reads = 0;
    int marks = 0;
    int pages = 0;
    std::string requested;
    bool fail = false;
    bool is_connected() const noexcept override { return true; }
    const std::string& user_id() const noexcept override { return owner; }
    const std::string& session_id() const noexcept override { return sid; }
    backend::SyncResult conversation_history_page(const std::string& cid,
            const std::string& before, int limit) override {
        require(cid == "chat" && before.empty() && limit == 1, "Unbounded or wrong history query");
        ++pages;
        return page;
    }
    backend::ConversationReadResult mark_read_with_state(const std::string&, const std::string& id) override {
        ++reads;
        requested = id;
        if (fail) {
            throw std::runtime_error("Controlled transport failure");
        }
        return receipt;
    }
    backend::AckResult set_conversation_unread_mark(const std::string&, bool value) override {
        require(!value, "Manual unread mark was enabled");
        ++marks;
        return receipt;
    }
};

backend::SyncedConversation descriptor() {
    backend::SyncedConversation peer;
    peer.conversation_id = "chat";
    peer.unread_count = 3;
    peer.preferences_state = backend::ConversationPreferencesState {"chat", "owner", false, false, 0, 1, false};
    backend::SyncedMessage row;
    row.message_id = "actual-tail";
    peer.messages.push_back(row);
    return peer;
}

void fixture_tests() {
    FixtureBackend provider;
    provider.page.ok = true;
    provider.page.conversations = {descriptor()};
    provider.receipt.ok = true;
    provider.receipt.conversation_id = "chat";
    provider.receipt.last_read_message_id = "actual-tail";
    provider.receipt.preferences_state = provider.page.conversations.front().preferences_state;
    provider.receipt.unread_state = backend::ConversationUnreadState {"chat", "owner", 0, 3, "actual-tail"};
    chat::ChatStore store;
    store.set_account_scope("scope");
    store.set_current_user("owner");
    store.set_selected_read_active(false);
    auto initial = provider.page;
    initial.conversations.front().messages.front().message_id = "old-loaded-tail";
    store.apply_sync(initial);
    auto plan = chat::plan_mark_all_read(store, {});
    require(plan.conversation_ids.size() == 1 && plan.unread_messages == 3, "Read plan missing");
    auto run = [&] { return chat::execute_mark_all_read(provider, plan, "owner", "sid"); };
    require(run().front().result.ok && provider.requested == "actual-tail", "Loaded sparse tail used");
    require(store.conversation_view().front().unread_count == 3, "Executor optimistically changed store");
    auto& peer = provider.page.conversations.front();
    peer.unread_count = 0;
    const auto already_read = run();
    require(already_read.front().result.ok && !already_read.front().unchanged,
            "Already-read fresh state skipped the actual receipt needed to refresh stale local counters");
    peer.unread_count = 3;
    auto partial = plan;
    partial.conversation_ids = {"unavailable", "chat", "chat"};
    const auto reads_before_partial = provider.reads;
    const auto results = chat::execute_mark_all_read(provider, partial, "owner", "sid");
    require(results.size() == 2 && !results.front().result.ok && results.back().result.ok
                && provider.reads == reads_before_partial + 1,
            "Partial failure stopped other chats or duplicated the same read target");
    peer.messages.front().deleted = true;
    require(run().front().result.ok, "Visible deletion tombstone inbox position rejected");
    peer.messages.front().deleted = false;
    peer.preferences_state->user_id = "foreign";
    auto count = provider.reads;
    require(!run().front().result.ok && provider.reads == count, "Foreign page caused read");
    peer.preferences_state->user_id = "owner";
    provider.receipt.unread_state->user_id = "foreign";
    require(!run().front().result.ok, "Foreign receipt accepted");
    provider.receipt.unread_state->user_id = "owner";
    auto owned = store;
    backend::LoginResult authentication;
    authentication.ok = true;
    authentication.user_id = "owner";
    authentication.session_id = "sid";
    const auto borrowed = std::shared_ptr<backend::ChatBackend>(&provider, [](auto*) {});
    auto session = accounts::AccountSession::adopt("fixture", borrowed, authentication, std::move(owned));
    require(bool(session), "Fixture account session missing");
    provider.receipt.unread_state->unread_count = 1;
    const auto late = run();
    require(session->settle_read("scope", "chat", late.front().result)
                && session->store().conversation_view().front().unread_count == 1,
            "Actual returned late-arrival count was optimistically cleared");
    provider.receipt.unread_state->unread_count = 0;
    provider.fail = true;
    require(run().front().result.error_code == "transport_error", "Thrown transport error lost");
    provider.fail = false;
    peer.unread_count = 0;
    peer.preferences_state->unread_mark = true;
    count = provider.reads;
    require(run().front().reminder_only && provider.reads == count && provider.marks == 1,
            "Manual-only nonempty history invented an inbox read position");
    peer.unread_count = 3;
    peer.preferences_state->unread_mark = false;
    peer.messages.clear();
    require(!run().front().result.ok, "Missing unread history falsely succeeded");
    peer.unread_count = 0;
    peer.preferences_state->unread_mark = true;
    require(run().front().reminder_only && provider.marks == 2, "Empty manual reminder not cleared");
    provider.sid = "replacement";
    count = provider.pages;
    require(!run().front().result.ok && provider.pages == count, "Changed session issued request");

    initial.conversations.front().unread_count = 1000;
    initial.conversations.front().version = 2;
    store.apply_sync(initial);
    require(!chat::plan_mark_all_read(store, {}).confirmation_required(), "1000 incorrectly confirms");
    initial.conversations.front().unread_count = 1001;
    initial.conversations.front().version = 3;
    store.apply_sync(initial);
    require(chat::plan_mark_all_read(store, {}).confirmation_required(), "1001 failed to confirm");
    initial.conversations.front().preferences_state->muted_until_ms = -1;
    initial.conversations.front().preferences_state->version = 2;
    store.apply_sync(initial);
    chat::MarkAllReadOptions filtered;
    filtered.include_muted = false;
    backend::NotificationRules rules;
    rules.ok = true;
    rules.categories = {{"private", true}, {"groups", true}, {"channels", true}};
    filtered.notification_rules = rules;
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.empty(), "Muted ordinary chat included");
    initial.conversations.front().mention_state = backend::ConversationMentionState {"chat", "owner", 1, 0, 4};
    initial.conversations.front().version = 4;
    store.apply_sync(initial);
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.size() == 1, "Muted mention exception lost");
    filtered.archive_only = true;
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.empty(), "Archive included normal chat");
    initial.conversations.front().preferences_state->archived = true;
    initial.conversations.front().preferences_state->version = 3;
    store.apply_sync(initial);
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.size() == 1, "Archived mention excluded");
    initial.conversations.front().preferences_state->muted_until_ms = 0;
    initial.conversations.front().preferences_state->version = 4;
    initial.conversations.front().mention_state = backend::ConversationMentionState {"chat", "owner", 0, 0, 5};
    initial.conversations.front().version = 5;
    store.apply_sync(initial);
    filtered.archive_only = false;
    filtered.notification_rules->categories["private"] = false;
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.empty(), "Inherited category mute ignored");
    filtered.archive_only = true;
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.size() == 1,
            "Archive did not include inherited-muted chat despite the global counter preference");
    filtered.archive_only = false;
    filtered.notification_rules->categories["private"] = true;
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.size() == 1, "Confirmed unmuted chat excluded");
    filtered.notification_rules.reset();
    require(chat::plan_mark_all_read(store, filtered).conversation_ids.empty(), "Unknown policy guessed unmuted");
    std::cout << "mark-all-read portable planner/executor fixtures ok\n";
}

void real_service(const char* host, unsigned short port) {
    auto provider = backend::make_backend("project");
    require(provider->connect(host, port), "Actual service connection failed");
    auto auth = provider->login("alice", "alice_pw", "read-all-core");
    require(auth.ok, "Actual service login failed");
    auto sync = provider->conversation_sync();
    require(sync.ok, "Actual service snapshot failed");
    chat::ChatStore store;
    store.set_account_scope("read-all-core");
    store.set_current_user(auth.user_id);
    store.set_selected_read_active(false);
    store.apply_sync(sync);
    auto session = accounts::AccountSession::adopt("read-all", provider, auth, std::move(store));
    require(bool(session), "Actual session adoption failed");
    auto plan = chat::plan_mark_all_read(session->store(), {});
    require(!plan.conversation_ids.empty(), "Actual service test has no unread chats");
    auto outcomes = chat::execute_mark_all_read(*provider, plan, auth.user_id, auth.session_id);
    for (const auto& outcome : outcomes) {
        require(outcome.result.ok, "Actual read-all API failed");
        require(outcome.unchanged || (outcome.reminder_only
            ? session->settle_preferences("read-all-core", outcome.conversation_id, outcome.result)
            : session->settle_read("read-all-core", outcome.conversation_id, outcome.result)),
            "Actual read receipt failed owning-session settlement");
    }
    std::cout << "mark-all-read actual Core/service/account settlement ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3) {
            real_service(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        } else {
            fixture_tests();
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
