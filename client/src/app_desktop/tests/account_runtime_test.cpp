#include "app_desktop/accounts/account_runtime.h"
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
        bool valid = true) {
    desktop::AccountActivation activation;
    activation.provider = api;
    activation.authentication.ok = true;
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
        std::cout << "[ok] account runtime admission6/6; declared identity fixtures, no service ACK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
