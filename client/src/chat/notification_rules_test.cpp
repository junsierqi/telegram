#include "transport/control_plane_client.h"

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using telegram_like::client::transport::parse_notification_rules_event;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string replace(std::string source, const std::string& before, const std::string& after) {
    const auto offset = source.find(before);
    require(offset != std::string::npos, "Parser fixture pattern missing");
    source.replace(offset, before.size(), after);
    return source;
}

std::string event(const std::string& payload) {
    return R"({"type":"notification_rules_changed","actor_user_id":"owned-user","session_id":"owned-session","payload":)" +
           payload + "}";
}

void verify_parser() {
    const std::string payload =
        R"({"revision":7,"account_enabled":false,"account_previews":true,"categories":{"private":true,"groups":false,"channels":true},"category_mutes":{"groups":1234567890000},"exceptions":[{"conversation_id":"owned-chat","category":"private","muted_until_ms":-1,"sound_enabled":false,"preview_enabled":false}]})";
    const auto envelope = event(payload);
    const auto rules = parse_notification_rules_event(envelope, "owned-session", "owned-user");
    require(rules && rules->ok && rules->revision == 7 && !rules->account_enabled && rules->account_previews &&
                !rules->categories.at("groups") && rules->muted_until("groups") == 1234567890000LL &&
                rules->exceptions.size() == 1 && !rules->exceptions[0].sound_enabled &&
                rules->exceptions[0].muted_until_ms == -1 && rules->exceptions[0].preview_enabled == false,
            "Typed notification event lost authoritative fields");
    for (const auto& invalid : {
             std::string("null"),
             std::string("[]"),
             std::string("{"),
             replace(envelope, "notification_rules_changed", "notification_rules_response"),
             replace(envelope, "owned-user", "another-user"),
             replace(envelope, "owned-session", "another-session"),
             event(replace(payload, "\"revision\":7", "\"revision\":-1")),
             event(replace(payload, "\"revision\":7", "\"revision\":0.5")),
             event(replace(payload, "\"revision\":7", "\"revision\":2147483648")),
             event(replace(payload, "\"account_enabled\":false", "\"account_enabled\":null")),
             event(replace(payload, "\"account_previews\":true", "\"account_previews\":\"true\"")),
             event(replace(payload, "\"private\":true", "\"private\":\"true\"")),
             event(replace(payload, "\"channels\":true", "\"unknown\":true")),
             event(replace(payload, "\"category\":\"private\"", "\"category\":\"unknown\"")),
             event(replace(payload, "\"muted_until_ms\":-1", "\"muted_until_ms\":-2")),
             event(replace(payload, "\"sound_enabled\":false", "\"sound_enabled\":null")),
             event(replace(payload, "\"preview_enabled\":false", "\"preview_enabled\":1")),
             event(replace(payload, "\"groups\":1234567890000", "\"groups\":\"invalid\"")),
         }) {
        require(!parse_notification_rules_event(invalid, "owned-session", "owned-user"),
                "Malformed or foreign notification event was accepted");
    }
    require(!parse_notification_rules_event(envelope, "", "owned-user") &&
                !parse_notification_rules_event(envelope, "owned-session", ""),
            "Notification event accepted missing ownership");
}

void verify_sdk(const std::string& host, unsigned short port) {
    namespace backend = telegram_like::client::backend;
    using telegram_like::client::transport::ControlPlaneClient;
    ControlPlaneClient reader;
    ControlPlaneClient writer;
    require(reader.connect(host, port) && writer.connect(host, port), "Owned notification SDK connection failed");
    const auto login = reader.login("alice", "alice_pw", "notification-rules-reader");
    require(login.ok && writer.login("alice", "alice_pw", "notification-rules-writer").ok,
            "Owned notification SDK login failed");
    const auto before = reader.notification_rules();
    require(before.ok, "Initial notification SDK rules missing");
    std::mutex mutex;
    std::condition_variable arrived;
    std::optional<backend::NotificationRules> pushed;
    struct ReaderLifetime {
        ControlPlaneClient& reader;
        ~ReaderLifetime() {
            reader.set_push_handler({});
            reader.disconnect();
        }
    } reader_lifetime{reader};
    reader.set_push_handler([&](const std::string& type, const std::string& envelope) {
        if (type == "notification_rules_changed") {
            auto parsed = parse_notification_rules_event(envelope, reader.session_id(), login.user_id);
            if (parsed) {
                const std::lock_guard lock(mutex);
                pushed = std::move(parsed);
                arrived.notify_one();
            }
        }
    });
    const auto update = [&] {
        return writer.account_settings_update(false, false, "everybody", "contacts", false, false, "system", "", 0, "");
    };
    require(update().ok, "Actual account flags save failed");
    {
        std::unique_lock lock(mutex);
        require(arrived.wait_for(lock, std::chrono::seconds(5), [&] { return pushed.has_value(); }),
                "Actual SDK typed notification push missing");
        require(pushed->revision == before.revision + 1 && !pushed->account_enabled && !pushed->account_previews,
                "Actual SDK account flags/version push inconsistent");
    }
    const auto after = reader.notification_rules();
    require(after.ok && after.revision == before.revision + 1 && !after.account_enabled && !after.account_previews,
            "RPC notification fields differ from pushed account state");
    require(update().ok && reader.notification_rules().revision == after.revision,
            "No-op account save advanced notification revision");
    backend::NotificationRulesUpdate stale;
    stale.revision = before.revision;
    stale.category = "private";
    stale.enabled = false;
    const auto rejected = reader.notification_rules(stale);
    require(!rejected.ok && rejected.error_code == "notification_rules_conflict",
            "Actual SDK old notification update did not conflict");
    writer.disconnect();
    std::cout << "actual Qt-free SDK notification push/version/conflict ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        verify_parser();
        if (argc == 3) {
            verify_sdk(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        } else {
            require(argc == 1, "Expected optional owned host and port");
        }
        std::cout << "notification rules parser ownership and malformed payload checks ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
