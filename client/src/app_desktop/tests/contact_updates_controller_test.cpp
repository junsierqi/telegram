#include "app_desktop/contacts/contact_updates_controller.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
namespace desktop = telegram_like::client::app_desktop;
namespace backend = telegram_like::client::backend;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void wait(const std::function<bool()>& ready, const char* message = "Scoped contact update fixture timed out") {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(ready(), message);
}

class DelayedBackend final : public telegram_like::client::transport::ControlPlaneClient {
public:
    std::atomic<std::uint64_t> sequence{0};
    std::atomic<int> calls{0};
    std::atomic<int> active{0};
    std::atomic<bool> connected{true};
    std::mutex mutex;
    std::condition_variable changed;
    bool held = false;
    backend::ContactListResult next;

    bool is_connected() const noexcept override { return connected.load(); }
    std::uint64_t contacts_change_sequence() const noexcept override { return sequence.load(); }
    backend::ContactListResult list_contacts() override {
        std::unique_lock lock(mutex);
        const auto result = next;
        ++calls;
        ++active;
        changed.wait(lock, [this] { return !held; });
        --active;
        return result;
    }
    void set(std::string name, bool hold = false, bool ok = true) {
        std::lock_guard lock(mutex);
        next = {};
        next.ok = ok;
        if (ok) {
            backend::ContactEntry contact;
            contact.user_id = "u_bob";
            contact.display_name = std::move(name);
            next.contacts.push_back(std::move(contact));
        }
        held = hold;
        if (!held) {
            changed.notify_all();
        }
    }
};

void exercise() {
    auto provider = std::make_shared<DelayedBackend>();
    desktop::ContactUpdateContext context{provider, "u_alice", "owned-scope", 1};
    std::vector<std::string> applied;
    auto controller = std::make_unique<desktop::ContactUpdatesController>(
        nullptr, [&] { return context; },
        [&](const auto& result) {
            require(result.ok && result.contacts.size() == 1, "Failed or malformed fixture result applied");
            applied.push_back(result.contacts.front().display_name);
        });
    int scope_resets = 0;
    controller->scope_changed = [&] { ++scope_resets; };
    provider->set("First", true);
    controller->request_refresh();
    wait([&] { return provider->calls == 1; });
    controller->request_refresh();
    provider->set("Next");
    wait([&] { return applied.size() == 1; });
    require(applied.front() == "First" && provider->calls == 1, "Concurrent consumers did not share one read");

    auto closed_page = std::make_unique<QObject>();
    auto retained = std::make_shared<int>(1);
    const std::weak_ptr<int> released = retained;
    controller->observe(closed_page.get(), [] { return true; }, [] { return true; },
                        [retained](const auto&) {});
    retained.reset();
    closed_page.reset();
    controller->poll();
    require(released.expired() && provider->calls == 1,
            "Quiet closed observer retained captured resources or issued a directory read");

    ++context.generation;
    controller->poll();
    require(scope_resets == 1 && provider->calls == 1,
            "A page generation change invalidated an unchanged owner directory");

    provider->set("Stale sequence", true);
    ++provider->sequence;
    controller->poll();
    wait([&] { return provider->calls == 2; });
    ++provider->sequence;
    ++provider->sequence;
    controller->poll();
    provider->set("Newest sequence");
    wait([&] { return applied.size() == 2; });
    require(applied.back() == "Newest sequence" && provider->calls == 3, "Stale query applied or burst not coalesced");

    QObject page;
    bool valid = true;
    bool busy = true;
    int renders = 0;
    controller->observe(&page, [&] { return valid; }, [&] { return !busy; }, [&](const auto&) { ++renders; });
    provider->set("After confirmation");
    ++provider->sequence;
    controller->poll();
    require(provider->calls == 3 && renders == 0, "Busy observer allowed a conflicting refresh");
    busy = false;
    controller->poll();
    wait([&] { return applied.size() == 3; });
    require(applied.back() == "After confirmation" && renders == 1, "Deferred page refresh was lost");

    provider->set("Before local write", true);
    controller->request_refresh();
    wait([&] { return provider->calls == 5; });
    controller->note_local_apply();
    provider->set("After local write");
    wait([&] { return applied.size() == 4; });
    require(applied.back() == "After local write" && provider->calls == 6, "Local ACK lost to an older query");

    provider->set("Old account", true);
    controller->request_refresh();
    wait([&] { return provider->calls == 7; });
    ++context.generation;
    context.actor = "u_bob";
    valid = false;
    provider->set("New account", true);
    controller->request_refresh();
    wait([&] { return provider->calls == 8; });
    provider->set("Unobserved");
    wait([&] { return applied.size() == 5; });
    require(applied.back() == "New account" && renders == 2, "Stale account or closed observer applied");

    QObject retry_page;
    int failures = 0;
    int retry_renders = 0;
    controller->observe(
        &retry_page, [] { return true; }, [] { return true; },
        [&](const auto& result) {
            if (!result.ok) {
                ++failures;
            } else {
                ++retry_renders;
            }
        });
    provider->connected = false;
    provider->set("Failure", false, false);
    controller->request_refresh();
    wait([&] { return provider->calls == 9 && provider->active == 0; },
         "Disconnected provider suppressed the typed contact error and retry");
    provider->connected = true;
    provider->set("Retry");
    wait([&] { return applied.size() == 6; });
    require(applied.back() == "Retry" && provider->calls == 10 && failures == 1 && retry_renders == 1,
            "Failed read erased good state, hid the page error or lost the retry");

    provider->set("Destroyed", true);
    controller->request_refresh();
    wait([&] { return provider->calls == 11; });
    controller.reset();
    provider->set("Released");
    wait([&] { return provider->active == 0; });
    QCoreApplication::processEvents();
    require(applied.size() == 6, "Destroyed controller applied a network callback");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        exercise();
        std::cout << "Scoped contact refresh coalescing/lifetime/error fixtures passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
