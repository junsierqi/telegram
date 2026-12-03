#include "transport/control_plane_client.h"
#include "shared/protocol/errors.h"

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::parse_reaction_notification_settings_event;
namespace backend = telegram_like::client::backend;
using Source = backend::ReactionNotificationSource;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string changed(std::string value, const std::string& before, const std::string& after) {
    const auto position = value.find(before);
    require(position != std::string::npos, "Parser fixture pattern missing");
    value.replace(position, before.size(), after);
    return value;
}

void verify_parser() {
    const std::string event =
        R"({"type":"reaction_notification_settings_changed","session_id":"owned-session","actor_user_id":"owned-user","payload":{"revision":7,"messages_from":1,"poll_votes_from":0,"show_previews":false}})";
    const auto parsed = parse_reaction_notification_settings_event(event, "owned-session", "owned-user");
    require(parsed && parsed->ok && parsed->revision == 7 && parsed->messages_from == Source::Contacts &&
                parsed->poll_votes_from == Source::Nobody && !parsed->show_previews && parsed->enabled(),
            "Typed preference event lost fields or enabled semantics");
    for (const auto& invalid : {
             std::string("null"),
             std::string("{"),
             changed(event, "owned-session", "foreign-session"),
             changed(event, "owned-user", "foreign-user"),
             changed(event, "reaction_notification_settings_changed", "notification_rules_changed"),
             changed(event, "\"messages_from\":1", "\"messages_from\":true"),
             changed(event, "\"messages_from\":1", "\"messages_from\":3"),
             changed(event, "\"messages_from\":1", "\"messages_from\":1.5"),
             changed(event, "\"poll_votes_from\":0", "\"poll_votes_from\":-1"),
             changed(event, "\"poll_votes_from\":0", "\"poll_votes_from\":\"0\""),
             changed(event, "\"revision\":7", "\"revision\":2147483648"),
             changed(event, "\"revision\":7", "\"revision\":false"),
             changed(event, "\"show_previews\":false", "\"show_previews\":0"),
             changed(event, ",\"show_previews\":false", ""),
         }) {
        require(!parse_reaction_notification_settings_event(invalid, "owned-session", "owned-user"),
                "Malformed or foreign preference event accepted");
    }
    require(!parse_reaction_notification_settings_event(event, "", "owned-user") &&
                !parse_reaction_notification_settings_event(event, "owned-session", ""),
            "Unauthenticated preference event accepted");
    using telegram_like::shared::protocol::error_code_from_wire;
    using telegram_like::shared::protocol::ErrorCode;
    using telegram_like::shared::protocol::to_wire;
    require(error_code_from_wire(to_wire(ErrorCode::kReactionNotificationSettingsConflict)) ==
                ErrorCode::kReactionNotificationSettingsConflict,
            "Appended conflict error lost its wire identity");
    std::cout << "reaction preference parser ownership/types/limits/error checks ok\n";
}

struct ReaderLifetime {
    ControlPlaneClient& reader;
    ~ReaderLifetime() {
        reader.set_push_handler({});
        reader.disconnect();
    }
};

void verify_sdk(const std::string& host, int port) {
    ControlPlaneClient reader, writer, foreign;
    require(reader.connect(host, port) && writer.connect(host, port) && foreign.connect(host, port),
            "Owned preference service unavailable");
    const auto login = reader.login("alice", "alice_pw", "owned-reaction-sdk-reader");
    require(login.ok && writer.login("alice", "alice_pw", "owned-reaction-sdk-writer").ok &&
                foreign.login("bob", "bob_pw", "owned-reaction-sdk-foreign").ok,
            "Owned SDK login failed");
    std::mutex mutex;
    std::condition_variable arrived;
    int pushed_revision = 0, pushes = 0, foreign_pushes = 0;
    ReaderLifetime lifetime{reader}, foreign_lifetime{foreign};
    reader.set_push_handler([&](const std::string& type, const std::string& envelope) {
        if (type == "reaction_notification_settings_changed") {
            if (const auto result =
                    parse_reaction_notification_settings_event(envelope, login.session_id, login.user_id)) {
                const std::lock_guard lock(mutex);
                pushed_revision = result->revision;
                ++pushes;
                arrived.notify_one();
            }
        }
    });
    foreign.set_push_handler([&](const std::string& type, const std::string&) {
        if (type == "reaction_notification_settings_changed") {
            const std::lock_guard lock(mutex);
            ++foreign_pushes;
        }
    });
    const auto wait_revision = [&](int revision) {
        std::unique_lock lock(mutex);
        require(arrived.wait_for(lock, std::chrono::seconds(5), [&] { return pushed_revision >= revision; }),
                "Actual owner-bound preference push missing");
    };
    const auto initial = reader.reaction_notification_settings();
    require(initial.ok && initial.revision == 0 && initial.messages_from == Source::Everyone &&
                initial.poll_votes_from == Source::Everyone && initial.show_previews && initial.enabled(),
            "Actual SDK defaults changed");
    backend::ReactionNotificationSettingsUpdate change;
    change.messages_from = Source::Contacts;
    auto saved = writer.reaction_notification_settings(change);
    require(saved.ok && saved.revision == 1 && saved.messages_from == Source::Contacts &&
                saved.poll_votes_from == Source::Everyone && saved.show_previews,
            "Actual typed partial preference update failed");
    wait_revision(1);
    change.revision = 1;
    require(writer.reaction_notification_settings(change).revision == 1, "No-op advanced revision");
    require(reader.reaction_notification_settings().revision == 1, "Actual reader lost device update");
    backend::ReactionNotificationSettingsUpdate conflict;
    conflict.show_previews = false;
    require(writer.reaction_notification_settings(conflict).error_code == "reaction_notification_settings_conflict",
            "Stale preference update did not conflict");
    change.messages_from = static_cast<Source>(3);
    require(writer.reaction_notification_settings(change).error_code == "invalid_input_payload",
            "Invalid audience accepted by the actual service");
    backend::ReactionNotificationSettingsUpdate partial;
    partial.revision = 1;
    partial.poll_votes_from = Source::Nobody;
    partial.show_previews = false;
    saved = writer.reaction_notification_settings(partial);
    require(saved.ok && saved.revision == 2 && saved.messages_from == Source::Contacts &&
                saved.poll_votes_from == Source::Nobody && !saved.show_previews && saved.enabled(),
            "Typed zero/false partial fields were omitted or rewrote unrelated settings");
    wait_revision(2);
    backend::ReactionNotificationSettingsUpdate master;
    master.revision = 2;
    master.messages_from = Source::Nobody;
    master.poll_votes_from = Source::Nobody;
    saved = writer.reaction_notification_settings(master);
    require(saved.ok && saved.revision == 3 && !saved.enabled() && !saved.show_previews,
            "Master Off did not persist both None values");
    wait_revision(3);
    master.revision = 3;
    master.messages_from = Source::Everyone;
    master.poll_votes_from = Source::Everyone;
    saved = writer.reaction_notification_settings(master);
    require(saved.ok && saved.revision == 4 && saved.enabled() && !saved.show_previews,
            "Master On did not preserve sender visibility");
    wait_revision(4);
    require(foreign.reaction_notification_settings().revision == 0, "Owned preferences leaked into another account");
    {
        const std::lock_guard lock(mutex);
        require(pushes == 4 && foreign_pushes == 0, "No-op/failure pushed or owner updates leaked");
    }
    std::cout << "actual Qt-free reaction preference RPC/push/defaults/partial/no-op/conflict/owner/master ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        verify_parser();
        if (argc == 3) {
            verify_sdk(argv[1], std::stoi(argv[2]));
        } else {
            require(argc == 1, "Expected no arguments or owned host/port");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
