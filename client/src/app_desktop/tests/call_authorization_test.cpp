#include "app_desktop/calls/call_authorization_controller.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QScopeGuard>
#include <QThread>
#include <atomic>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>

namespace {
namespace desktop = telegram_like::client::app_desktop;
namespace backend = telegram_like::client::backend;
using Client = telegram_like::client::transport::ControlPlaneClient;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

template <typename Predicate>
void await(Predicate ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    require(ready(), "Timed out waiting for actual call authorization controller");
}

void login(Client& client, unsigned short port, const char* device) {
    require(client.connect("127.0.0.1", port) && client.login("alice", "alice_pw", device).ok,
            "Owned controller authorization login failed");
}

class DelayedSettingsClient final : public Client {
public:
    backend::SessionCallSettingsResult session_call_settings(std::optional<bool> value = {}) override {
        auto result = Client::session_call_settings(value);
        std::unique_lock lock(mutex_);
        if (!captured_ && !value.has_value()) {
            captured_ = true;
            ready_.wait(lock, [this] { return released_; });
            returned_.store(true);
        }
        return result;
    }
    bool captured() {
        std::lock_guard lock(mutex_);
        return captured_;
    }
    bool returned() const { return returned_.load(); }
    void release() {
        std::lock_guard lock(mutex_);
        released_ = true;
        ready_.notify_all();
    }
    ~DelayedSettingsClient() override { release(); }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    bool captured_ = false;
    bool released_ = false;
    std::atomic<bool> returned_{false};
};

void delayed(unsigned short port, bool destroy) {
    auto provider = std::make_shared<DelayedSettingsClient>();
    login(*provider, port, destroy ? "call-authorization-controller-destroy" : "call-authorization-controller-stale");
    bool valid = true;
    auto* controller = new desktop::CallAuthorizationController({provider, [&] { return valid; }});
    QPointer guard(controller);
    const auto cleanup = qScopeGuard([&] {
        provider->release();
        if (guard) {
            delete guard.data();
        }
    });
    await([&] { return provider->captured(); });
    require(controller->state().pending && !controller->accepts_calls(), "Pending reply granted call eligibility");
    if (destroy) {
        delete controller;
    } else {
        valid = false;
    }
    provider->release();
    await([&] { return provider->returned(); });
    QElapsedTimer drain;
    drain.start();
    while (drain.elapsed() < 100) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    if (destroy) {
        require(!guard, "Destroyed controller remained live");
    } else {
        require(!controller->state().loaded && !controller->accepts_calls(), "Delayed stale reply confirmed old authorization");
    }
}

void verify(unsigned short port, const std::string& mode) {
    auto provider = std::make_shared<Client>();
    login(*provider, port, "call-authorization-controller");
    bool valid = true;
    desktop::CallAuthorizationController controller({provider, [&] { return valid; }});
    bool unconfirmed_failure = false;
    QObject::connect(&controller, &desktop::CallAuthorizationController::state_changed, &controller, [&] {
        if (!controller.state().error_code.empty() && !controller.state().loaded) {
            unconfirmed_failure = true;
        }
    });
    if (mode == "load-error") {
        await([&] { return !controller.state().error_code.empty(); });
        require(!controller.state().loaded && !controller.accepts_calls(), "Failed load granted call eligibility");
        controller.refresh();
    }
    await([&] { return controller.state().loaded && !controller.state().pending; });
    require(controller.accepts_calls(), "Default actual authorization was not enabled");
    controller.set_calls_disabled(true);
    require(!controller.accepts_calls(), "Pending authorization write enabled incoming calls");
    await([&] { return controller.state().loaded && !controller.state().pending && controller.state().calls_disabled; });
    const auto saved = provider->session_call_settings();
    require(saved.ok && saved.calls_disabled, "Controller did not save actual service setting");
    if (mode == "ambiguous") {
        require(unconfirmed_failure, "Ambiguous write acknowledgment did not invalidate confirmation before read-back");
    }
    controller.set_calls_disabled(false);
    await([&] { return controller.accepts_calls(); });
    valid = false;
    controller.set_calls_disabled(true);
    require(!controller.accepts_calls(), "Invalid account retained call eligibility");
    const auto unchanged = provider->session_call_settings();
    require(unchanged.ok && !unchanged.calls_disabled, "Invalid owner started an authorization update");
    delayed(port, false);
    delayed(port, true);
    std::cout << "[ok] real Qt controller state/write/read-back; explicit delayed/destruction/invalid-owner fixtures: "
              << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    try {
        require(argc == 3, "Expected owned local service port and mode");
        verify(static_cast<unsigned short>(std::stoi(argv[1])), argv[2]);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
