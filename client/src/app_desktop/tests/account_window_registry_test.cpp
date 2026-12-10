#include "app_desktop/accounts/account_window_registry.h"

#include <QCoreApplication>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using telegram_like::client::app_desktop::AccountWindowRegistry;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void duplicate_and_rebind() {
    AccountWindowRegistry registry;
    QObject first;
    QObject second;
    require(!registry.bind({}, &first) && !registry.bind("alice", nullptr), "Invalid binding was accepted");
    require(registry.bind("alice", &first) && registry.bind("bob", &second), "Primary binding failed");
    require(!registry.bind("alice", &second) && registry.find("bob") == &second
                && registry.account_key(&second) == "bob",
            "Duplicate account displaced either original primary");
    require(registry.bind("alice", &first) && registry.windows().size() == 2,
            "Idempotent primary binding duplicated a window");
    require(registry.bind("charlie", &second) && !registry.find("bob")
                && registry.find("alice") == &first && registry.find("charlie") == &second,
            "Rebinding changed an unrelated primary or retained the old identity");
}

void destruction_and_focus() {
    AccountWindowRegistry registry;
    auto first = std::make_unique<QObject>();
    QObject second;
    QObject unrelated;
    require(registry.bind("alice", first.get()) && registry.bind("bob", &second), "Primary binding failed");
    registry.note_active(first.get());
    registry.note_active(&unrelated);
    require(registry.last_active() == first.get(), "Unbound dialog displaced the active primary");
    first.reset();
    require(!registry.find("alice") && !registry.last_active() && registry.find("bob") == &second,
            "Destroyed primary retained its pin or removed another binding");
    registry.note_active(&second);
    registry.unbind(&unrelated);
    require(registry.last_active() == &second, "Foreign unbind removed active ownership");
    registry.unbind(&second);
    require(registry.windows().empty() && !registry.last_active(), "Explicit close retained a primary binding");
}

void reentrant_destruction() {
    AccountWindowRegistry registry;
    QObject replacement;
    auto original = std::make_unique<QObject>();
    bool rebound = false;
    QObject::connect(original.get(), &QObject::destroyed, &replacement, [&] {
        rebound = registry.bind("alice", &replacement);
    });
    require(registry.bind("alice", original.get()), "Original primary binding failed");
    original.reset();
    require(rebound && registry.find("alice") == &replacement
                && registry.account_key(&replacement) == "alice" && registry.windows().size() == 1,
            "Late destruction erased a newly rebound primary");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::cout << "[qt] compiled " << QT_VERSION_STR << " runtime " << qVersion() << '\n';
    try {
        duplicate_and_rebind();
        destruction_and_focus();
        reentrant_destruction();
        std::cout << "[ok] primary window identity/lifetime 3/3; QObject fixtures, no native/service claim\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
