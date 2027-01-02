#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string event(const std::string& payload, const std::string& actor = "owner",
                  const std::string& session = "session",
                  const std::string& type = "favorite_reaction_settings_changed") {
    return "{\"type\":\"" + type + "\",\"actor_user_id\":\"" + actor
        + "\",\"session_id\":\"" + session + "\",\"payload\":" + payload + "}";
}

void codec_units() {
    const auto parse = [](const std::string& value) {
        return transport::parse_favorite_reaction_settings_event(value, "session", "owner");
    };
    const auto empty = parse(event(R"({"revision":0,"emoji":null})"));
    require(empty && empty->ok && !empty->emoji && empty->revision == 0, "Unset preference rejected");
    for (const auto emoji : backend::favorite_reaction_choices) {
        const auto value = parse(event("{\"revision\":1,\"emoji\":\"" + std::string(emoji) + "\"}"));
        require(value && value->emoji == emoji && value->revision == 1, "Known alias rejected");
    }
    for (const auto* payload : {
            R"({"revision":true,"emoji":"heart"})", R"({"revision":1.5,"emoji":"heart"})",
            R"({"revision":-1,"emoji":"heart"})", R"({"revision":2147483648,"emoji":"heart"})",
            R"({"revision":0,"emoji":"heart"})", R"({"revision":1,"emoji":null})",
            R"({"revision":1,"emoji":"unknown"})", R"({"revision":1,"emoji":true})",
            R"({"revision":"1","emoji":"heart"})", R"({"emoji":"heart"})", "[]", "null"}) {
        require(!parse(event(payload)), "Malformed preference admitted");
    }
    const std::string valid = R"({"revision":1,"emoji":"heart"})";
    require(!parse(event(valid, "other")) && !parse(event(valid, "owner", "other"))
        && !parse(event(valid, "", "session")) && !parse(event(valid, "owner", ""))
        && !parse(event(valid, "owner", "session", "favorite_reaction_settings_response"))
        && !parse("{broken") && !parse("[]"), "Foreign identity or wrong event admitted");
    require(parse(event(R"({"revision":2147483647,"emoji":"heart"})")).has_value(),
        "Maximum valid revision rejected");
    transport::ControlPlaneClient api;
    require(api.ChatBackend::favorite_reaction_settings().error_code == "unsupported_provider",
        "Optional provider invented support");
    require(api.favorite_reaction_settings().error_code == "invalid_session",
        "Disconnected SDK invented an authenticated preference");
    require(api.favorite_reaction_settings(backend::FavoriteReactionSettingsUpdate{-1, "heart"})
            .error_code == "invalid_input_payload"
        && api.favorite_reaction_settings(backend::FavoriteReactionSettingsUpdate{0, "unknown"})
            .error_code == "invalid_input_payload", "Invalid update reached transport");
    std::cout << "[ok] fixture-only strict favorite codec, identity, range and optional provider\n";
}

void service(const char* port) {
    transport::ControlPlaneClient api;
    api.set_timeout_ms(5000);
    require(api.connect("127.0.0.1", static_cast<std::uint16_t>(std::stoi(port))), "Owned connect failed");
    require(api.login("alice", "alice_pw", "favorite-sdk").ok, "Owned SDK login failed");
    backend::ChatBackend& provider = api;
    auto current = provider.favorite_reaction_settings();
    require(current.ok, "SDK GET failed");
    for (const auto choice : backend::favorite_reaction_choices) {
        const auto before = current;
        current = provider.favorite_reaction_settings(
            backend::FavoriteReactionSettingsUpdate{before.revision, std::string(choice)});
        require(current.ok && current.emoji == choice
            && current.revision == before.revision + (before.emoji == choice ? 0 : 1), "SDK Save mismatch");
        const auto duplicate = provider.favorite_reaction_settings(
            backend::FavoriteReactionSettingsUpdate{current.revision, std::string(choice)});
        require(duplicate.ok && duplicate.revision == current.revision, "SDK no-op changed revision");
        const auto loaded = provider.favorite_reaction_settings();
        require(loaded.ok && loaded.revision == current.revision && loaded.emoji == current.emoji,
            "SDK reload differs from Save");
    }
    require(provider.favorite_reaction_settings(backend::FavoriteReactionSettingsUpdate{0, "heart"})
            .error_code == "favorite_reaction_settings_conflict", "SDK conflict lost typed error");
    require(api.profile_get().ok, "Preference requests damaged authenticated stream");
    std::cout << "[ok] real TCP SDK favorite GET/Save/no-op/conflict and stream continuity\n";
}
void malformed_service(const char* port, const std::string& mode) {
    require(mode == "read" || mode == "update", "Unknown owned malformed response mode");
    transport::ControlPlaneClient api;
    api.set_timeout_ms(5000);
    require(api.connect("127.0.0.1", static_cast<std::uint16_t>(std::stoi(port))), "Owned fault connect failed");
    require(api.login("alice", "alice_pw", "favorite-sdk-fault").ok, "Owned fault login failed");
    backend::FavoriteReactionSettings result;
    if (mode == "update") {
        const auto initial = api.favorite_reaction_settings();
        require(initial.ok && initial.revision == 0 && !initial.emoji, "Fault fixture GET changed");
        result = api.favorite_reaction_settings(backend::FavoriteReactionSettingsUpdate{0, "+1"});
    } else {
        result = api.favorite_reaction_settings();
    }
    require(!result.ok && result.error_code == "bad_response", "Malformed response was not rejected by SDK");
    require(api.profile_get().ok, "Malformed preference response damaged authenticated stream");
    std::cout << "[ok] fixture-only malformed favorite " << mode << " rejected by typed SDK\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc <= 3, "Expected optional owned service port and response fixture mode");
        codec_units();
        if (argc == 2) {
            service(argv[1]);
        } else if (argc == 3) {
            malformed_service(argv[1], argv[2]);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
