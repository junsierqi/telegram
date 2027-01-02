#include "transport/control_plane_client.h"

#include <utility>

namespace telegram_like::client::transport {
namespace {

backend::FavoriteReactionSettings bad_favorite_response() {
    backend::FavoriteReactionSettings result;
    result.error_code = "bad_response";
    result.error_message = "The service returned invalid favorite reaction preferences.";
    return result;
}

backend::FavoriteReactionSettings read_favorite_fields(const JsonObject& fields) {
    auto result = bad_favorite_response();
    const auto revision = read_nonnegative_integer(
        fields, "revision", backend::max_favorite_reaction_revision);
    const auto* emoji = find_member(fields, "emoji");
    if (!revision || !emoji) {
        return result;
    }
    if (*revision == 0) {
        if (!std::holds_alternative<std::nullptr_t>(emoji->storage)) {
            return result;
        }
    } else {
        const auto* value = emoji->as_string();
        if (!value || !backend::valid_favorite_reaction(*value)) {
            return result;
        }
        result.emoji = *value;
    }
    result.revision = static_cast<int>(*revision);
    result.ok = true;
    result.error_code.clear();
    result.error_message.clear();
    return result;
}

bool matching_identity(const JsonObject& envelope, const char* key, const std::string& expected) {
    const auto* field = find_member(envelope, key);
    const auto* value = field ? field->as_string() : nullptr;
    return value && !expected.empty() && *value == expected;
}

backend::FavoriteReactionSettings read_favorite_envelope(
        const std::string& response, const std::string& actor, const std::string& session,
        std::string_view expected_type) {
    auto result = bad_favorite_response();
    JsonValue root;
    if (!JsonParser(response).parse(root) || !root.is_object()) {
        return result;
    }
    const auto& envelope = *root.as_object();
    if (!matching_identity(envelope, "actor_user_id", actor)
            || !matching_identity(envelope, "session_id", session)) {
        return result;
    }
    const auto* payload = find_member(envelope, "payload");
    const auto* fields = payload ? payload->as_object() : nullptr;
    if (!fields) {
        return result;
    }
    const auto type = string_or_empty(envelope, "type");
    if (type == "error") {
        const auto code = string_or_empty(*fields, "code");
        if (!code.empty()) {
            result.error_code = code;
            result.error_message = string_or_empty(*fields, "message");
        }
        return result;
    }
    return type == expected_type ? read_favorite_fields(*fields) : result;
}

} // namespace

std::optional<backend::FavoriteReactionSettings> parse_favorite_reaction_settings_event(
        const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    auto result = read_favorite_envelope(
        envelope, user_id, session_id, "favorite_reaction_settings_changed");
    return result.ok ? std::optional(std::move(result)) : std::nullopt;
}

backend::FavoriteReactionSettings ControlPlaneClient::favorite_reaction_settings(
        const std::optional<backend::FavoriteReactionSettingsUpdate>& update) {
    backend::FavoriteReactionSettings result;
    if (update && (update->revision < 0 || update->revision > backend::max_favorite_reaction_revision
            || !backend::valid_favorite_reaction(update->emoji))) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id(), session = session_id();
    if (actor.empty() || session.empty()) {
        result.error_code = "invalid_session";
        return result;
    }
    // Only the five validated ASCII aliases can reach this payload expression.
    const auto payload = update
        ? "{\"revision\":" + std::to_string(update->revision) + ",\"emoji\":\"" + update->emoji + "\"}"
        : std::string("{}");
    const auto response = send_and_wait(update ? "favorite_reaction_settings_update_request"
        : "favorite_reaction_settings_get_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    if (user_id() != actor || session_id() != session) {
        return bad_favorite_response();
    }
    result = read_favorite_envelope(*response, actor, session, "favorite_reaction_settings_response");
    if (update && result.ok && (!result.emoji || *result.emoji != update->emoji
            || result.revision < update->revision
            || static_cast<long long>(result.revision) > static_cast<long long>(update->revision) + 1)) {
        return bad_favorite_response();
    }
    return result;
}

} // namespace telegram_like::client::transport
