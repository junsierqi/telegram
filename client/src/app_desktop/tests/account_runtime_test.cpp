#include "app_desktop/accounts/account_runtime.h"
#include "app_desktop/accounts/account_window_registry.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QVariant>
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace desktop = telegram_like::client::app_desktop;
namespace transport = telegram_like::client::transport;
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

bool wait_for_runtime(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 6000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return ready();
}

// Declared identity/transport fixtures only. No service or logout ACK is faked.
class IdentityBackend final : public transport::ControlPlaneClient {
public:
    IdentityBackend(std::string user, std::string session)
        : user_(std::move(user)), session_(std::move(session)) {}

    const std::string& user_id() const noexcept override { return user_; }
    const std::string& session_id() const noexcept override { return session_; }
    bool is_connected() const noexcept override { return connected_; }
    void disconnect() override {
        connected_ = false;
        ++disconnects;
    }
    void set_push_handler(PushHandler handler) override { handler_ = std::move(handler); }
    backend::AckResult save_draft(const std::string& peer, const std::string& text,
            const std::string& reply = {}) override {
        return draft_save_fixture ? draft_save_fixture(peer, text, reply)
            : transport::ControlPlaneClient::save_draft(peer, text, reply);
    }
    std::function<backend::AckResult(const std::string&, const std::string&, const std::string&)>
        draft_save_fixture;
    backend::ConversationReadResult mark_read_with_state(const std::string& peer,
            const std::string& message) override {
        return read_fixture ? read_fixture(peer, message)
            : transport::ControlPlaneClient::mark_read_with_state(peer, message);
    }
    std::function<backend::ConversationReadResult(const std::string&, const std::string&)> read_fixture;
    int disconnects = 0;

private:
    std::string user_;
    std::string session_;
    bool connected_ = true;
    PushHandler handler_;
};

std::shared_ptr<IdentityBackend> provider(int actor, int credential = 0) {
    return std::make_shared<IdentityBackend>("fixture_actor_" + std::to_string(actor),
        "fixture_credential_" + std::to_string(actor) + "_" + std::to_string(credential));
}

QString key(int actor) {
    return QStringLiteral("fixture-account-%1").arg(actor);
}

std::shared_ptr<desktop::AccountRuntime> admit(desktop::AccountRuntimes& registry, int actor,
        const std::shared_ptr<IdentityBackend>& api, const std::string& scope = "fixture-scope",
        bool valid = true, bool authenticated = true) {
    desktop::AccountActivation activation;
    activation.provider = api;
    activation.authentication.ok = authenticated;
    activation.authentication.user_id = valid ? api->user_id() : "mismatched-fixture-actor";
    activation.authentication.session_id = api->session_id();
    chat::ChatStore store;
    store.set_account_scope(scope);
    store.set_current_user(api->user_id());
    std::unique_ptr<desktop::PreparedAccountSession> prepared;
    return registry.adopt(key(actor), activation, std::move(store), prepared);
}

std::vector<std::shared_ptr<desktop::AccountRuntime>> fill(desktop::AccountRuntimes& registry) {
    std::vector<std::shared_ptr<desktop::AccountRuntime>> entries;
    for (int index = 0; index != 16; ++index) {
        auto runtime = admit(registry, index, provider(index));
        require(bool(runtime), "Initial registry fixture admission failed");
        entries.push_back(std::move(runtime));
    }
    registry.set_active(key(15));
    return entries;
}

void pending_eviction() {
    desktop::AccountRuntimes registry;
    const auto entries = fill(registry);
    entries[0]->setProperty("logoutPending", true);
    require(!registry.can_adopt(key(0)) && registry.can_adopt(key(16)),
            "Eligibility disagrees with pending protection or eligible capacity");
    require(bool(admit(registry, 16, provider(16))), "Eligible capacity admission failed");
    require(registry.find(key(0)) == entries[0] && entries[0]->session()->valid(),
            "Pending logout target was capacity-evicted and retired");
    require(!registry.find(key(1)) && !entries[1]->session()->owns_identity(),
            "Ordinary oldest eligible runtime was not evicted");
    require(registry.find(key(15)) == entries[15] && entries[15]->session()->valid(),
            "Active runtime was evicted");
    require(registry.all().size() == 16, "Capacity admission exceeded16");
    entries[0]->setProperty("logoutPending", false);
    require(bool(admit(registry, 17, provider(17))) && !registry.find(key(0)),
            "Settled target remained permanently protected from normal LRU");
}

void protected_exhaustion() {
    desktop::AccountRuntimes registry;
    const auto entries = fill(registry);
    for (int index = 0; index != 15; ++index) {
        entries[index]->setProperty("logoutPending", true);
    }
    int retirements = 0;
    registry.retired = [&](const QString&, desktop::AccountRetirement) { ++retirements; };
    const auto incoming = provider(16);
    require(!registry.can_adopt(key(16)) && registry.can_adopt(key(15)),
            "Eligibility rejected same-key capacity or admitted protected exhaustion");
    require(!admit(registry, 16, incoming), "Protected exhaustion admitted above capacity");
    require(incoming->is_connected() && incoming->disconnects == 0,
            "Refused admission took ownership of the incoming provider");
    require(registry.all().size() == 16 && retirements == 0,
            "Protected exhaustion changed existing registry state");
    for (int index = 0; index != 16; ++index) {
        require(registry.find(key(index)) == entries[index] && entries[index]->session()->valid(),
                "Protected exhaustion retired an existing account");
    }
    registry.retired = {};
}

void pending_replacement() {
    desktop::AccountRuntimes registry;
    const auto original_api = provider(0);
    const auto original = admit(registry, 0, original_api, "original-scope");
    require(bool(original), "Original replacement fixture missing");
    original->setProperty("logoutPending", true);
    require(!registry.can_adopt(key(0)), "Pending same-key admission remained eligible");
    const auto incoming = provider(0, 1);
    require(!admit(registry, 0, incoming), "Pending target accepted transport replacement");
    require(!admit(registry, 0, original_api, "foreign-refresh-scope"),
            "Pending target accepted canonical snapshot refresh");
    require(registry.find(key(0)) == original && original->session()->valid()
                && original->session()->store().account_scope() == "original-scope",
            "Pending replacement altered its captured owner or store");
    require(incoming->is_connected() && incoming->disconnects == 0,
            "Rejected replacement disconnected a provider it never owned");
    original->setProperty("logoutPending", false);
    const auto replacement = admit(registry, 0, incoming);
    require(replacement && replacement != original && replacement->session()->valid()
                && !original->session()->owns_identity() && original_api->disconnects > 0,
            "Normal replacement failed after pending logout settled");
}

void invalid_admission_and_explicit_removal() {
    desktop::AccountRuntimes registry;
    const auto entries = fill(registry);
    const auto invalid = provider(16);
    require(!admit(registry, 16, invalid, "invalid-scope", false),
            "Malformed candidate was admitted");
    require(invalid->is_connected() && invalid->disconnects == 0
                && registry.find(key(0)) == entries[0] && entries[0]->session()->valid()
                && registry.all().size() == 16,
            "Malformed candidate changed registry or took incoming ownership");
    entries[0]->setProperty("logoutPending", true);
    registry.erase(key(0));
    require(!registry.find(key(0)) && !entries[0]->session()->owns_identity(),
            "Explicit account removal was incorrectly blocked by capacity protection");
}

void ordinary_refresh() {
    desktop::AccountRuntimes registry;
    require(!registry.can_adopt({}), "Empty account key was eligible");
    const auto api = provider(0);
    const auto original = admit(registry, 0, api, "old-scope");
    const auto refreshed = admit(registry, 0, api, "new-scope");
    require(original && refreshed == original && api->disconnects == 0
                && refreshed->session()->store().account_scope() == "new-scope",
            "Ordinary same-provider refresh was changed");
    require(!admit(registry, 1, api) && original->session()->valid(),
            "Duplicate provider key was admitted or original provider retired");
    require(!admit(registry, 0, api, "rejected-refresh-scope", true, false)
                && registry.find(key(0)) == original && original->session()->valid()
                && original->session()->store().account_scope() == "new-scope" && api->disconnects == 0,
            "Unauthenticated same-provider refresh changed the accepted canonical owner");
}

void replacement_at_protected_capacity() {
    desktop::AccountRuntimes registry;
    const auto entries = fill(registry);
    for (int index = 0; index != 15; ++index) {
        entries[index]->setProperty("logoutPending", true);
    }
    const auto incoming = provider(15, 1);
    const auto replacement = admit(registry, 15, incoming);
    require(replacement && replacement != entries[15] && replacement->session()->valid()
                && registry.all().size() == 16 && !entries[15]->session()->owns_identity(),
            "Same-key replacement incorrectly consumed another capacity slot");
    for (int index = 0; index != 15; ++index) {
        require(registry.find(key(index)) == entries[index] && entries[index]->session()->valid(),
                "Same-key replacement evicted an unrelated pending account");
    }
}

void displayed_accounts_survive_capacity() {
    desktop::AccountWindowRegistry windows;
    desktop::AccountRuntimes registry;
    registry.view_pinned = [&windows](const QString& account) { return windows.find(account) != nullptr; };
    const auto entries = fill(registry);
    auto first = std::make_unique<QObject>();
    QObject second;
    require(windows.bind(key(0), first.get()) && windows.bind(key(1), &second),
            "Primary ownership fixture could not bind both accounts");
    require(bool(admit(registry, 16, provider(16))) && !registry.find(key(2))
                && registry.find(key(0)) == entries[0] && registry.find(key(1)) == entries[1],
            "Capacity evicted an account still displayed in another primary");
    first.reset();
    require(bool(admit(registry, 17, provider(17))) && !registry.find(key(0))
                && registry.find(key(1)) == entries[1] && entries[1]->session()->valid(),
            "Closed primary retained a pin or released another account's protection");
}

void displayed_capacity_exhaustion() {
    desktop::AccountWindowRegistry windows;
    desktop::AccountRuntimes registry;
    registry.view_pinned = [&windows](const QString& account) { return windows.find(account) != nullptr; };
    const auto entries = fill(registry);
    std::vector<std::unique_ptr<QObject>> views;
    for (int index = 0; index != 15; ++index) {
        auto view = std::make_unique<QObject>();
        require(windows.bind(key(index), view.get()), "Primary capacity fixture binding failed");
        views.push_back(std::move(view));
    }
    const auto incoming = provider(16);
    require(!registry.can_adopt(key(16)) && !admit(registry, 16, incoming)
                && incoming->disconnects == 0 && registry.all().size() == 16,
            "All displayed capacity was admitted or took ownership of a rejected provider");
    entries[0]->setProperty("logoutPending", true);
    views[0].reset();
    require(!registry.can_adopt(key(16)), "Closing a primary removed independent pending logout protection");
    entries[0]->setProperty("logoutPending", false);
    require(bool(admit(registry, 16, incoming)) && !registry.find(key(0)),
            "Unpinned settled account could not yield ordinary capacity");
    registry.erase(key(1));
    require(!registry.find(key(1)) && !entries[1]->session()->owns_identity(),
            "A view pin incorrectly blocked authoritative account removal");
}

void domain_resource_lifetime() {
    desktop::AccountWindowRegistry windows;
    desktop::AccountRuntimes registry;
    registry.view_pinned = [&windows](const QString& account) {
        return windows.find(account) || windows.resource_pinned(account);
    };
    const auto entries = fill(registry);
    auto first = std::make_unique<QObject>();
    QObject second;
    require(windows.bind(key(0), first.get()) && windows.bind(key(1), &second), "Resource fixture binding failed");
    using Kind = desktop::AccountResourceKind;
    auto lease = windows.reserve_resource(Kind::Call, first.get(), entries[0]->session());
    auto worker = lease;
    require(lease && windows.reserve_resource(Kind::Call, first.get(), entries[0]->session()) == lease
                && !windows.reserve_resource(Kind::Call, &second, entries[1]->session())
                && !windows.reserve_resource(Kind::Capture, &second, entries[0]->session()),
            "Domain resource allowed a competing presenter or mismatched account");
    auto panel = std::make_unique<QObject>();
    lease->panel = panel.get();
    windows.unbind(first.get());
    require(windows.reserve_resource(Kind::Call, first.get(), entries[0]->session()) == lease,
            "Closing a primary prevented its existing call from completing through the captured owner");
    panel.reset();
    first.reset();
    lease.reset();
    require(!worker->presenter && !worker->panel && windows.resource_pinned(key(0))
                && !windows.reserve_resource(Kind::Call, &second, entries[1]->session()),
            "Closing the presenter/panel released unfinished captured work");
    require(bool(admit(registry, 16, provider(16))) && registry.find(key(0)) == entries[0]
                && registry.find(key(1)) == entries[1] && !registry.find(key(2)),
            "Resource owner was evicted after its primary closed");
    worker.reset();
    require(!windows.resource(Kind::Call) && !windows.resource_pinned(key(0))
                && bool(windows.reserve_resource(Kind::Call, &second, entries[1]->session())),
            "Settled resource failed to release its domain pin");
    require(bool(admit(registry, 17, provider(17))) && !registry.find(key(0)),
            "Finished closed owner remained protected from normal capacity");
}

void exact_player_handoff() {
    desktop::AccountWindowRegistry windows;
    desktop::AccountRuntimes registry;
    QObject first;
    QObject second;
    const auto alice = admit(registry, 0, provider(0));
    const auto bob = admit(registry, 1, provider(1));
    require(windows.bind(key(0), &first) && windows.bind(key(1), &second), "Player fixture binding failed");
    using Kind = desktop::AccountResourceKind;
    auto original = windows.reserve_resource(Kind::Playback, &first, alice->session());
    auto captured_old_work = original;
    const auto replacement = windows.handoff_resource(Kind::Playback, &second, bob->session(), original);
    require(replacement && replacement != original && replacement->account == bob->session()
                && !windows.handoff_resource(Kind::Playback, &first, alice->session(), original),
            "Stale player handoff replaced a newer account's reservation");
    original.reset();
    captured_old_work.reset();
    require(windows.resource(Kind::Playback) == replacement && !windows.resource_pinned(key(0)),
            "Old player cleanup erased the replacement or retained the previous pin");
    const auto call = windows.reserve_resource(Kind::Call, &first, alice->session());
    require(call && !windows.handoff_resource(Kind::Call, &second, bob->session(), call)
                && windows.resource(Kind::Call) == call,
            "Player handoff bypassed an unfinished call reservation");
}
void draft_failure_and_exact_ack() {
    desktop::AccountRuntimes registry;
    const auto api = provider(0);
    const auto entry = admit(registry, 0, api);
    struct Saves {
        std::atomic<int> count = 0;
        std::atomic<bool> release = false;
        std::atomic<bool> accept = false;
    };
    const auto saves = std::make_shared<Saves>();
    api->draft_save_fixture = [saves](const auto&, const auto&, const auto&) {
        const auto number = ++saves->count;
        if (number == 1) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!saves->release && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        backend::AckResult result;
        result.ok = number == 1 || saves->accept;
        return result;
    };
    const auto wait = &wait_for_runtime;
    bool cache_ok = true;
    int errors = 0;
    registry.persist_drafts = [&](const auto&) { return cache_ok; };
    registry.draft_error = [&](const auto&) { ++errors; };
    require(registry.queue_drafts(api, {{"private", {"private", "old", "", 0, {}}}}),
            "Fixture draft was not accepted by its exact runtime");
    require(wait([&] { return saves->count == 1; }), "Fixture old draft did not enter its worker");
    const auto newer = entry->session()->store().stage_local_draft({"private", "newer", "", 0, {}});
    saves->release = true;
    require(wait([&] { return entry->drafts_idle(); }) && entry->session()->store().has_dirty_local_drafts()
                && entry->session()->store().local_draft("private")->revision == newer,
            "Old runtime ACK consumed newer canonical intent");
    require(registry.retry_drafts(api) && wait([&] { return entry->drafts_idle(); })
                && entry->session()->store().has_dirty_local_drafts() && errors == 1,
            "Failed cloud save discarded the recoverable local draft");
    cache_ok = false;
    require(registry.retry_drafts(api) && saves->count == 2 && errors == 2
                && entry->session()->store().has_dirty_local_drafts(),
            "Local persistence refusal dispatched another cloud write or cleared input");
    cache_ok = true;
    saves->accept = true;
    require(registry.retry_drafts(api) && wait([&] { return entry->drafts_idle(); })
                && !entry->session()->store().has_dirty_local_drafts() && saves->count == 3,
            "Explicit retry failed to settle the exact latest version");
}

void draft_persist_owner_deletion() {
    auto registry = std::make_unique<desktop::AccountRuntimes>();
    const auto api = provider(0);
    const auto entry = admit(*registry, 0, api);
    std::atomic<int> sends = 0;
    api->draft_save_fixture = [&](const auto&, const auto&, const auto&) {
        ++sends;
        backend::AckResult result;
        result.ok = true;
        return result;
    };
    registry->persist_drafts = [&](const auto&) {
        registry.reset();
        return false;
    };
    require(registry->queue_drafts(api, {{"private", {"private", "owned", "", 0, {}}}})
                && !registry && sends == 0 && !entry->session()->owns_identity(),
            "Persistence hook destruction resumed dispatch or requested a legacy fallback");
}

void draft_persist_replacement() {
    desktop::AccountRuntimes registry;
    const auto api = provider(0);
    const auto entry = admit(registry, 0, api);
    const auto replacement_api = provider(0, 1);
    std::shared_ptr<desktop::AccountRuntime> replacement;
    std::atomic<int> sends = 0;
    api->draft_save_fixture = [&](const auto&, const auto&, const auto&) {
        ++sends;
        return backend::AckResult{};
    };
    registry.persist_drafts = [&](const auto&) {
        registry.persist_drafts = {};
        registry.erase(key(0));
        replacement = admit(registry, 0, replacement_api);
        return true;
    };
    require(registry.queue_drafts(api, {{"private", {"private", "old account", "", 0, {}}}})
                && replacement && registry.find(key(0)) == replacement && replacement->session()->valid()
                && !replacement->session()->store().has_dirty_local_drafts()
                && !entry->session()->owns_identity() && sends == 0,
            "Persistence hook replacement dispatched an old identity or inherited its draft");
}

void draft_settled_owner_deletion() {
    auto registry = std::make_unique<desktop::AccountRuntimes>();
    const auto api = provider(0);
    const auto entry = admit(*registry, 0, api);
    api->draft_save_fixture = [](const auto&, const auto&, const auto&) { return backend::AckResult{}; };
    int errors = 0;
    registry->draft_error = [&](const auto&) { ++errors; };
    registry->drafts_settled = [&](const auto&) { registry.reset(); };
    require(registry->queue_drafts(api, {{"private", {"private", "failed", "", 0, {}}}})
                && wait_for_runtime([&] { return !registry; }) && errors == 0
                && !entry->session()->owns_identity(),
            "Settlement hook destruction read a dead error hook or retained its identity");
}

void draft_hook_self_reset() {
    desktop::AccountRuntimes registry;
    const auto api = provider(0);
    const auto entry = admit(registry, 0, api);
    api->draft_save_fixture = [](const auto&, const auto&, const auto&) {
        backend::AckResult result;
        result.ok = true;
        return result;
    };
    bool persisted = false;
    bool settled = false;
    registry.persist_drafts = [&](const auto&) {
        registry.persist_drafts = {};
        persisted = true;
        return true;
    };
    registry.drafts_settled = [&](const auto&) {
        registry.drafts_settled = {};
        settled = true;
    };
    require(registry.queue_drafts(api, {{"private", {"private", "latest", "", 0, {}}}})
                && wait_for_runtime([&] { return settled && entry->drafts_idle(); }) && persisted
                && !registry.persist_drafts && !registry.drafts_settled
                && !entry->session()->store().has_dirty_local_drafts(),
            "Self-reset hooks invalidated their running callback or the exact ACK");
}
void seed_pending_transport(desktop::AccountRuntimes& registry,
        const std::shared_ptr<desktop::AccountRuntime>& entry, const std::shared_ptr<IdentityBackend>& api) {
    backend::SyncResult snapshot;
    snapshot.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "queued-peer";
    peer.unread_count = 1;
    backend::SyncedMessage message;
    message.message_id = "queued-tail";
    message.sender_user_id = "fixture-other-actor";
    message.text = "Declared queued read target";
    peer.messages.push_back(message);
    snapshot.conversations.push_back(peer);
    entry->session()->store().apply_sync(snapshot);
    entry->setProperty("proxyReconnectWorking", true);
    require(registry.queue_drafts(api, {{"queued-peer", {"queued-peer", "queued draft", "", 0, {}}}}),
        "Paused transport did not retain a draft intent");
    require(registry.queue_read(api, "queued-peer", "queued-tail"),
        "Paused transport did not retain the observed read target");
    require(entry->transport_idle() && !entry->drafts_idle() && !entry->reads_idle(),
        "Queued intentions were confused with active transport workers");
}

void queued_same_session_replacement() {
    desktop::AccountRuntimes registry;
    const auto api = provider(0);
    const auto entry = admit(registry, 0, api);
    seed_pending_transport(registry, entry, api);
    api->disconnect();
    const auto incoming = provider(0);
    std::atomic<int> drafts = 0;
    std::atomic<int> reads = 0;
    incoming->draft_save_fixture = [&](const auto& peer, const auto& value, const auto&) {
        require(peer == "queued-peer" && value == "queued draft", "Replacement changed the queued draft");
        ++drafts;
        backend::AckResult result;
        result.ok = true;
        return result;
    };
    incoming->read_fixture = [&](const auto& peer, const auto& message) {
        require(peer == "queued-peer" && message == "queued-tail", "Replacement changed the observed read target");
        ++reads;
        backend::ConversationReadResult result;
        result.ok = true;
        result.conversation_id = peer;
        result.last_read_message_id = message;
        result.unread_state = backend::ConversationUnreadState{peer, incoming->user_id(), 0, 1, message};
        return result;
    };
    desktop::AccountActivation activation;
    activation.provider = incoming;
    activation.authentication = entry->session()->authentication();
    activation.connection = entry->connection();
    std::unique_ptr<desktop::PreparedAccountSession> prepared;
    const auto replacement = registry.adopt(key(0), activation, entry->session()->fork_view(), prepared);
    require(replacement && replacement != entry && wait_for_runtime([&] {
        return replacement->drafts_idle() && replacement->reads_idle();
    }) && drafts == 1 && reads == 1 && !replacement->session()->store().has_dirty_local_drafts(),
        "Same-session offline replacement lost or duplicated queued drafts/reads");
    require(!entry->session()->owns_identity() && replacement->session()->read_target("queued-peer").empty(),
        "Replacement retained the old authority or did not settle its exact read receipt");
}

void queued_foreign_session_isolation() {
    for (const bool foreign_actor : {false, true}) {
        desktop::AccountRuntimes registry;
        const auto api = provider(0);
        const auto entry = admit(registry, 0, api);
        seed_pending_transport(registry, entry, api);
        api->disconnect();
        const auto incoming = foreign_actor ? provider(1) : provider(0, 1);
        std::atomic<int> writes = 0;
        incoming->draft_save_fixture = [&](const auto&, const auto&, const auto&) {
            ++writes;
            return backend::AckResult{};
        };
        incoming->read_fixture = [&](const auto&, const auto&) {
            ++writes;
            return backend::ConversationReadResult{};
        };
        const auto replacement = admit(registry, 0, incoming);
        require(replacement && replacement->drafts_idle() && replacement->reads_idle()
            && !replacement->session()->store().has_dirty_local_drafts() && writes == 0,
            "Queued intentions crossed an actor or saved-session boundary");
    }
}

void in_flight_same_session_refusal() {
    desktop::AccountRuntimes registry;
    const auto api = provider(0);
    const auto entry = admit(registry, 0, api);
    const auto release = std::make_shared<std::atomic<bool>>(false);
    const auto calls = std::make_shared<std::atomic<int>>(0);
    api->draft_save_fixture = [release, calls](const auto&, const auto&, const auto&) {
        ++*calls;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!release->load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        backend::AckResult result;
        result.ok = true;
        return result;
    };
    require(registry.queue_drafts(api, {{"private", {"private", "active draft", "", 0, {}}}})
        && wait_for_runtime([&] { return calls->load() == 1; }) && !entry->transport_idle(),
        "Declared draft worker did not enter its active boundary");
    const auto incoming = provider(0);
    require(!admit(registry, 0, incoming) && registry.find(key(0)) == entry && entry->session()->valid()
        && incoming->disconnects == 0, "In-flight replacement took ownership or retired the active worker");
    release->store(true);
    require(wait_for_runtime([&] { return entry->transport_idle(); })
        && bool(admit(registry, 0, incoming)), "Settled worker permanently blocked same-session recovery");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::cout << "[qt] compiled " << QT_VERSION_STR << " runtime " << qVersion() << "\n";
    try {
        pending_eviction();
        protected_exhaustion();
        pending_replacement();
        invalid_admission_and_explicit_removal();
        ordinary_refresh();
        replacement_at_protected_capacity();
        displayed_accounts_survive_capacity();
        displayed_capacity_exhaustion();
        domain_resource_lifetime();
        exact_player_handoff();
        draft_failure_and_exact_ack();
        draft_persist_owner_deletion();
        draft_persist_replacement();
        draft_settled_owner_deletion();
        draft_hook_self_reset();
        queued_same_session_replacement();
        queued_foreign_session_isolation();
        in_flight_same_session_refusal();
        std::cout << "[ok] account runtime queued transport3/3; declared identity/read/draft fixtures only" << std::endl;
        std::cout << "[ok] account runtime admission/resource/drafts15/15; declared identity and draft ACK fixtures, no real service claim\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
