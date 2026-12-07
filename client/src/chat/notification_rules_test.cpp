#include "transport/control_plane_client.h"
#include "notifications/notification_policy.h"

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
    const auto inherited_payload =
        replace(payload, "\"revision\":7",
                "\"revision\":7,\"category_sounds\":{\"private\":false,\"groups\":true,\"channels\":true}");
    const auto inherited = parse_notification_rules_event(
        event(replace(inherited_payload, "\"sound_enabled\":false", "\"sound_enabled\":true,\"inherit_sound\":true")),
        "owned-session", "owned-user");
    require(inherited && !inherited->category_sound_enabled("private") &&
                !inherited->conversation_sound_enabled("owned-chat", "private"),
            "Typed push did not resolve inherited category silence");
    for (const auto& invalid : {
             event(replace(inherited_payload, "\"category_sounds\":{", "\"category_sounds\":null,\"ignored\":{")),
             event(replace(inherited_payload, "\"private\":false", "\"private\":null")),
             event(replace(inherited_payload, "\"sound_enabled\":false",
                           "\"sound_enabled\":false,\"inherit_sound\":null")),
         }) {
        require(!parse_notification_rules_event(invalid, "owned-session", "owned-user"),
                "Malformed category/inheritance sound policy was accepted");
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
    backend::NotificationRulesUpdate category_sound;
    category_sound.revision = after.revision;
    category_sound.category = "private";
    category_sound.category_sound_enabled = false;
    auto tones = reader.notification_rules(category_sound);
    require(tones.ok && tones.revision == 2 && !tones.category_sound_enabled("private"),
            "SDK category sound selection was not saved");
    backend::NotificationException entry;
    entry.conversation_id = "conv_alice_bob";
    entry.category = "private";
    entry.inherit_sound = true;
    backend::NotificationRulesUpdate peer_sound;
    peer_sound.revision = tones.revision;
    peer_sound.exceptions = {entry};
    tones = reader.notification_rules(peer_sound);
    require(tones.ok && tones.revision == 3 && tones.exceptions.size() == 1 && tones.exceptions[0].inherit_sound &&
                !tones.exceptions[0].sound_enabled &&
                !tones.conversation_sound_enabled(entry.conversation_id, "private"),
            "SDK lost inherited category no-sound policy");
    entry.inherit_sound = false;
    entry.sound_enabled = true;
    peer_sound.revision = tones.revision;
    peer_sound.exceptions = {entry};
    tones = reader.notification_rules(peer_sound);
    require(tones.ok && tones.revision == 4 && tones.conversation_sound_enabled(entry.conversation_id, "private"),
            "SDK explicit peer sound did not override category silence");
    category_sound.revision = tones.revision;
    category_sound.category_sound_enabled = true;
    tones = reader.notification_rules(category_sound);
    require(tones.ok && tones.revision == 5, "SDK category default sound failed");
    entry.sound_enabled = false;
    peer_sound.revision = tones.revision;
    peer_sound.exceptions = {entry};
    tones = reader.notification_rules(peer_sound);
    require(tones.ok && tones.revision == 6 && !tones.conversation_sound_enabled(entry.conversation_id, "private"),
            "SDK explicit peer silence did not override category sound");
    entry.inherit_sound = true;
    peer_sound.revision = tones.revision;
    peer_sound.exceptions = {entry};
    tones = reader.notification_rules(peer_sound);
    require(tones.ok && tones.revision == 7 && tones.conversation_sound_enabled(entry.conversation_id, "private"),
            "SDK did not restore inherited sound");
    category_sound.revision = tones.revision;
    category_sound.category_sound_enabled = false;
    tones = reader.notification_rules(category_sound);
    require(tones.ok && tones.revision == 8 && !tones.conversation_sound_enabled(entry.conversation_id, "private"),
            "SDK category change did not update inherited peer sound");
    const auto muted = writer.set_conversation_mute(entry.conversation_id, -1);
    require(muted.ok && muted.preferences_state && muted.preferences_state->muted_until_ms == -1
        && muted.preferences_state->version == 1, "SDK explicit mute lost its canonical private preference state");
    const auto muted_rules = reader.notification_rules();
    require(muted_rules.ok && muted_rules.revision == tones.revision + 1,
            "SDK explicit mute did not advance coherent notification rules");
    {
        std::unique_lock lock(mutex);
        require(arrived.wait_for(lock, std::chrono::seconds(5), [&] {
            return pushed && pushed->revision == muted_rules.revision;
        }), "SDK explicit mute did not publish private typed notification rules");
        require(telegram_like::client::notifications::peer_mute_policy(
            &*pushed, entry.conversation_id, "private", -1, 0).muted,
            "Portable policy disagreed with the accepted SDK mute push");
    }
    auto peer_unmute = entry;
    peer_unmute.muted_until_ms = 0;
    backend::NotificationRulesUpdate unmute_request;
    unmute_request.revision = muted_rules.revision;
    unmute_request.exceptions = {peer_unmute};
    const auto unmuted_rules = writer.notification_rules(unmute_request);
    require(unmuted_rules.ok && unmuted_rules.revision == muted_rules.revision + 1,
            "SDK rule unmute did not reconcile the old scalar mute");
    const auto synchronized = reader.conversation_sync();
    bool scalar_cleared = false;
    for (const auto& peer : synchronized.conversations) {
        if (peer.conversation_id == entry.conversation_id) {
            scalar_cleared = peer.muted_until_ms == 0;
        }
    }
    require(synchronized.ok && scalar_cleared, "SDK rule unmute left a conflicting scalar preference on reload");
    backend::NotificationRulesUpdate category_off;
    category_off.revision = unmuted_rules.revision;
    category_off.category = "private";
    category_off.enabled = false;
    const auto disabled = writer.notification_rules(category_off);
    require(disabled.ok && !telegram_like::client::notifications::peer_mute_policy(
        &disabled, entry.conversation_id, "private", 0, 0).muted,
        "Portable SDK explicit unmute did not override category mute");
    backend::NotificationRulesUpdate reset_peer;
    reset_peer.revision = disabled.revision;
    peer_unmute.remove = true;
    reset_peer.exceptions = {peer_unmute};
    const auto inherited = writer.notification_rules(reset_peer);
    require(inherited.ok && telegram_like::client::notifications::peer_mute_policy(
        &inherited, entry.conversation_id, "private", 0, 0).muted,
        "SDK reset did not restore category inheritance");
    const auto restored_unmute = writer.set_conversation_mute(entry.conversation_id, 0);
    const auto final_rules = reader.notification_rules();
    require(restored_unmute.ok && restored_unmute.preferences_state
        && restored_unmute.preferences_state->version == 2 && final_rules.ok
        && final_rules.revision == inherited.revision + 1
        && !telegram_like::client::notifications::peer_mute_policy(
            &final_rules, entry.conversation_id, "private", 0, 0).muted,
        "SDK inherited unmute did not preserve scalar no-op version and update effective policy");
    std::cout << "actual Qt-free SDK coherent mute/rule/reset/private push and portable policy ok\n";
    {
        ControlPlaneClient legacy;
        require(legacy.connect(host, port) && legacy.login("bob", "bob_pw", "notification-legacy-deadlines").ok,
                "Owned legacy deadline SDK login failed");
        const std::string peer("conv_alice_bob");
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto expired = legacy.set_conversation_mute(peer, now_ms - 1000);
        require(expired.ok && expired.preferences_state && expired.preferences_state->version == 1,
                "SDK could not establish its legitimate expired scalar deadline");
        require(legacy.conversation_sync().ok, "SDK expired scalar cleanup snapshot failed");
        auto existing = legacy.notification_rules();
        require(existing.ok && existing.exceptions.size() == 1, "SDK expired deadline rule missing");
        auto carried = existing.exceptions.front();
        carried.inherit_sound = false;
        carried.sound_enabled = false;
        backend::NotificationRulesUpdate sound_only;
        sound_only.revision = existing.revision;
        sound_only.exceptions = {carried};
        const auto expired_sound = legacy.notification_rules(sound_only);
        require(expired_sound.ok && expired_sound.revision == existing.revision + 1,
                "SDK sound-only save rejected its unchanged expired deadline");
        const auto expired_reset = legacy.set_conversation_mute(peer, 0);
        require(expired_reset.ok && expired_reset.preferences_state && expired_reset.preferences_state->version == 1,
                "SDK sound-only save recreated an expired scalar or advanced its watermark");
        const auto long_until = now_ms + 400LL * 86400 * 1000;
        const auto long_mute = legacy.set_conversation_mute(peer, long_until);
        require(long_mute.ok && long_mute.preferences_state && long_mute.preferences_state->version == 2,
                "SDK legitimate long scalar deadline failed");
        existing = legacy.notification_rules();
        carried = existing.exceptions.front();
        carried.sound_enabled = true;
        sound_only.revision = existing.revision;
        sound_only.exceptions = {carried};
        const auto long_sound = legacy.notification_rules(sound_only);
        require(long_sound.ok && long_sound.revision == existing.revision + 1
            && long_sound.exceptions.front().muted_until_ms == long_until,
            "SDK sound-only save rejected or normalized an unchanged long deadline");
        const auto same_mute = legacy.set_conversation_mute(peer, long_until);
        require(same_mute.ok && same_mute.preferences_state && same_mute.preferences_state->version == 2,
                "SDK long sound save changed the scalar preference version");
        const auto cleared = legacy.set_conversation_mute(peer, 0);
        require(cleared.ok && cleared.preferences_state && cleared.preferences_state->version == 3,
                "SDK long deadline did not clear through the existing explicit API");
        legacy.disconnect();
        std::cout << "actual Qt-free SDK unchanged expired/long deadline sound and scalar watermark ok\n";
    }
    writer.disconnect();
    std::cout << "actual Qt-free SDK category sound/inherited peer overrides ok\n";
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
