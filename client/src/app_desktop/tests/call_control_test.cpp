#include "app_desktop/calls/incoming_call_controller.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QScopeGuard>

#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace desktop = telegram_like::client::app_desktop;
using Client = telegram_like::client::transport::ControlPlaneClient;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

template <typename Predicate>
void await(Predicate ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    require(ready(), "Timed out waiting for real call recovery");
}

class DelayedPendingClient final : public Client {
public:
    backend::PendingCallsResult pending_calls() override {
        auto result = Client::pending_calls();
        std::unique_lock lock(mutex_);
        if (!captured_) {
            captured_ = true;
            ready_.wait(lock, [this] { return released_; });
        }
        return result;
    }
    bool captured() {
        std::lock_guard lock(mutex_);
        return captured_;
    }
    void release() {
        std::lock_guard lock(mutex_);
        released_ = true;
        ready_.notify_all();
    }
    ~DelayedPendingClient() override { release(); }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    bool captured_ = false;
    bool released_ = false;
};

void login(Client& client, unsigned short port, const char* user, const char* device) {
    require(client.connect("127.0.0.1", port), "Call control fixture could not connect");
    require(client.login(user, std::string(user) + "_pw", device).ok,
            "Call control fixture could not authenticate");
}

void verify(unsigned short port) {
    Client alice;
    auto bob = std::make_shared<Client>();
    auto mirror = std::make_shared<DelayedPendingClient>();
    login(alice, port, "alice", "qt-control-alice");
    login(*bob, port, "bob", "qt-control-bob");
    login(*mirror, port, "bob", "qt-control-bob");
    const auto call = alice.call_invite("u_bob", "qt-control-bob", "audio");
    require(call.ok, "The real incoming call could not be created");
    desktop::IncomingCallOptions options;
    options.provider = bob;
    options.actor_user_id = "u_bob";
    desktop::IncomingCallController controller(std::move(options));
    int ringing = 0;
    bool canceled = false;
    controller.changed = [&](const auto& state) {
        ringing += state.state == "ringing";
        canceled = state.state == "canceled";
    };
    await([&] { return ringing > 0; });
    require(alice.call_end(call.call_id).ok, "Recovered ringing call could not end");
    await([&] { return canceled; });
    const auto rings_before = ringing;
    controller.observe(call);
    require(ringing == rings_before && controller.latest_state(call.call_id)->state == "canceled",
            "An old ringing snapshot revived a finished call");

    const auto second = alice.call_invite("u_bob", "qt-control-bob", "audio");
    require(second.ok, "The second real incoming call could not be created");
    desktop::IncomingCallOptions delayed_options;
    delayed_options.provider = mirror;
    delayed_options.actor_user_id = "u_bob";
    desktop::IncomingCallController delayed(std::move(delayed_options));
    int stale_rings = 0;
    bool accepted_elsewhere = false;
    delayed.changed = [&](const auto& state) {
        stale_rings += state.state == "ringing";
        accepted_elsewhere = state.state == "accepted" && state.session_ownership_known && !state.owned_here;
    };
    await([&] { return mirror->captured(); });
    const auto release = qScopeGuard([&] { mirror->release(); });
    require(bob->call_accept(second.call_id).ok, "The accepting login could not answer");
    const auto elsewhere = mirror->get_call(second.call_id);
    require(elsewhere.ok && !elsewhere.owned_here, "A matching device ID stole session ownership");
    delayed.observe(elsewhere);
    mirror->release();
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < 2300) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    require(accepted_elsewhere && stale_rings == 0 && delayed.latest_state(second.call_id)->state == "accepted",
            "A delayed pending response revived a call accepted by another login");
    require(alice.call_end(second.call_id).ok, "The accepted call could not end");
    std::cout << "[ok] Qt incoming recovery, terminal ordering and same-device login ownership\n";
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 2, "Expected an owned local server port");
        verify(static_cast<unsigned short>(std::stoi(argv[1])));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
