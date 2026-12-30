#include "transport/control_plane_client.h"

#include <algorithm>
#include <utility>

namespace telegram_like::client::transport {
namespace {
bool read_string(const JsonObject& fields, const char* name, std::string& result) {
    const auto* field = find_member(fields, name);
    const auto* value = field ? field->as_string() : nullptr;
    if (!value) {
        return false;
    }
    result = *value;
    return true;
}

bool read_descriptor(const JsonValue& value, localization::LanguageDescriptor& result) {
    const auto* fields = value.as_object();
    if (!fields) {
        return false;
    }
    const auto version = read_nonnegative_integer(*fields, "version", localization::max_language_version);
    if (!version || !*version
        || !read_string(*fields, "language_code", result.language_code)
        || !read_string(*fields, "base_language_code", result.base_language_code)
        || !read_string(*fields, "plural_code", result.plural_code)
        || !read_string(*fields, "name", result.name)
        || !read_string(*fields, "native_name", result.native_name)) {
        return false;
    }
    result.version = static_cast<std::uint32_t>(*version);
    return localization::valid_language_descriptor(result);
}

// The caller's root owns the returned payload. Failures leave the result unconfirmed.
const JsonObject* read_payload(std::string_view response, JsonValue& root,
    const std::string& expected_actor, const std::string& expected_session,
    const std::string& current_actor, const std::string& current_session,
    std::string_view type, backend::AckResult& result, bool public_response = false) {
    result.error_code = "bad_response";
    if (!JsonParser(response).parse(root) || !root.is_object()
            || current_actor != expected_actor || current_session != expected_session) {
        return nullptr;
    }
    const auto& envelope = *root.as_object();
    std::string actor, session, response_type;
    if (!read_string(envelope, "actor_user_id", actor) || !read_string(envelope, "session_id", session)
            || !read_string(envelope, "type", response_type)
            || actor != expected_actor || session != expected_session) {
        return nullptr;
    }
    const auto* payload = find_member(envelope, "payload");
    const auto* fields = payload ? payload->as_object() : nullptr;
    if (!fields) {
        return nullptr;
    }
    if (response_type == "error") {
        const auto code = string_or_empty(*fields, "code");
        if (!code.empty()) {
            result.error_code = code;
            result.error_message = string_or_empty(*fields, "message");
        }
        return nullptr;
    }
    const auto valid_identity = public_response
        ? expected_actor.empty() && expected_session.empty()
        : !expected_actor.empty() && !expected_session.empty();
    if (response_type != type || !valid_identity) {
        return nullptr;
    }
    return fields;
}
} // namespace

backend::LanguageDirectoryResult ControlPlaneClient::available_languages() {
    return language_directory(false);
}

backend::LanguageDirectoryResult ControlPlaneClient::public_languages() {
    return language_directory(true);
}

backend::LanguageDirectoryResult ControlPlaneClient::public_language_suggestion() {
    return language_directory(true, true);
}

backend::LanguageDirectoryResult ControlPlaneClient::language_directory(
        bool public_catalog, bool suggestion_request) {
    backend::LanguageDirectoryResult result;
    const auto actor = user_id(), session = session_id();
    if (public_catalog && (!actor.empty() || !session.empty())) {
        result.error_code = "invalid_session";
        return result;
    }
    const auto request_type = suggestion_request ? "public_language_suggestion_get_request"
        : public_catalog ? "public_languages_get_request" : "languages_get_request";
    const auto response = send_and_wait(request_type, "{}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    const auto* fields = read_payload(*response, root, actor, session, user_id(), session_id(),
        public_catalog ? "public_languages" : "languages", result, public_catalog);
    const auto* entry = fields ? find_member(*fields, "languages") : nullptr;
    const auto* values = entry ? entry->as_array() : nullptr;
    if (!values || values->size() > localization::max_languages) {
        return result;
    }
    std::vector<localization::LanguageDescriptor> languages;
    languages.reserve(values->size());
    for (const auto& value : *values) {
        localization::LanguageDescriptor language;
        if (!read_descriptor(value, language)) {
            return result;
        }
        languages.push_back(std::move(language));
    }
    if (!localization::valid_language_directory(languages)) {
        return result;
    }
    std::optional<backend::LanguageSuggestion> suggestion;
    if (const auto* value = find_member(*fields, "language_suggestion")) {
        const auto* suggested = value->as_object();
        backend::LanguageSuggestion item;
        if (!suggested || !read_string(*suggested, "language_code", item.language_code)
            || !read_string(*suggested, "switch_text", item.switch_text)) {
            return result;
        }
        const auto language = std::find_if(languages.begin(), languages.end(), [&](const auto& entry) {
            return entry.language_code == item.language_code;
        });
        if (language == languages.end() || !localization::valid_language_pack(
                {*language, {{"lng_switch_to_this", item.switch_text}}})) {
            return result;
        }
        suggestion = std::move(item);
    }
    result.suggestion = std::move(suggestion);
    result.languages = std::move(languages);
    result.error_code.clear();
    result.ok = true;
    return result;
}

backend::LanguagePackResult ControlPlaneClient::language_pack(const std::string& language_code) {
    return fetch_language_pack(language_code, false);
}

backend::LanguagePackResult ControlPlaneClient::public_language_pack(const std::string& language_code) {
    return fetch_language_pack(language_code, true);
}

backend::LanguagePackResult ControlPlaneClient::fetch_language_pack(const std::string& language_code, bool public_catalog) {
    backend::LanguagePackResult result;
    if (!localization::valid_language_code(language_code)) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id(), session = session_id();
    if (public_catalog && (!actor.empty() || !session.empty())) {
        result.error_code = "invalid_session";
        return result;
    }
    const auto response = send_and_wait(public_catalog ? "public_language_pack_get_request" : "language_pack_get_request",
        "{\"language_code\":\"" + language_code + "\"}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    const auto* fields = read_payload(*response, root, actor, session, user_id(), session_id(),
        public_catalog ? "public_language_pack" : "language_pack", result, public_catalog);
    const auto* metadata = fields ? find_member(*fields, "language") : nullptr;
    const auto* strings_field = fields ? find_member(*fields, "strings") : nullptr;
    const auto* strings = strings_field ? strings_field->as_object() : nullptr;
    localization::LanguagePack pack;
    if (!metadata || !read_descriptor(*metadata, pack.language)
            || pack.language.language_code != language_code
            || !strings || strings->size() > localization::max_language_strings) {
        return result;
    }
    for (const auto& [key, entry] : *strings) {
        const auto* value = entry.as_string();
        if (!value) {
            return result;
        }
        pack.strings.emplace(key, *value);
    }
    if (!localization::valid_language_pack(pack)) {
        return result;
    }
    result.pack = std::move(pack);
    result.error_code.clear();
    result.ok = true;
    return result;
}

backend::LanguagePackDifferenceResult ControlPlaneClient::language_pack_difference(
        const std::string& language_code, std::uint32_t from_version) {
    backend::LanguagePackDifferenceResult result;
    if (!localization::valid_language_code(language_code) || !from_version
            || from_version > localization::max_language_version) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id(), session = session_id();
    const auto response = send_and_wait("language_pack_difference_request", "{\"language_code\":\""
        + language_code + "\",\"from_version\":" + std::to_string(from_version) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    const auto* fields = read_payload(*response, root, actor, session, user_id(), session_id(),
        "language_pack_difference", result);
    const auto* metadata = fields ? find_member(*fields, "language") : nullptr;
    const auto* strings_field = fields ? find_member(*fields, "strings") : nullptr;
    const auto* strings = strings_field ? strings_field->as_object() : nullptr;
    const auto* full_field = fields ? find_member(*fields, "full") : nullptr;
    const auto* full = full_field ? std::get_if<bool>(&full_field->storage) : nullptr;
    const auto* deleted_field = fields ? find_member(*fields, "deleted") : nullptr;
    const auto* deleted = deleted_field ? deleted_field->as_array() : nullptr;
    const auto baseline = fields ? read_nonnegative_integer(*fields, "from_version",
        localization::max_language_version) : std::nullopt;
    localization::LanguagePackDifference difference;
    if (!metadata || !read_descriptor(*metadata, difference.language)
            || difference.language.language_code != language_code
            || !baseline || *baseline != from_version || !strings || !full || !deleted
            || strings->size() > localization::max_language_strings
            || deleted->size() > localization::max_language_strings) {
        return result;
    }
    difference.from_version = from_version;
    difference.full = *full;
    for (const auto& [key, entry] : *strings) {
        const auto* value = entry.as_string();
        if (!value) {
            return result;
        }
        difference.strings.emplace(key, *value);
    }
    for (const auto& entry : *deleted) {
        const auto* key = entry.as_string();
        if (!key) {
            return result;
        }
        difference.deleted.push_back(*key);
    }
    if (!localization::valid_language_difference(difference)) {
        return result;
    }
    result.difference = std::move(difference);
    result.error_code.clear();
    result.ok = true;
    return result;
}

} // namespace telegram_like::client::transport
