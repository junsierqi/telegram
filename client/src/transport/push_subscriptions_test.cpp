#include "backend/push_subscriptions.h"
#include "transport/control_plane_client.h"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <type_traits>

namespace {
using telegram_like::client::backend::PushSubscription;
using telegram_like::client::backend::PushSubscriptions;
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void registry_boundaries() {
    static_assert(!std::is_copy_constructible_v<PushSubscription>);
    static_assert(std::is_nothrow_move_constructible_v<PushSubscription>);
    PushSubscriptions events;
    int first = 0, second = 0;
    require(!events.subscribe({}), "Empty handler subscribed");
    auto a = events.subscribe([&](const auto& type, const auto& body) {
        require(type == "update" && body == "body", "Event changed");
        ++first;
    });
    auto b = events.subscribe([&](const auto&, const auto&) { ++second; });
    events.dispatch("update", "body");
    require(first == 1 && second == 1, "Listener fanout failed");
    auto moved = std::move(a);
    require(!a && moved, "Moved token ownership failed");
    b = std::move(moved);
    events.dispatch("update", "body");
    require(first == 2 && second == 1 && !moved, "Assignment retained old listener");
    b.reset();
    events.dispatch("update", "body");
    require(first == 2 && second == 1, "Canceled listener invoked");

    PushSubscription self, later, added;
    int calls = 0, suppressed = 0, additions = 0;
    self = events.subscribe([&](const auto&, const auto&) {
        ++calls;
        self.reset();
        later.reset();
        added = events.subscribe([&](const auto&, const auto&) { ++additions; });
    });
    later = events.subscribe([&](const auto&, const auto&) { ++suppressed; });
    auto throwing = events.subscribe([](const auto&, const auto&) { throw std::runtime_error("Owned fixture"); });
    int survivor = 0;
    auto surviving = events.subscribe([&](const auto&, const auto&) { ++survivor; });
    events.dispatch("update", "body");
    require(calls == 1 && suppressed == 0 && additions == 0 && survivor == 1,
            "Reentrant cancellation/addition/exception isolation failed");
    events.dispatch("update", "body");
    require(calls == 1 && additions == 1 && survivor == 2, "Next dispatch ownership failed");
    events.clear();
    require(!throwing && !surviving && !added, "Clear left active tokens");
    events.dispatch("update", "body");
    require(survivor == 2, "Cleared registry dispatched");

    PushSubscription orphan;
    {
        PushSubscriptions scoped;
        orphan = scoped.subscribe([](const auto&, const auto&) {});
    }
    require(!orphan, "Token outlived active provider state");
    orphan.reset();

    std::promise<void> entered, finish;
    auto finish_signal = finish.get_future().share();
    std::atomic<int> completed{0};
    auto blocked = events.subscribe([&](const auto&, const auto&) {
        entered.set_value();
        finish_signal.wait();
        ++completed;
    });
    std::thread dispatch([&] { events.dispatch("update", "body"); });
    entered.get_future().wait();
    blocked.reset();
    events.clear();
    finish.set_value();
    dispatch.join();
    events.dispatch("update", "body");
    require(completed == 1, "Already admitted callback did not finish exactly once");

    std::atomic<bool> stop{false};
    std::atomic<int> count{0};
    std::thread racing([&] {
        while (!stop.load()) {
            events.dispatch("update", "body");
        }
    });
    for (int index = 0; index < 1000; ++index) {
        auto token = events.subscribe([&](const auto&, const auto&) { ++count; });
        token.reset();
    }
    stop.store(true);
    racing.join();
    auto stable = count.load();
    events.dispatch("update", "body");
    require(count == stable, "Concurrent cancellation retained callbacks");
    std::cout << "Portable fanout/move/cancel/reentrancy/exception/inflight/concurrency boundaries passed\n";
}

void wait_for(std::atomic<int>& count, int expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (count.load() < expected && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(count == expected, "Real service event count mismatch");
}

void sdk_integration(const std::string& host, unsigned short port) {
    ControlPlaneClient writer, observer, foreign;
    require(!observer.subscribe_push([](const auto&, const auto&) {}), "Unauthenticated listener accepted");
    for (auto* client : {&writer, &observer, &foreign}) {
        require(client->connect(host, port), "Owned SDK connect failed");
    }
    require(!observer.subscribe_push([](const auto&, const auto&) {}), "Connected unauthenticated listener accepted");
    require(writer.login("alice", "alice_pw", "fanout-writer").ok &&
                observer.login("alice", "alice_pw", "fanout-observer").ok &&
                foreign.login("bob", "bob_pw", "fanout-foreign").ok,
            "Owned SDK login failed");
    std::atomic<int> legacy{0}, replacement{0}, first{0}, second{0}, stranger{0};
    auto handler = [](std::atomic<int>& counter) {
        return [&counter](const std::string& type, const std::string&) {
            if (type == "contacts_changed") {
                ++counter;
            }
        };
    };
    observer.set_push_handler(handler(legacy));
    auto a = observer.subscribe_push(handler(first));
    auto b = observer.subscribe_push(handler(second));
    auto outsider = foreign.subscribe_push(handler(stranger));
    auto throwing = observer.subscribe_push([](const auto& type, const auto&) {
        if (type == "contacts_changed") {
            throw std::runtime_error("Owned independent view failure");
        }
    });
    require(a && b && outsider && throwing, "Authenticated subscription missing");
    require(writer.add_contact_with_alias("u_bob", "Fanout before").ok, "Real contact add failed");
    wait_for(first, 1);
    wait_for(second, 1);
    wait_for(legacy, 1);
    a.reset();
    observer.set_push_handler(handler(replacement));
    require(writer.edit_contact("u_bob", "Fanout after").ok, "Real contact edit failed");
    wait_for(second, 2);
    wait_for(replacement, 1);
    require(first == 1 && legacy == 1 && stranger == 0, "Cancellation/legacy replacement/account privacy failed");
    auto contacts = observer.list_contacts();
    require(contacts.ok && contacts.contacts.size() == 1 && contacts.contacts.front().display_name == "Fanout after",
            "Real durable contact state mismatch");
    require(observer.login("bob", "bob_pw", "fanout-switch").ok && !b && !throwing,
            "Account rebind retained subscriptions");
    auto current = observer.subscribe_push(handler(second));
    require(static_cast<bool>(current), "New identity could not subscribe");
    require(writer.remove_contact("u_bob").ok, "Real contact removal failed");
    require(observer.list_contacts().ok && foreign.list_contacts().ok && second == 2 && stranger == 0,
            "Former owner event leaked to switched account");
    observer.disconnect();
    require(!current && !observer.subscribe_push(handler(second)), "Disconnect retained an active subscription");
    require(observer.connect(host, port), "Owned reconnect failed");
    require(!observer.subscribe_push(handler(second)), "Reconnect trusted stale authenticated fields");
    require(observer.login("alice", "alice_pw", "fanout-reconnected").ok, "Reconnect authentication failed");
    auto reconnected = observer.subscribe_push(handler(second));
    require(static_cast<bool>(reconnected), "Reauthenticated connection could not subscribe");
    require(writer.add_contact("u_bob").ok, "Reconnect contact add failed");
    wait_for(second, 3);
    require(writer.remove_contact("u_bob").ok, "Reconnect contact removal failed");
    wait_for(second, 4);
    observer.disconnect();
    require(!reconnected, "Reconnect token survived disconnect");
    foreign.disconnect();
    writer.disconnect();
    std::cout << "Real SDK owner-only fanout/legacy/cancel/rebind/disconnect/reconnect/durable contacts passed\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        registry_boundaries();
        if (argc == 3) {
            sdk_integration(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        } else {
            require(argc == 1, "Expected optional owned SDK host/port");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
