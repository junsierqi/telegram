#include "app_desktop/accounts/account_runtime.h"
#include "app_desktop/accounts/account_window_registry.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QVariant>
#include <iostream>
#include <stdexcept>
#include <string>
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
        std::cout << "[ok] account runtime admission/resource10/10; declared identity fixtures, no service ACK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
