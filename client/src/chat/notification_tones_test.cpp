#include "transport/control_plane_client.h"
#include "shared/protocol/errors.h"

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <stdexcept>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::parse_notification_tones_event;
namespace backend = telegram_like::client::backend;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string changed(std::string value, const std::string& before, const std::string& after) {
    const auto position = value.find(before);
    require(position != std::string::npos, "Catalogue parser fixture pattern missing");
    value.replace(position, before.size(), after);
    return value;
}

std::string event(const std::string& payload) {
    return R"({"type":"notification_tones_changed","session_id":"owned-session","actor_user_id":"owned-user","payload":)" +
           payload + "}";
}

void verify_parser() {
    const std::string tone =
        R"({"tone_id":"tone_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","file_name":"owned.mp3","mime_type":"audio/mpeg","size_bytes":3,"duration_ms":250,"sha256":")" +
        std::string(64, 'b') + R"(","created_at_ms":123})";
    const std::string catalog =
        R"({"revision":7,"upload_available":true,"limits":{"max_size_bytes":102400,"max_duration_ms":5000,"max_saved_count":100},"tones":[)" +
        tone + "]}";
    const auto parsed = parse_notification_tones_event(event(catalog), "owned-session", "owned-user");
    require(parsed && parsed->ok && parsed->revision == 7 && parsed->upload_available && parsed->tones.size() == 1 &&
                parsed->tones[0].size_bytes == 3 && parsed->tones[0].file_name == "owned.mp3",
            "Typed catalogue event lost metadata or limits");
    for (const auto& invalid : {
             std::string("null"),
             std::string("{"),
             changed(event(catalog), "owned-session", "foreign-session"),
             changed(event(catalog), "owned-user", "foreign-user"),
             changed(event(catalog), "notification_tones_changed", "notification_tones_response"),
             event(changed(catalog, "\"revision\":7", "\"revision\":-1")),
             event(changed(catalog, "\"revision\":7", "\"revision\":0.5")),
             event(changed(catalog, "\"revision\":7", "\"revision\":2147483648")),
             event(changed(catalog, "\"upload_available\":true", "\"upload_available\":1")),
             event(changed(catalog, "\"max_size_bytes\":102400", "\"max_size_bytes\":102401")),
             event(changed(catalog, "\"max_duration_ms\":5000", "\"max_duration_ms\":0")),
             event(changed(catalog, "\"max_saved_count\":100", "\"max_saved_count\":true")),
             event(changed(catalog, "\"size_bytes\":3", "\"size_bytes\":0")),
             event(changed(catalog, "\"duration_ms\":250", "\"duration_ms\":5001")),
             event(changed(catalog, "\"file_name\":\"owned.mp3\"", "\"file_name\":\"../owned.mp3\"")),
             event(changed(catalog, "audio/mpeg", "image/png")),
             event(changed(catalog, std::string(64, 'b'), "invalid-hash")),
             event(changed(catalog, "tone_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "foreign-id")),
             event(changed(catalog, tone + "]", tone + ',' + tone + ']')),
         }) {
        require(!parse_notification_tones_event(invalid, "owned-session", "owned-user"),
                "Malformed or foreign catalogue event accepted");
    }
    require(!parse_notification_tones_event(event(catalog), "", "owned-user") &&
                !parse_notification_tones_event(event(catalog), "owned-session", ""),
            "Unauthenticated catalogue event accepted");
    using namespace telegram_like::shared::protocol;
    for (const auto code : {ErrorCode::kNotificationToneInvalid, ErrorCode::kNotificationToneTooBig,
                            ErrorCode::kNotificationToneTooLong, ErrorCode::kNotificationToneLimit,
                            ErrorCode::kNotificationToneUnavailable, ErrorCode::kNotificationToneNotFound}) {
        require(error_code_from_wire(to_wire(code)) == code, "Shared notification error mapping changed");
    }
}

void verify_sdk(const std::string& host, unsigned short port, const std::string& file_name,
                const std::string& voice_message_id) {
    std::ifstream file(file_name, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    require(!contents.empty(), "Owned SDK sound fixture missing");
    ControlPlaneClient reader, writer, foreign;
    require(reader.connect(host, port) && writer.connect(host, port) && foreign.connect(host, port),
            "Owned SDK service unavailable");
    const auto login = reader.login("alice", "alice_pw", "owned-tone-sdk-reader");
    require(login.ok && writer.login("alice", "alice_pw", "owned-tone-sdk-writer").ok &&
                foreign.login("bob", "bob_pw", "owned-tone-sdk-foreign").ok,
            "Owned SDK login failed");
    std::mutex mutex;
    std::condition_variable arrived;
    int pushed_revision = 0;
    struct ReaderLifetime {
        ControlPlaneClient& reader;
        ~ReaderLifetime() {
            reader.set_push_handler({});
            reader.disconnect();
        }
    } lifetime{reader};
    reader.set_push_handler([&](const std::string& type, const std::string& envelope) {
        if (type == "notification_tones_changed") {
            if (const auto result = parse_notification_tones_event(envelope, login.session_id, login.user_id)) {
                const std::lock_guard lock(mutex);
                pushed_revision = result->revision;
                arrived.notify_one();
            }
        }
    });
    const auto wait_revision = [&](int revision) {
        std::unique_lock lock(mutex);
        require(arrived.wait_for(lock, std::chrono::seconds(5), [&] { return pushed_revision >= revision; }),
                "Actual account-bound catalogue push missing");
    };
    const auto empty = reader.notification_tones();
    require(empty.ok && empty.revision == 0 && empty.tones.empty() && empty.upload_available,
            "Actual catalogue capability missing");
    const auto uploaded = writer.upload_notification_tone("owned-sdk.mp3", "audio/mpeg", contents);
    require(uploaded.ok && uploaded.catalog.ok && uploaded.catalog.revision == 1 && uploaded.catalog.tones.size() == 1,
            "Actual typed sound upload failed");
    wait_revision(1);
    const auto id = uploaded.tone.tone_id;
    const auto bytes = reader.notification_tone(id);
    require(bytes.ok && bytes.contents == contents && bytes.tone.sha256 == uploaded.tone.sha256,
            "Typed sound bytes/metadata changed");
    require(writer.upload_notification_tone("duplicate.mp3", "audio/mpeg", contents).catalog.revision == 1,
            "Upload retry created another catalogue entry");
    require(!foreign.notification_tone(id).ok && foreign.remove_notification_tone(id).tones.empty() &&
                reader.notification_tone(id).ok,
            "Foreign account read or deleted owned audio");

    backend::NotificationRulesUpdate change;
    change.revision = reader.notification_rules().revision;
    change.category = "private";
    change.category_sound_enabled = true;
    change.category_tone_id = id;
    auto rules = writer.notification_rules(change);
    require(rules.ok && rules.category_tone_id("private") == id &&
                rules.conversation_tone_id("conv_alice_bob", "private") == id,
            "Typed category sound selection did not persist");
    backend::NotificationException peer;
    peer.conversation_id = "conv_alice_bob";
    peer.category = "private";
    peer.muted_until_ms = 0;
    peer.tone_id = std::string();
    backend::NotificationRulesUpdate exception;
    exception.revision = rules.revision;
    exception.exceptions = {peer};
    rules = writer.notification_rules(exception);
    require(rules.ok && rules.conversation_tone_id(peer.conversation_id, "private").empty(),
            "Explicit peer Default inherited category custom tone");
    peer.inherit_sound = true;
    peer.tone_id.reset();
    exception.revision = rules.revision;
    exception.exceptions = {peer};
    rules = writer.notification_rules(exception);
    require(rules.ok && rules.conversation_tone_id(peer.conversation_id, "private") == id,
            "Typed peer inheritance lost category custom tone");
    peer.inherit_sound = false;
    peer.tone_id = id;
    exception.revision = rules.revision;
    exception.exceptions = {peer};
    rules = writer.notification_rules(exception);
    require(rules.ok && rules.exceptions[0].tone_id == id, "Typed explicit peer custom tone missing");
    peer.tone_id.reset();
    peer.preview_enabled = false;
    exception.revision = rules.revision;
    exception.exceptions = {peer};
    rules = writer.notification_rules(exception);
    require(rules.ok && rules.exceptions[0].tone_id == id, "Legacy typed preview edit discarded selected tone");
    const auto removed = writer.remove_notification_tone(id);
    require(removed.ok && removed.revision == 2 && removed.tones.empty(), "Typed delete failed");
    wait_revision(2);
    const auto reset = reader.notification_rules();
    require(reset.ok && reset.revision == rules.revision + 1 && reset.category_tones.empty() &&
                !reset.exceptions[0].tone_id && !reader.notification_tone(id).ok,
            "Deleting custom tone did not atomically reset typed references");
    const auto voice = writer.save_notification_tone("conv_alice_bob", voice_message_id);
    require(voice.ok && voice.tone.mime_type == "audio/ogg" && voice.catalog.revision == 3 &&
                reader.notification_tone(voice.tone.tone_id).ok,
            "Typed chat voice Save for Notifications failed");
    require(writer.remove_notification_tone(voice.tone.tone_id).revision == 4, "Typed saved voice removal failed");
    writer.disconnect();
    foreign.disconnect();
    std::cout << "actual Qt-free custom tone catalogue/RPC/bytes/push/owner/rules/voice ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        verify_parser();
        if (argc == 5) {
            verify_sdk(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), argv[3], argv[4]);
        } else {
            require(argc == 1, "Expected optional owned host/port/MP3 fixture/voice message ID");
        }
        std::cout << "notification tone parser ownership/limits/malformed payload checks ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
