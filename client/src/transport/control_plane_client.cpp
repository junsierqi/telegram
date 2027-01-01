#include "transport/control_plane_client.h"
#include "transport/business_bot_codec.h"
#include "backend/text_send_operation.h"
#include "backend/story_album_link.h"
#include "backend/business_chat_link.h"
#include "backend/invitation_link.h"
#include "backend/contact_selection.h"
#include "media/media_group.h"
#include "chat/pinned_messages.h"
#include "shared/protocol/errors.h"
#include "transport/mutation_request_cache.h"
#include "transport/poll_codec.h"
#include "transport/checklist_codec.h"
#include "transport/contact_card_codec.h"
#include "transport/call_message_codec.h"
#include "transport/pin_action_codec.h"
#include "transport/text_formatting_codec.h"
#include "transport/document_media_codec.h"
#include "transport/message_media_read.h"
#include "transport/message_mentions.h"
#include "transport/schedule_codec.h"

#include "transport/json_value.h"
#include "transport/conversation_unread_state.h"
#include "transport/conversation_preferences_state.h"
#include "shared/protocol/message_types.h"

#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>

namespace telegram_like::client::transport {

namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

std::string quote(std::string_view s) {
    return "\"" + json_escape(s) + "\"";
}

std::string quote_string_array(const std::vector<std::string>& values) {
    std::string out = "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) out += ",";
        out += quote(values[i]);
    }
    out += "]";
    return out;
}

std::string int_array(const std::vector<int>& values) {
    std::string out = "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) out += ",";
        out += std::to_string(values[i]);
    }
    out += "]";
    return out;
}

std::string_view stars_filter_name(backend::StarsHistoryFilter filter) {
    switch (filter) {
    case backend::StarsHistoryFilter::All:
        return "all";
    case backend::StarsHistoryFilter::Incoming:
        return "incoming";
    case backend::StarsHistoryFilter::Outgoing:
        return "outgoing";
    }
    return {};
}

bool read_stars_string(const JsonObject& object, std::string_view name, std::string& target,
                       std::size_t maximum, bool required = false) {
    const auto* value = find_member(object, name);
    const auto* text = value ? value->as_string() : nullptr;
    if (!text || text->size() > maximum * 4 || (required && text->empty())) {
        return false;
    }
    target = *text;
    return true;
}

bool read_stars_bool(const JsonObject& object, std::string_view name, bool& target) {
    const auto* value = find_member(object, name);
    const auto* flag = value ? std::get_if<bool>(&value->storage) : nullptr;
    if (!flag) {
        return false;
    }
    target = *flag;
    return true;
}

bool read_stars_entry(const JsonObject& object, backend::StarsHistoryEntry& target) {
    backend::StarsHistoryEntry parsed;
    std::string whole;
    if (!read_stars_string(object, "id", parsed.id, 512, true)
        || !read_stars_string(object, "peer_id", parsed.peer_id, 256)
        || !read_stars_string(object, "transaction_id", parsed.transaction_id, 1024)
        || !read_stars_string(object, "title", parsed.title, 512)
        || !read_stars_string(object, "description", parsed.description, 4096)
        || !read_stars_string(object, "peer_name", parsed.peer_name, 256)
        || !read_stars_string(object, "whole", whole, 20, true)
        || !read_stars_string(object, "status", parsed.status, 32, true)
        || !read_stars_string(object, "kind", parsed.kind, 32, true)
        || !read_stars_string(object, "origin", parsed.origin, 32, true)
        || !read_stars_string(object, "success_url", parsed.success_url, 4096)
        || !read_stars_bool(object, "incoming", parsed.incoming)
        || !read_stars_bool(object, "can_copy_id", parsed.can_copy_id)) {
        return false;
    }
    const auto amount = std::from_chars(whole.data(), whole.data() + whole.size(), parsed.whole);
    const auto nano = read_nonnegative_integer(object, "nano", 999999999);
    const auto created = read_nonnegative_integer(object, "created_at_ms", 253402300799999LL);
    const auto* success = find_member(object, "success_at_ms");
    if (amount.ec != std::errc{} || amount.ptr != whole.data() + whole.size()
        || std::to_string(parsed.whole) != whole || !nano || !created || !success
        || (parsed.whole < 0 && parsed.incoming)
        || ((parsed.whole > 0 || (parsed.whole == 0 && *nano > 0)) && !parsed.incoming)
        || (parsed.status != "complete" && parsed.status != "pending"
            && parsed.status != "failed" && parsed.status != "refunded")
        || (parsed.kind != "top_up" && parsed.kind != "gift" && parsed.kind != "purchase"
            && parsed.kind != "refund" && parsed.kind != "other")
        || (parsed.origin != "peer" && parsed.origin != "app_store" && parsed.origin != "play_market"
            && parsed.origin != "fragment" && parsed.origin != "premium_bot" && parsed.origin != "ads"
            && parsed.origin != "api" && parsed.origin != "other")) {
        return false;
    }
    parsed.nano = static_cast<int>(*nano);
    parsed.created_at_ms = *created;
    if (!std::holds_alternative<std::nullptr_t>(success->storage)) {
        const auto date = read_nonnegative_integer(object, "success_at_ms", 253402300799999LL);
        if (!date) {
            return false;
        }
        parsed.success_at_ms = *date;
    }
    target = std::move(parsed);
    return true;
}

template <typename Result>
std::optional<JsonObject> read_stars_header(const std::string& response, std::string_view expected_type,
                                          const std::string& user, const std::string& session,
                                          Result& result) {
    result.error_code = "bad_response";
    JsonValue root;
    if (!JsonParser(response).parse(root) || !root.is_object()) {
        return {};
    }
    const auto& envelope = *root.as_object();
    const auto* value = find_member(envelope, "payload");
    const auto* payload = value ? value->as_object() : nullptr;
    if (!payload) {
        return {};
    }
    const auto type = string_or_empty(envelope, "type");
    if (type == "error") {
        const auto code = string_or_empty(*payload, "code");
        if (!code.empty()) {
            result.error_code = code;
            result.error_message = string_or_empty(*payload, "message");
        }
        return {};
    }
    const auto revision = read_nonnegative_integer(*payload, "revision");
    if (type != expected_type || user.empty() || session.empty()
        || string_or_empty(envelope, "actor_user_id") != user
        || string_or_empty(envelope, "session_id") != session
        || !read_stars_string(*payload, "user_id", result.user_id, 256, true)
        || result.user_id != user
        || !read_stars_string(*payload, "account_scope", result.account_scope, 512, true)
        || !revision || *revision == 0) {
        return {};
    }
    result.revision = static_cast<std::uint64_t>(*revision);
    return *payload;
}

backend::StarsHistoryResult parse_stars_history(const std::string& response, const std::string& user,
                                               const std::string& session,
                                               const backend::StarsHistoryRequest& request) {
    backend::StarsHistoryResult result;
    const auto payload = read_stars_header(response, "stars_history_response", user, session, result);
    if (!payload) {
        return result;
    }
    const auto* rows = find_member(*payload, "entries");
    if (string_or_empty(*payload, "filter") != stars_filter_name(request.filter)
        || !rows || !rows->is_array() || rows->as_array()->size() > static_cast<std::size_t>(request.limit)
        || !read_stars_string(*payload, "next_cursor", result.next_cursor, 256)
        || result.next_cursor.size() > 1024
        || !read_stars_bool(*payload, "all_loaded", result.all_loaded)
        || !read_stars_bool(*payload, "has_incoming", result.has_incoming)
        || !read_stars_bool(*payload, "has_outgoing", result.has_outgoing)
        || result.all_loaded != result.next_cursor.empty()
        || (!result.all_loaded && (rows->as_array()->empty() || result.next_cursor == request.cursor))) {
        return result;
    }
    std::set<std::string> identifiers;
    for (const auto& value : *rows->as_array()) {
        backend::StarsHistoryEntry record;
        if (!value.is_object() || !read_stars_entry(*value.as_object(), record)
            || !identifiers.insert(record.id).second
            || (request.filter == backend::StarsHistoryFilter::Incoming && !record.incoming)
            || (request.filter == backend::StarsHistoryFilter::Outgoing && record.incoming)) {
            result.entries.clear();
            return result;
        }
        result.entries.push_back(std::move(record));
    }
    result.filter = request.filter;
    result.ok = true;
    result.error_code.clear();
    return result;
}

backend::StarsReceiptResult parse_stars_receipt(const std::string& response, const std::string& user,
                                               const std::string& session, const std::string& id) {
    backend::StarsReceiptResult result;
    const auto payload = read_stars_header(response, "stars_receipt_response", user, session, result);
    if (!payload || !read_stars_string(*payload, "id", result.id, 512, true) || result.id != id) {
        return result;
    }
    const auto* value = find_member(*payload, "entry");
    if (!value) {
        return result;
    }
    if (!std::holds_alternative<std::nullptr_t>(value->storage)) {
        backend::StarsHistoryEntry record;
        if (!value->is_object() || !read_stars_entry(*value->as_object(), record) || record.id != id) {
            return result;
        }
        result.entry = std::move(record);
    }
    result.ok = true;
    result.error_code.clear();
    return result;
}

std::string rpc_diagnostic_label(std::string_view value) {
    if (value.empty() || value.size() > 96 || !std::all_of(value.begin(), value.end(), [](unsigned char character) {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                   (character >= '0' && character <= '9') || character == '_' || character == '-';
        })) {
        return "<invalid>";
    }
    return std::string(value);
}

bool is_push_line(const std::string& line) {
    // push_ prefix check: naive scan for "correlation_id":"push_
    const std::string needle = "\"correlation_id\":\"push_";
    return line.find(needle) != std::string::npos ||
           line.find("\"correlation_id\": \"push_") != std::string::npos;
}

std::string extract_string(const JsonObject& obj, std::string_view key) {
    const auto* value = find_member(obj, key);
    if (value && value->is_string()) {
        return *value->as_string();
    }
    return {};
}

bool extract_bool(const JsonObject& obj, std::string_view key, bool fallback = false) {
    const auto* value = find_member(obj, key);
    if (!value) return fallback;
    if (auto* b = std::get_if<bool>(&value->storage)) return *b;
    return fallback;
}

long long extract_number(const JsonObject& obj, std::string_view key) {
    const auto* value = find_member(obj, key);
    if (!value) return 0;
    if (auto* d = std::get_if<double>(&value->storage)) {
        return static_cast<long long>(*d);
    }
    return 0;
}

int extract_array_size(const JsonObject& obj, std::string_view key) {
    const auto* value = find_member(obj, key);
    if (!value || !value->is_array()) return 0;
    return static_cast<int>(value->as_array()->size());
}

std::string base64_encode(std::string_view bytes) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= bytes.size()) {
        const unsigned b0 = static_cast<unsigned char>(bytes[i++]);
        const unsigned b1 = static_cast<unsigned char>(bytes[i++]);
        const unsigned b2 = static_cast<unsigned char>(bytes[i++]);
        out += alphabet[(b0 >> 2) & 0x3F];
        out += alphabet[((b0 & 0x03) << 4) | (b1 >> 4)];
        out += alphabet[((b1 & 0x0F) << 2) | (b2 >> 6)];
        out += alphabet[b2 & 0x3F];
    }
    if (i < bytes.size()) {
        const unsigned b0 = static_cast<unsigned char>(bytes[i++]);
        out += alphabet[(b0 >> 2) & 0x3F];
        if (i < bytes.size()) {
            const unsigned b1 = static_cast<unsigned char>(bytes[i]);
            out += alphabet[((b0 & 0x03) << 4) | (b1 >> 4)];
            out += alphabet[(b1 & 0x0F) << 2];
            out += '=';
        } else {
            out += alphabet[(b0 & 0x03) << 4];
            out += "==";
        }
    }
    return out;
}

int base64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

std::string base64_decode(std::string_view text) {
    std::string out;
    std::uint32_t val = 0;
    int valb = -8;
    for (char c : text) {
        if (c == '=') break;
        const int d = base64_value(c);
        if (d < 0) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

bool starts_with(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

std::string text_preview(std::string_view content, std::size_t limit = 80) {
    std::string out;
    out.reserve((std::min)(content.size(), limit));
    for (const char ch : content) {
        if (out.size() >= limit) break;
        if (ch == '\r') continue;
        if (ch == '\n' || ch == '\t') {
            out.push_back(' ');
        } else if (static_cast<unsigned char>(ch) >= 0x20) {
            out.push_back(ch);
        }
    }
    if (content.size() > limit) out += "...";
    return out;
}

bool read_grouped_id(const JsonObject& fields, std::string& result) {
    const auto* value = find_member(fields, "grouped_id");
    if (!value) {
        result.clear();
        return true;
    }
    const auto* identifier = value->as_string();
    if (!identifier || !media::valid_media_group_id(*identifier)) {
        return false;
    }
    result = *identifier;
    return true;
}

void fill_message_result(MessageResult& result, const JsonObject& payload) {
    if (!valid_pin_action_message(payload) || !read_grouped_id(payload, result.grouped_id)
        || !read_business_bot_author(payload, result.business_bot)
            || (!result.grouped_id.empty() && (!media::is_album_member(
                    read_document_media(payload), extract_string(payload, "mime_type"))
                || extract_string(payload, "attachment_id").empty()))) {
        result = {};
        result.error_code = "bad_response";
        return;
    }
    result.contact_card = read_contact_card(payload);
    result.formatting = read_text_formatting(payload);
    result.checklist = read_checklist(payload);
    result.poll = read_poll(payload);
    result.ok = true;
    result.conversation_id = extract_string(payload, "conversation_id");
    result.message_id = extract_string(payload, "message_id");
    result.sender_user_id = extract_string(payload, "sender_user_id");
    result.text = extract_string(payload, "text");
    result.created_at_ms = extract_number(payload, "created_at_ms");
    result.attachment_id = extract_string(payload, "attachment_id");
    result.filename = extract_string(payload, "filename");
    result.mime_type = extract_string(payload, "mime_type");
    result.document_media = read_document_media(payload);
    result.media_unread = read_media_unread(payload);
    if (!read_message_mention_status(payload, result.mention_status)) {
        result.ok = false;
        result.error_code = "bad_response";
    }
    result.call_action = read_call_message(payload);
    result.pin_action = read_pin_action(payload);
    result.size_bytes = extract_number(payload, "size_bytes");
    result.reply_to_message_id = extract_string(payload, "reply_to_message_id");
    result.story_reply_to_id = extract_string(payload, "story_reply_to_id");
    result.forwarded_from_conversation_id = extract_string(payload, "forwarded_from_conversation_id");
    result.forwarded_from_message_id = extract_string(payload, "forwarded_from_message_id");
    result.forwarded_from_sender_user_id = extract_string(payload, "forwarded_from_sender_user_id");
    result.forwarded_from_name = extract_string(payload, "forwarded_from_name");
    result.reaction_summary = extract_string(payload, "reaction_summary");
    result.pinned = extract_bool(payload, "pinned");
    result.silent = extract_bool(payload, "silent");
    result.scheduled_at_ms = extract_number(payload, "scheduled_at_ms");
    result.scheduled = extract_bool(payload, "scheduled");
    result.schedule_repeat_period = read_schedule_repeat_period(payload).value_or(0);
}

std::string extract_type(const std::string& line);
std::optional<JsonObject> parse_payload(const std::string& line);

void fill_ack_error(AckResult& result, const JsonObject& payload) {
    result.error_code = extract_string(payload, "code");
    result.error_message = extract_string(payload, "message");
}

AckResult parse_ack_response(const std::optional<std::string>& response,
                             std::string_view expected_type) {
    AckResult result;
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != expected_type) {
        fill_ack_error(result, *payload_obj);
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || !valid_conversation_preferences_state(*root.as_object())) {
        result.error_code = "bad_response";
        return result;
    }
    result.preferences_state = parse_conversation_preferences_state(*root.as_object());
    result.ok = true;
    return result;
}

AckResult parse_conversation_preferences_ack(const std::optional<std::string>& response,
        std::string_view expected_type, const std::string& conversation_id, const std::string& actor) {
    auto result = parse_ack_response(response, expected_type);
    if (result.ok && result.preferences_state
            && (result.preferences_state->conversation_id != conversation_id
                || result.preferences_state->user_id != actor)) {
        result.ok = false;
        result.preferences_state.reset();
        result.error_code = "bad_response";
    }
    return result;
}

std::string extract_type(const std::string& line) {
    JsonParser parser(line);
    JsonValue root;
    if (!parser.parse(root) || !root.is_object()) return {};
    return extract_string(*root.as_object(), "type");
}

std::optional<JsonObject> parse_payload(const std::string& line) {
    JsonParser parser(line);
    JsonValue root;
    if (!parser.parse(root) || !root.is_object() || !valid_schedule_repeat_metadata(root)
            || !valid_pin_action_metadata(root) || !valid_message_mention_metadata(root)) {
        return std::nullopt;
    }
    const auto* payload = find_member(*root.as_object(), "payload");
    if (!payload || !payload->is_object()) return std::nullopt;
    return *payload->as_object();
}

std::optional<SyncedConversation> parse_conversation_descriptor(const JsonObject& object) {
    if (!valid_conversation_preferences_state(object)) {
        return std::nullopt;
    }
    SyncedConversation c;
    if (!read_conversation_mention_state(object, c.mention_state)) {
        return std::nullopt;
    }
    c.preferences_state = parse_conversation_preferences_state(object);
    c.conversation_id = extract_string(object, "conversation_id");
    if (c.mention_state && c.mention_state->conversation_id != c.conversation_id) {
        return std::nullopt;
    }
    if (c.preferences_state && c.preferences_state->conversation_id != c.conversation_id) {
        return std::nullopt;
    }
    c.peer_kind = extract_string(object, "peer_kind");
    c.full_snapshot = extract_bool(object, "full_snapshot");
    c.title = extract_string(object, "title");
    c.version = static_cast<int>(extract_number(object, "version"));
    c.next_before_message_id = extract_string(object, "next_before_message_id");
    c.has_more = extract_bool(object, "has_more");
    c.pinned = extract_bool(object, "pinned");
    c.archived = extract_bool(object, "archived");
    c.muted_until_ms = extract_number(object, "muted_until_ms");
    if (const auto* value = find_member(object, "unread_count")) {
        if (const auto* count = std::get_if<double>(&value->storage);
            count && *count >= 0 && *count < static_cast<double>((std::numeric_limits<long long>::max)())) {
            c.unread_count = static_cast<long long>(*count);
        }
    }
    c.channel_username = extract_string(object, "channel_username");
    c.channel_description = extract_string(object, "channel_description");
    if (const auto* policy = find_member(object, "group_policy"); policy && policy->is_object())
        c.group_permissions = static_cast<int>(extract_number(*policy->as_object(), "allowed"));
    if (const auto* tags = find_member(object, "group_member_tags"); tags && tags->is_object()) {
        c.group_member_tags.emplace();
        c.group_member_tags->revision = extract_number(object, "group_member_tag_revision");
        for (const auto& [user, tag] : *tags->as_object())
            if (const auto* text = tag.as_string(); text && !text->empty())
                c.group_member_tags->tags.emplace(user, *text);
    }
    c.auto_delete_seconds = static_cast<int>(extract_number(object, "auto_delete_seconds"));
    c.avatar_attachment_id = extract_string(object, "avatar_attachment_id");
    if (const auto* roles = find_member(object, "roles"); roles && roles->is_object()) {
        for (const auto& [user, role] : *roles->as_object()) {
            if (role.is_string()) c.roles.emplace(user, *role.as_string());
        }
    }
    if (const auto* names = find_member(object, "user_display_names"); names && names->is_object() && c.version >= 0) {
        c.user_display_names.emplace();
        for (const auto& [user, name] : *names->as_object()) {
            if (!user.empty() && name.is_string()) {
                c.user_display_names->emplace(user, *name.as_string());
            }
        }
    }
    const auto* participants = find_member(object, "participant_user_ids");
    if (participants && participants->is_array()) {
        for (const auto& p : *participants->as_array()) {
            if (p.is_string()) c.participant_user_ids.push_back(*p.as_string());
        }
    }
    const auto* messages = find_member(object, "messages");
    if (messages && messages->is_array()) {
        for (const auto& m_val : *messages->as_array()) {
            if (!m_val.is_object()) continue;
            const auto* m_obj = m_val.as_object();
            if (!valid_pin_action_message(*m_obj) || (has_pin_action(*m_obj)
                    && c.peer_kind != "group" && c.peer_kind != "supergroup" && c.peer_kind != "megagroup")) {
                return std::nullopt;
            }
            SyncedMessage m;
            if (!read_grouped_id(*m_obj, m.grouped_id) || !read_business_bot_author(*m_obj, m.business_bot)) {
                return std::nullopt;
            }
            m.message_id = extract_string(*m_obj, "message_id");
            m.sender_user_id = extract_string(*m_obj, "sender_user_id");
            m.text = extract_string(*m_obj, "text");
            m.created_at_ms = extract_number(*m_obj, "created_at_ms");
            m.edited = extract_bool(*m_obj, "edited");
            m.deleted = extract_bool(*m_obj, "deleted");
            m.attachment_id = extract_string(*m_obj, "attachment_id");
            m.filename = extract_string(*m_obj, "filename");
            m.mime_type = extract_string(*m_obj, "mime_type");
            m.document_media = read_document_media(*m_obj);
            m.media_unread = read_media_unread(*m_obj);
            if (!read_message_mention_status(*m_obj, m.mention_status)) {
                return std::nullopt;
            }
            m.call_action = m.deleted ? std::nullopt : read_call_message(*m_obj);
            m.pin_action = read_pin_action(*m_obj);
            m.size_bytes = extract_number(*m_obj, "size_bytes");
            m.reply_to_message_id = extract_string(*m_obj, "reply_to_message_id");
            m.story_reply_to_id = extract_string(*m_obj, "story_reply_to_id");
            m.contact_card = read_contact_card(*m_obj);
            m.formatting = read_text_formatting(*m_obj);
            m.poll = read_poll(*m_obj);
            m.checklist = read_checklist(*m_obj);
            m.forwarded_from_conversation_id = extract_string(*m_obj, "forwarded_from_conversation_id");
            m.forwarded_from_message_id = extract_string(*m_obj, "forwarded_from_message_id");
            m.forwarded_from_sender_user_id = extract_string(*m_obj, "forwarded_from_sender_user_id");
            m.forwarded_from_name = extract_string(*m_obj, "forwarded_from_name");
            m.reaction_summary = extract_string(*m_obj, "reaction_summary");
            m.pinned = extract_bool(*m_obj, "pinned");
            m.silent = extract_bool(*m_obj, "silent");
            m.scheduled_at_ms = extract_number(*m_obj, "scheduled_at_ms");
            m.scheduled = extract_bool(*m_obj, "scheduled");
            m.schedule_repeat_period = read_schedule_repeat_period(*m_obj).value_or(0);
            c.messages.push_back(std::move(m));
        }
    }
    const auto* read_markers = find_member(object, "read_markers");
    if (read_markers && read_markers->is_object()) {
        for (const auto& [user_id, marker_val] : *read_markers->as_object()) {
            if (!marker_val.is_string()) continue;
            c.read_markers.push_back(ReadMarker {
                .user_id = user_id,
                .last_read_message_id = *marker_val.as_string(),
            });
        }
    }
    const auto* changes = find_member(object, "changes");
    if (changes && changes->is_array()) {
        for (const auto& change_val : *changes->as_array()) {
            if (!change_val.is_object()) continue;
            const auto* change_obj = change_val.as_object();
            if (!valid_pin_action_message(*change_obj) || (has_pin_action(*change_obj)
                    && c.peer_kind != "group" && c.peer_kind != "supergroup" && c.peer_kind != "megagroup")) {
                return std::nullopt;
            }
            SyncedChange change;
            if (!read_grouped_id(*change_obj, change.grouped_id) || !read_business_bot_author(*change_obj, change.business_bot)) {
                return std::nullopt;
            }
            change.version = static_cast<int>(extract_number(*change_obj, "version"));
            change.kind = extract_string(*change_obj, "kind");
            change.message_id = extract_string(*change_obj, "message_id");
            change.sender_user_id = extract_string(*change_obj, "sender_user_id");
            change.text = extract_string(*change_obj, "text");
            change.reader_user_id = extract_string(*change_obj, "reader_user_id");
            change.last_read_message_id = extract_string(*change_obj, "last_read_message_id");
            change.attachment_id = extract_string(*change_obj, "attachment_id");
            change.media_unread = read_media_unread(*change_obj);
            if (!read_message_mention_status(*change_obj, change.mention_status)) {
                return std::nullopt;
            }
            change.pin_action = read_pin_action(*change_obj);
            change.reply_to_message_id = extract_string(*change_obj, "reply_to_message_id");
            change.forwarded_from_conversation_id = extract_string(*change_obj, "forwarded_from_conversation_id");
            change.forwarded_from_message_id = extract_string(*change_obj, "forwarded_from_message_id");
            change.forwarded_from_sender_user_id = extract_string(*change_obj, "forwarded_from_sender_user_id");
            change.forwarded_from_name = extract_string(*change_obj, "forwarded_from_name");
            change.reaction_summary = extract_string(*change_obj, "reaction_summary");
            change.pinned = extract_bool(*change_obj, "pinned");
            change.silent = extract_bool(*change_obj, "silent");
            change.scheduled_at_ms = extract_number(*change_obj, "scheduled_at_ms");
            change.scheduled = extract_bool(*change_obj, "scheduled");
            change.schedule_repeat_period = read_schedule_repeat_period(*change_obj).value_or(0);
            change.formatting = read_text_formatting(*change_obj);
            change.poll = read_poll(*change_obj);
            change.checklist = read_checklist(*change_obj);
            c.changes.push_back(std::move(change));
        }
    }
    if (!media::valid_media_groups(c.messages, [](const auto& message) {
            return message.deleted || (!message.attachment_id.empty()
                && media::is_album_member(message.document_media, message.mime_type));
        })) {
        return std::nullopt;
    }
    return c;
}

bool valid_response_context(const std::string& response,
    const std::string& actor, const std::string& session);

}  // namespace

static std::optional<JsonObject> parse_domain_response(
    const std::optional<std::string>& response, std::string_view expected_type, AckResult& result);

ControlPlaneClient::ControlPlaneClient()
    : mutation_requests_(std::make_unique<MutationRequestCache>()) {
}

ControlPlaneClient::~ControlPlaneClient() {
    disconnect();
}

AckResult ControlPlaneClient::configure_connection(const net::ConnectionOptions& options) {
    std::lock_guard lifecycle_lock(connection_lifecycle_mutex_);
    if (running_.load() || dispatcher_.joinable() || heartbeat_.joinable()) {
        return {false, "transport_busy", "Disconnect before changing the connection route."};
    }
    if (!tcp_.configure_connection(options)) {
        return {false, "invalid_connection_options", "The connection route configuration is invalid."};
    }
    return {true, {}, {}};
}

bool ControlPlaneClient::connect(const std::string& host, unsigned short port) {
    std::lock_guard lifecycle_lock(connection_lifecycle_mutex_);
    if (!tcp_.connect(host, port)) {
        return false;
    }
    running_.store(true);
    dispatcher_ = std::thread(&ControlPlaneClient::dispatcher_loop, this);
    return true;
}

bool ControlPlaneClient::connect_tls(const std::string& host,
                                     unsigned short port,
                                     bool insecure_skip_verify,
                                     const std::string& server_name) {
    std::lock_guard lifecycle_lock(connection_lifecycle_mutex_);
    const auto verify_mode = insecure_skip_verify
        ? net::TcpLineClient::TlsVerifyMode::InsecureSkipVerify
        : net::TcpLineClient::TlsVerifyMode::SystemDefault;
    if (!tcp_.connect_tls(host, port, verify_mode, server_name)) {
        return false;
    }
    running_.store(true);
    dispatcher_ = std::thread(&ControlPlaneClient::dispatcher_loop, this);
    return true;
}

void ControlPlaneClient::disconnect() {
    std::lock_guard lifecycle_lock(connection_lifecycle_mutex_);
    {
        std::lock_guard lock(conference_membership_mutex_);
        running_.store(false);
        push_session_bound_ = false;
        push_subscriptions_.clear();
    }
    {
        std::lock_guard lock(heartbeat_mutex_);
        heartbeat_interval_ms_.store(0);
    }
    heartbeat_wakeup_.notify_all();
    tcp_.disconnect();
    if (dispatcher_.joinable()) dispatcher_.join();
    if (heartbeat_.joinable()) heartbeat_.join();
}

bool ControlPlaneClient::is_connected() const noexcept {
    return running_.load() && tcp_.is_connected();
}

void ControlPlaneClient::set_push_handler(PushHandler handler) {
    std::lock_guard lock(handler_mutex_);
    push_handler_ = std::move(handler);
}

backend::PushSubscription ControlPlaneClient::subscribe_push(PushHandler handler) {
    std::lock_guard lock(conference_membership_mutex_);
    if (!is_connected() || !push_session_bound_ || session_id_.empty() || user_id_.empty()) {
        return {};
    }
    if (!handler) {
        return {};
    }
    return push_subscriptions_.subscribe(
        [session = session_id_, handler = std::move(handler)](const std::string& type, const std::string& envelope) {
            JsonValue value;
            JsonParser parser(envelope);
            if (parser.parse(value) && value.is_object() &&
                extract_string(*value.as_object(), "session_id") == session) {
                handler(type, envelope);
            }
        });
}

void ControlPlaneClient::start_heartbeat(unsigned interval_ms) {
    std::lock_guard lifecycle_lock(connection_lifecycle_mutex_);
    {
        std::lock_guard lock(heartbeat_mutex_);
        heartbeat_interval_ms_.store(interval_ms);
    }
    heartbeat_wakeup_.notify_all();
    if (interval_ms == 0) {
        if (heartbeat_.joinable()) heartbeat_.join();
        return;
    }
    if (heartbeat_.joinable()) return;
    heartbeat_ = std::thread(&ControlPlaneClient::heartbeat_loop, this);
}

std::string ControlPlaneClient::next_correlation_id() {
    return "rpc_" + std::to_string(correlation_counter_.fetch_add(1) + 1);
}

int ControlPlaneClient::next_sequence() {
    return sequence_counter_.fetch_add(1) + 1;
}

std::string ControlPlaneClient::compose_envelope(const std::string& type,
                                                 const std::string& correlation_id,
                                                 const std::string& payload_body) {
    const int seq = sequence_counter_.fetch_add(1) + 1;
    std::ostringstream os;
    os << "{"
       << "\"type\":" << quote(type)
       << ",\"correlation_id\":" << quote(correlation_id)
       << ",\"session_id\":" << quote(session_id_)
       << ",\"actor_user_id\":" << quote(user_id_)
       << ",\"sequence\":" << seq
       << ",\"payload\":" << payload_body
       << "}";
    return os.str();
}

std::optional<std::string> ControlPlaneClient::send_and_wait(
    const std::string& type, const std::string& payload_body, std::string* correlation_id) {
    const std::string corr = next_correlation_id();
    if (correlation_id) {
        *correlation_id = corr;
    }
    const std::string line = compose_envelope(type, corr, payload_body);
    const auto started = std::chrono::steady_clock::now();
    const auto response = tcp_.send_line(line)
                              ? tcp_.wait_for(net::TcpLineClient::match_correlation_id(corr), rpc_timeout_ms_)
                              : std::nullopt;
    const auto* rpc_diagnostics = std::getenv("TELEGRAM_RPC_DIAGNOSTICS");
    if (rpc_diagnostics && std::string_view(rpc_diagnostics) == "1") {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        const auto body = response ? parse_payload(*response) : std::nullopt;
        const auto code = body ? extract_string(*body, "code") : std::string();
        std::ostringstream diagnostic;
        diagnostic << "[rpc] operation=" << rpc_diagnostic_label(type) << " correlation=" << corr
                   << " elapsed_ms=" << elapsed
                   << " response=" << (response ? rpc_diagnostic_label(extract_type(*response)) : "missing")
                   << " code=" << (!body ? "missing" : code.empty() ? "none" : rpc_diagnostic_label(code));
        static std::mutex rpc_diagnostic_mutex;
        const std::lock_guard lock(rpc_diagnostic_mutex);
        std::clog << diagnostic.str() << '\n';
    }
    const auto* diagnostics = std::getenv("TELEGRAM_BUSINESS_HOURS_DIAGNOSTICS");
    if (diagnostics && std::string_view(diagnostics) == "1" &&
        (type.starts_with("business_hours_") || type == "business_timezones_request" ||
         type == "peer_business_hours_request")) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        const auto body = response ? parse_payload(*response) : std::nullopt;
        std::ostringstream message;
        message << "[business-hours-rpc] operation=" << type << " correlation=" << corr << " elapsed_ms=" << elapsed
                << " response=" << (response ? extract_type(*response) : "missing");
        if (body) {
            message << " code=" << extract_string(*body, "code") << " premium=" << extract_bool(*body, "premium")
                    << " enabled=" << extract_bool(*body, "enabled")
                    << " available=" << extract_bool(*body, "available");
            if (const auto* zones = find_member(*body, "timezones"); zones && zones->is_array()) {
                message << " timezone_count=" << zones->as_array()->size();
            }
        }
        static std::mutex diagnostic_mutex;
        const std::lock_guard lock(diagnostic_mutex);
        std::clog << message.str() << '\n';
    }
    return response;
}

LoginResult ControlPlaneClient::login(const std::string& username,
                                      const std::string& password,
                                      const std::string& device_id) {
    return login_with_two_factor(username, password, device_id, {});
}

LoginResult ControlPlaneClient::login_with_two_factor(const std::string& username, const std::string& password,
                                                     const std::string& device_id, const std::string& code) {
    LoginResult result;
    std::string payload = "{";
    payload += "\"username\":" + quote(username);
    payload += ",\"password\":" + quote(password);
    payload += ",\"device_id\":" + quote(device_id);
    if (!code.empty()) payload += ",\"two_fa_code\":" + quote(code);
    payload += "}";
    auto response = send_and_wait("login_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "login_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.session_id = extract_string(*payload_obj, "session_id");
    result.user_id = extract_string(*payload_obj, "user_id");
    result.display_name = extract_string(*payload_obj, "display_name");
    result.device_id = extract_string(*payload_obj, "device_id");
    bind_authenticated_session(result.session_id, result.user_id);
    return result;
}

LoginResult ControlPlaneClient::resume_session(const std::string& session_id, const std::string& expected_user_id) {
    LoginResult result;
    if (!session_id_.empty() || !user_id_.empty() || session_id.empty() || expected_user_id.empty() ||
        session_id.size() > 1024 || expected_user_id.size() > 256) {
        result.error_code = "invalid_input_payload";
        result.error_message = "Use a separate connection and valid saved account identity.";
        return result;
    }
    if (!is_connected()) {
        result.error_code = "transport_error";
        result.error_message = "Connect to the saved account server before restoring it.";
        return result;
    }
    bind_authenticated_session(session_id, expected_user_id);
    const auto failed = [&](const std::string& code, const std::string& message) {
        disconnect();
        bind_authenticated_session({}, {});
        LoginResult failure;
        failure.error_code = code.empty() ? "bad_response" : code;
        failure.error_message = message.empty() ? "Could not verify the saved account. Try again." : message;
        return failure;
    };
    const auto response = send_and_wait("session_info_request", "{}");
    if (!response) {
        return failed("transport_error", "Could not verify the saved account. Try again.");
    }
    const auto payload = parse_payload(*response);
    if (!payload) {
        return failed("bad_response", "The account server returned invalid session metadata.");
    }
    if (extract_type(*response) != "session_info_response") {
        return failed(extract_string(*payload, "code"), extract_string(*payload, "message"));
    }
    for (const auto* name : {"session_id", "user_id", "device_id", "display_name", "identifier"}) {
        const auto* field = find_member(*payload, name);
        if (!field || !field->is_string()) {
            return failed("bad_response", "The account server returned invalid session metadata.");
        }
    }
    result.session_id = extract_string(*payload, "session_id");
    result.user_id = extract_string(*payload, "user_id");
    result.device_id = extract_string(*payload, "device_id");
    result.display_name = extract_string(*payload, "display_name");
    result.identifier = extract_string(*payload, "identifier");
    if (result.session_id != session_id || result.user_id != expected_user_id || result.device_id.empty()) {
        return failed("bad_response", "The saved credential does not match the verified account.");
    }
    result.ok = true;
    return result;
}

AckResult ControlPlaneClient::request_current_session_end() {
    const auto response = send_and_wait("session_end_request", "{}");
    auto result = parse_ack_response(response, "session_end_response");
    if (result.ok) {
        const auto payload = response ? parse_payload(*response) : std::nullopt;
        const auto* confirmed = payload ? find_member(*payload, "ok") : nullptr;
        const auto* value = confirmed ? std::get_if<bool>(&confirmed->storage) : nullptr;
        if (!value || !*value) {
            return {false, "bad_response", "The server did not confirm session termination."};
        }
    }
    return result;
}

AckResult ControlPlaneClient::end_current_session() {
    auto result = request_current_session_end();
    if (result.ok) {
        disconnect();
        bind_authenticated_session({}, {});
    }
    return result;
}

AckResult ControlPlaneClient::request_email_registration_code(const std::string& email) {
    return parse_ack_response(
        send_and_wait("email_registration_code_request", "{\"email\":" + quote(email) + "}"),
        "email_registration_code_response");
}

AckResult ControlPlaneClient::request_email_password_reset_code(const std::string& email) {
    return parse_ack_response(
        send_and_wait("email_password_reset_code_request", "{\"email\":" + quote(email) + "}"),
        "email_password_reset_code_response");
}

AckResult ControlPlaneClient::reset_email_password(const std::string& email, const std::string& verification_code,
                                                    const std::string& password, const std::string& factor) {
    std::string payload = "{\"email\":" + quote(email)
        + ",\"email_code\":" + quote(verification_code)
        + ",\"new_password\":" + quote(password);
    if (!factor.empty()) payload += ",\"two_fa_code\":" + quote(factor);
    payload += "}";
    return parse_ack_response(send_and_wait("email_password_reset_request", payload), "email_password_reset_response");
}

AckResult ControlPlaneClient::request_email_address_update_code(const std::string& email) {
    return parse_ack_response(
        send_and_wait("email_address_update_code_request", "{\"email\":" + quote(email) + "}"),
        "email_address_update_code_response");
}

AckResult ControlPlaneClient::update_email_address(const std::string& email, const std::string& verification_code,
                                                   const std::string& password, const std::string& factor) {
    std::string payload = "{\"email\":" + quote(email)
        + ",\"email_code\":" + quote(verification_code)
        + ",\"password\":" + quote(password);
    if (!factor.empty()) payload += ",\"two_fa_code\":" + quote(factor);
    payload += "}";
    return parse_ack_response(send_and_wait("email_address_update_request", payload), "email_address_update_response");
}

RegisterResult ControlPlaneClient::register_user(const std::string& username,
                                                 const std::string& password,
                                                 const std::string& display_name,
                                                 const std::string& device_id) {
    return register_email(username, password, display_name.empty() ? username : display_name, device_id, {});
}

RegisterResult ControlPlaneClient::register_email(const std::string& email,
                                                  const std::string& password,
                                                  const std::string& display_name,
                                                  const std::string& device_id,
                                                  const std::string& code) {
    RegisterResult result;
    std::string payload = "{";
    payload += "\"username\":" + quote(email);
    payload += ",\"password\":" + quote(password);
    payload += ",\"display_name\":" + quote(display_name);
    if (!code.empty()) payload += ",\"email_code\":" + quote(code);
    payload += ",\"device_id\":" + quote(device_id);
    payload += ",\"device_label\":" + quote(device_id);
    payload += ",\"platform\":\"desktop\"";
    payload += "}";
    auto response = send_and_wait("register_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "register_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.session_id = extract_string(*payload_obj, "session_id");
    result.user_id = extract_string(*payload_obj, "user_id");
    result.display_name = extract_string(*payload_obj, "display_name");
    result.device_id = extract_string(*payload_obj, "device_id");
    bind_authenticated_session(result.session_id, result.user_id);
    return result;
}

SyncResult ControlPlaneClient::conversation_sync() {
    return conversation_sync_since({});
}

SyncResult ControlPlaneClient::conversation_sync_since(
    const std::vector<SyncCursor>& cursors) {
    SyncResult result;
    std::string payload = "{}";
    if (!cursors.empty()) {
        payload = "{\"cursors\":{";
        bool first = true;
        for (const auto& cursor : cursors) {
            if (cursor.conversation_id.empty() || cursor.last_message_id.empty()) continue;
            if (!first) payload += ",";
            first = false;
            payload += quote(cursor.conversation_id) + ":" + quote(cursor.last_message_id);
        }
        payload += "},\"versions\":{";
        bool first_version = true;
        for (const auto& cursor : cursors) {
            if (cursor.conversation_id.empty()) continue;
            if (!first_version) payload += ",";
            first_version = false;
            payload += quote(cursor.conversation_id) + ":" + std::to_string(cursor.version);
        }
        payload += "},\"preference_versions\":{";
        bool first_preference = true;
        for (const auto& cursor : cursors) {
            if (cursor.conversation_id.empty()) continue;
            if (!first_preference) payload += ",";
            first_preference = false;
            payload += quote(cursor.conversation_id) + ":" + std::to_string(cursor.preference_version);
        }
        payload += "}}";
        if (first && first_version && first_preference) payload = "{}";
    }
    auto response = send_and_wait("conversation_sync", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "conversation_sync") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.full_snapshot = extract_string(*payload_obj, "sync_mode") == "snapshot";
    if (const auto* removed = find_member(*payload_obj, "removed_conversation_ids"); removed && removed->is_array()) {
        for (const auto& id : *removed->as_array()) {
            if (id.is_string()) result.removed_conversation_ids.push_back(*id.as_string());
        }
    }
    const auto* convs = find_member(*payload_obj, "conversations");
    if (!convs || !convs->is_array()) {
        result.ok = true;
        return result;
    }
    for (const auto& conv_val : *convs->as_array()) {
        if (!conv_val.is_object()) continue;
        auto conversation = parse_conversation_descriptor(*conv_val.as_object());
        if (!conversation) {
            result.error_code = "bad_response";
            result.conversations.clear();
            return result;
        }
        result.conversations.push_back(std::move(*conversation));
    }
    result.ok = true;
    return result;
}

SyncResult ControlPlaneClient::conversation_history_page(const std::string& conversation_id,
                                                         const std::string& before_message_id,
                                                         int limit) {
    SyncResult result;
    std::string payload = "{\"conversation_ids\":[" + quote(conversation_id) + "],\"history_limits\":{"
                        + quote(conversation_id) + ":" + std::to_string(limit) + "}";
    if (!before_message_id.empty()) {
        payload += ",\"before_message_ids\":{"
                 + quote(conversation_id) + ":" + quote(before_message_id) + "}";
    }
    payload += "}";
    auto response = send_and_wait("conversation_sync", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "conversation_sync") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    const auto* convs = find_member(*payload_obj, "conversations");
    if (!convs || !convs->is_array()) {
        result.error_code = "bad_response";
        return result;
    }
    for (const auto& conv_val : *convs->as_array()) {
        if (!conv_val.is_object()) {
            result.error_code = "bad_response";
            return result;
        }
        const auto& object = *conv_val.as_object();
        if (extract_string(object, "conversation_id") != conversation_id) {
            continue; // Older services may ignore the optional scope extension.
        }
        if (!result.conversations.empty()) {
            result.error_code = "bad_response";
            result.conversations.clear();
            return result;
        }
        auto conversation = parse_conversation_descriptor(object);
        if (!conversation) {
            result.error_code = "bad_response";
            result.conversations.clear();
            return result;
        }
        result.conversations.push_back(std::move(*conversation));
    }
    if (result.conversations.empty()) {
        result.error_code = "unknown_conversation";
        return result;
    }
    result.ok = true;
    return result;
}

MessageResult ControlPlaneClient::send_message(const std::string& conversation_id,
                                               const std::string& text,
                                               bool silent,
                                               long long scheduled_at_ms) {
    return reply_message(conversation_id, "", text, silent, scheduled_at_ms);
}

MessageResult ControlPlaneClient::send_contact_card(const std::string& conversation_id, const std::string& target_user_id) {
    MessageResult result;
    const auto response = send_and_wait("message_send_contact", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"target_user_id\":" + quote(target_user_id) + "}");
    if (!response) { result.error_code = "transport_error"; return result; }
    const auto payload = parse_payload(*response);
    if (!payload) { result.error_code = "bad_response"; return result; }
    if (extract_type(*response) != "message_deliver") {
        result.error_code = extract_string(*payload, "code");
        result.error_message = extract_string(*payload, "message");
        return result;
    }
    result.ok = true;
    fill_message_result(result, *payload);
    return result;
}

MessageResult ControlPlaneClient::send_contact_card_once(const std::string& conversation_id,
    const backend::ContactCard& card, const std::string& request_id) {
    MessageResult result;
    const auto bounded = [](const std::string& value, std::size_t characters, bool required) {
        const auto count = std::count_if(value.begin(), value.end(), [](unsigned char byte) {
            return (byte & 0xc0) != 0x80;
        });
        return (!required || !value.empty()) && value.size() <= 4 * characters
            && static_cast<std::size_t>(count) <= characters
            && std::none_of(value.begin(), value.end(), [](unsigned char byte) { return byte < 32 || byte == 127; });
    };
    if (!backend::valid_text_send_request_id(request_id) || !bounded(conversation_id, 128, true)
            || !bounded(card.user_id, 128, false) || !bounded(card.display_name, 256, card.user_id.empty())
            || card.vcard.size() > 32 * 1024 || (card.user_id.empty() && card.vcard.empty())
            || std::any_of(card.vcard.begin(), card.vcard.end(), [](unsigned char byte) {
                return (byte < 32 && byte != '\r' && byte != '\n' && byte != '\t') || byte == 127;
            })) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id(), session = session_id();
    if (actor.empty() || session.empty()) {
        result.error_code = "invalid_session";
        return result;
    }
    const auto response = send_and_wait("message_send_contact_once",
        "{\"conversation_id\":" + quote(conversation_id) + ",\"request_id\":" + quote(request_id)
        + ",\"target_user_id\":" + quote(card.user_id) + ",\"display_name\":" + quote(card.display_name)
        + ",\"vcard\":" + quote(card.vcard) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto fail = [] {
        MessageResult failed;
        failed.error_code = "bad_response";
        failed.error_message = "The server did not confirm this contact send operation.";
        return failed;
    };
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || user_id() != actor || session_id() != session
            || string_or_empty(*root.as_object(), "actor_user_id") != actor
            || string_or_empty(*root.as_object(), "session_id") != session) {
        return fail();
    }
    const auto& envelope = *root.as_object();
    const auto* payload_value = find_member(envelope, "payload");
    const auto* payload = payload_value ? payload_value->as_object() : nullptr;
    if (!payload) {
        return fail();
    }
    if (string_or_empty(envelope, "type") == "error") {
        const auto* code = find_member(*payload, "code");
        const auto* message = find_member(*payload, "message");
        if (!code || !code->is_string() || code->as_string()->empty()
                || (message && !message->is_string())) {
            return fail();
        }
        result.error_code = *code->as_string();
        result.error_message = message ? *message->as_string() : std::string{};
        return result;
    }
    const auto* replay_value = find_member(*payload, "replayed");
    const auto* replay = replay_value ? std::get_if<bool>(&replay_value->storage) : nullptr;
    const auto* card_value = find_member(*payload, "contact_card");
    const auto* confirmed_card = card_value ? card_value->as_object() : nullptr;
    const auto* created_value = find_member(*payload, "created_at_ms");
    const auto* created = created_value ? std::get_if<double>(&created_value->storage) : nullptr;
    if (string_or_empty(envelope, "type") != "message_deliver" || !replay || !confirmed_card
            || string_or_empty(*payload, "request_id") != request_id
            || string_or_empty(*payload, "conversation_id") != conversation_id
            || string_or_empty(*payload, "sender_user_id") != actor
            || string_or_empty(*payload, "message_id").empty()
            || !created || !std::isfinite(*created) || *created < 0 || *created > 253402300799999.
            || std::floor(*created) != *created) {
        return fail();
    }
    for (const auto field : {"user_id", "display_name", "username"}) {
        const auto* value = find_member(*confirmed_card, field);
        if (!value || !value->is_string()) {
            return fail();
        }
    }
    const auto confirmed = read_contact_card(*payload);
    if (!confirmed || confirmed->user_id != card.user_id || confirmed->vcard != card.vcard
            || (card.user_id.empty() && (confirmed->display_name != card.display_name || !confirmed->username.empty()))) {
        return fail();
    }
    fill_message_result(result, *payload);
    result.conversation_id = conversation_id;
    result.request_id = request_id;
    result.replayed = *replay;
    return result;
}

MessageResult ControlPlaneClient::service_command(const std::string& conversation_id,
                                                  const std::string& command) {
    MessageResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"command\":" + quote(command) + "}";
    auto response = send_and_wait("service_command", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "message_deliver") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    fill_message_result(result, *payload_obj);
    return result;
}

MessageResult ControlPlaneClient::reply_message(const std::string& conversation_id,
                                                const std::string& reply_to_message_id,
                                                const std::string& text,
                                                bool silent,
                                                long long scheduled_at_ms) {
    return send_text(conversation_id, reply_to_message_id, text, silent, scheduled_at_ms, nullptr);
}

MessageResult ControlPlaneClient::send_formatted_message(const std::string& conversation_id, const std::string& reply_to,
    const std::string& text, const backend::TextFormatting& formatting, bool silent, long long scheduled_at_ms) {
    return send_text(conversation_id, reply_to, text, silent, scheduled_at_ms, &formatting);
}

MessageResult ControlPlaneClient::send_text_once(const std::string& conversation_id, const std::string& text,
    const std::string& request_id, const backend::MessageSendOptions& options,
    const backend::TextFormatting& formatting) {
    if (!backend::valid_text_send_request_id(request_id) || !backend::valid_message_send_options(options)
            || options.media_clear_draft.has_value()) {
        MessageResult result;
        result.error_code = "invalid_input_payload";
        result.error_message = "Invalid text send operation.";
        return result;
    }
    const auto expected_actor = user_id_;
    const auto expected_session = session_id_;
    if (expected_actor.empty()) {
        MessageResult result;
        result.error_code = "invalid_session";
        return result;
    }
    const auto support = check_send_support(options, SendCapabilityMode::Text);
    if (!support.ok) {
        MessageResult result;
        result.error_code = support.error_code;
        result.error_message = support.error_message;
        return result;
    }
    if (expected_actor != user_id_ || expected_session != session_id_) {
        MessageResult result;
        result.error_code = "invalid_session";
        result.error_message = "The account changed before sending this message.";
        return result;
    }
    return send_text(conversation_id, options.reply_to_message_id, text, options.silent, options.scheduled_at_ms,
                     formatting.empty() ? nullptr : &formatting, request_id, options.schedule_repeat_period,
                     options.clear_draft);
}

backend::TextSendPreflight ControlPlaneClient::preflight_text_send(
    const std::vector<backend::TextSendTarget>& targets, const std::string& text,
    const backend::MessageSendOptions& options, const backend::TextFormatting& formatting) {
    backend::TextSendPreflight result;
    const auto rejected = [](const std::string& code) {
        backend::TextSendPreflight error;
        error.error_code = code;
        return error;
    };
    if (targets.empty() || targets.size() > 100 || text.empty()
        || !backend::valid_message_send_options(options) || options.media_clear_draft.has_value()) {
        return rejected("invalid_input_payload");
    }
    const auto valid_id = [](const std::string& value) {
        return value.size() <= 128 && value.find('\0') == std::string::npos;
    };
    std::set<std::pair<std::string, std::string>> unique;
    std::string request = "{\"targets\":[";
    for (const auto& target : targets) {
        if (!valid_id(target.conversation_id) || !valid_id(target.target_user_id)
            || target.conversation_id.empty() == target.target_user_id.empty()
            || !unique.emplace(target.conversation_id, target.target_user_id).second) {
            return rejected("invalid_input_payload");
        }
        if (unique.size() > 1) {
            request += ',';
        }
        request += "{\"conversation_id\":" + quote(target.conversation_id)
            + ",\"target_user_id\":" + quote(target.target_user_id) + '}';
    }
    std::ostringstream encoded;
    write_text_formatting(encoded, formatting, [](auto& out, const auto& value) { out << quote(value); });
    request += "],\"text\":" + quote(text) + ",\"formatting\":" + encoded.str()
        + ",\"reply_to_message_id\":" + quote(options.reply_to_message_id)
        + ",\"silent\":" + (options.silent ? "true" : "false")
        + ",\"scheduled_at_ms\":" + std::to_string(options.scheduled_at_ms)
        + ",\"schedule_repeat_period\":" + std::to_string(options.schedule_repeat_period)
        + ",\"clear_draft\":" + (options.clear_draft ? "true" : "false") + '}';
    return request_send_preflight("message_text_preflight_request", "message_text_preflight_response",
        request, targets);
}

backend::TextSendPreflight ControlPlaneClient::preflight_photo_send(
        const backend::PhotoSendPreflightRequest& input) {
    backend::TextSendPreflight result;
    const auto reject = [&](const std::string& code) {
        result.error_code = code;
        return result;
    };
    if (input.targets.empty() || input.targets.size() > 100 || input.caption.empty()
            || input.filename.empty() || input.filename.find_first_of("/\\") != std::string::npos
            || input.filename.find('\0') != std::string::npos
            || input.mime_type != "image/png"
            || input.size_bytes <= 0 || input.size_bytes > media::photo_max_bytes
            || input.scheduled_at_ms < 0 || input.scheduled_at_ms > 253402300799999LL) {
        return reject("invalid_input_payload");
    }
    backend::MessageSendOptions media_options;
    media_options.media_clear_draft = false;
    media_options.silent = input.silent;
    media_options.scheduled_at_ms = input.scheduled_at_ms;
    auto support = check_send_support(media_options, SendCapabilityMode::ReliableMedia);
    if (support.ok && !input.comment.empty()) {
        auto comment_options = media_options;
        comment_options.media_clear_draft.reset();
        comment_options.clear_draft = false;
        support = check_send_support(comment_options, SendCapabilityMode::Text);
    }
    if (!support.ok) {
        static_cast<backend::AckResult&>(result) = support;
        return result;
    }
    std::set<std::pair<std::string, std::string>> unique;
    std::string request = "{\"targets\":[";
    for (const auto& target : input.targets) {
        const auto valid = [](const std::string& id) {
            return id.size() <= 128 && id.find('\0') == std::string::npos;
        };
        if (!valid(target.conversation_id) || !valid(target.target_user_id)
                || target.conversation_id.empty() == target.target_user_id.empty()
                || !unique.emplace(target.conversation_id, target.target_user_id).second) {
            return reject("invalid_input_payload");
        }
        if (unique.size() > 1) {
            request += ',';
        }
        request += "{\"conversation_id\":" + quote(target.conversation_id)
            + ",\"target_user_id\":" + quote(target.target_user_id) + '}';
    }
    std::ostringstream formatting;
    write_text_formatting(formatting, input.formatting, [](auto& out, const auto& value) { out << quote(value); });
    request += "],\"filename\":" + quote(input.filename) + ",\"mime_type\":" + quote(input.mime_type)
        + ",\"size_bytes\":" + std::to_string(input.size_bytes) + ",\"caption\":" + quote(input.caption)
        + ",\"comment\":" + quote(input.comment) + ",\"formatting\":" + formatting.str()
        + ",\"silent\":" + (input.silent ? "true" : "false")
        + ",\"scheduled_at_ms\":" + std::to_string(input.scheduled_at_ms) + '}';
    return request_send_preflight("message_photo_preflight_request", "message_photo_preflight_response",
        request, input.targets);
}

backend::TextSendPreflight ControlPlaneClient::request_send_preflight(
        const std::string& request_type, const std::string& response_type,
        const std::string& request, const std::vector<backend::TextSendTarget>& targets) {
    backend::TextSendPreflight result;
    const auto rejected = [](const std::string& code) {
        backend::TextSendPreflight error;
        error.error_code = code;
        return error;
    };
    const auto actor = user_id_;
    const auto session = session_id_;
    if (actor.empty() || session.empty()) {
        return rejected("invalid_session");
    }
    const auto response = send_and_wait(request_type, request);
    if (response && (!valid_response_context(*response, actor, session)
            || (extract_type(*response) != response_type && extract_type(*response) != "error"))) {
        return rejected("bad_response");
    }
    const auto payload = parse_domain_response(response, response_type, result);
    if (!payload) {
        return result;
    }
    if (user_id_ != actor || session_id_ != session) {
        return rejected("invalid_session");
    }
    const auto* value = find_member(*payload, "checks");
    const auto* rows = value ? value->as_array() : nullptr;
    if (!rows || rows->size() != targets.size()) {
        return rejected("bad_response");
    }
    for (std::size_t index = 0; index < rows->size(); ++index) {
        const auto* row = (*rows)[index].as_object();
        if (!row) {
            return rejected("bad_response");
        }
        for (const auto* key : {"conversation_id", "target_user_id", "error_code", "error_message"}) {
            const auto* field = find_member(*row, key);
            if (!field || !field->as_string()) {
                return rejected("bad_response");
            }
        }
        const auto* allowed_value = find_member(*row, "allowed");
        const auto* allowed = allowed_value ? std::get_if<bool>(&allowed_value->storage) : nullptr;
        backend::TextSendCheck check;
        check.target = {extract_string(*row, "conversation_id"), extract_string(*row, "target_user_id")};
        check.error_code = extract_string(*row, "error_code");
        check.error_message = extract_string(*row, "error_message");
        if (!allowed || check.target != targets[index] || check.error_code.size() > 128
            || check.error_code.find('\0') != std::string::npos || check.error_message.size() > 4096
            || (*allowed ? !check.error_code.empty() || !check.error_message.empty()
                         : check.error_code.empty() || check.error_message.empty())) {
            return rejected("bad_response");
        }
        check.allowed = *allowed;
        result.checks.push_back(std::move(check));
    }
    result.error_code.clear();
    result.ok = true;
    return result;
}

AckResult ControlPlaneClient::check_send_support(
        const backend::MessageSendOptions& options, const SendCapabilityMode mode) {
    const bool text_policy = mode == SendCapabilityMode::Text && !options.clear_draft;
    const bool album = mode == SendCapabilityMode::PhotoAlbum;
    const bool media_album = mode == SendCapabilityMode::MediaAlbum;
    const bool media_policy = (mode == SendCapabilityMode::Media || mode == SendCapabilityMode::ReliableMedia
        || album || media_album)
        && options.media_clear_draft.has_value();
    const bool reliable_media = mode == SendCapabilityMode::ReliableMedia || album || media_album;
    if (!options.schedule_repeat_period && !text_policy && !media_policy && !reliable_media) {
        return {true, {}, {}};
    }
    const auto actor = user_id_;
    const auto session = session_id_;
    if (actor.empty() || session.empty()) {
        return {false, "invalid_session", "Sign in before sending this message."};
    }
    const auto features = account_features_get();
    if (!features.ok) {
        return {false, features.error_code, features.error_message};
    }
    if (features.user_id != actor || user_id_ != actor || session_id_ != session) {
        return {false, "invalid_session", "The account changed while checking server capabilities."};
    }
    if (options.schedule_repeat_period && !features.scheduled_repeats_supported) {
        return {false, "unsupported_provider", "This server does not support repeating scheduled messages."};
    }
    if (text_policy && !features.text_send_clear_draft_supported) {
        return {false, "unsupported_provider", "This server cannot keep your draft while sending this message."};
    }
    if (media_policy && !features.media_send_clear_draft_supported) {
        return {false, "unsupported_provider", "This server can't apply the draft setting for this attachment."};
    }
    if (reliable_media && !features.media_send_once_supported) {
        return {false, "unsupported_provider", "This server does not support reliable media sends."};
    }
    if (album && !features.photo_album_send_supported) {
        return {false, "unsupported_provider", "This server does not support photo album sends."};
    }
    if (media_album && !features.media_album_send_supported) {
        return {false, "unsupported_provider", "This server does not support media album sends."};
    }
    if (media_album && options.scheduled_at_ms && !features.media_album_send_schedule_supported) {
        return {false, "unsupported_provider", "This server does not support scheduled media albums."};
    }
    if (album && options.scheduled_at_ms && !features.photo_album_send_schedule_supported) {
        return {false, "unsupported_provider", "This server does not support scheduled photo albums."};
    }
    // A capability is not an account permission; Python authorizes each send.
    return {true, {}, {}};
}

MessageResult ControlPlaneClient::send_text(const std::string& conversation_id, const std::string& reply_to_message_id,
                                            const std::string& text, bool silent, long long scheduled_at_ms,
                                            const backend::TextFormatting* formatting, const std::string& request_id,
                                            int schedule_repeat_period, bool clear_draft) {
    MessageResult result;
    const std::string expected_user_id = user_id_;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"text\":" + quote(text);
    if (!request_id.empty()) {
        payload += ",\"request_id\":" + quote(request_id);
    }
    if (!clear_draft) {
        payload += ",\"clear_draft\":false";
    }
    if (!reply_to_message_id.empty()) {
        payload += ",\"reply_to_message_id\":" + quote(reply_to_message_id);
    }
    if (silent) {
        payload += ",\"silent\":true";
    }
    if (scheduled_at_ms > 0) {
        payload += ",\"scheduled_at_ms\":" + std::to_string(scheduled_at_ms);
    }
    if (schedule_repeat_period != 0) {
        payload += ",\"schedule_repeat_period\":" + std::to_string(schedule_repeat_period);
    }
    if (formatting) {
        std::ostringstream encoded;
        write_text_formatting(encoded, *formatting, [](auto& out, const auto& string) { out << quote(string); });
        payload += ",\"formatting\":" + encoded.str();
    }
    payload += "}";
    auto response = send_and_wait(formatting ? "message_send_formatted" : "message_send", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "message_deliver") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        if (!request_id.empty() && (type != "error" || result.error_code.empty())) {
            result.error_code = "bad_response";
        }
        return result;
    }
    if (!request_id.empty()) {
        const auto* replay_value = find_member(*payload_obj, "replayed");
        const auto* replayed = replay_value ? std::get_if<bool>(&replay_value->storage) : nullptr;
        if (extract_string(*payload_obj, "request_id") != request_id || !replayed ||
            extract_string(*payload_obj, "conversation_id") != conversation_id ||
            extract_string(*payload_obj, "sender_user_id") != expected_user_id ||
            extract_string(*payload_obj, "message_id").empty()) {
            result.error_code = "bad_response";
            result.error_message = "The server did not confirm this text send operation.";
            return result;
        }
        result.request_id = request_id;
        result.replayed = *replayed;
        result.conversation_id = conversation_id;
    }
    fill_message_result(result, *payload_obj);
    return result;
}

MessageResult ControlPlaneClient::forward_message(const std::string& source_conversation_id,
                                                 const std::string& source_message_id,
                                                 const std::string& target_conversation_id) {
    return forward_message_with_options(source_conversation_id, source_message_id, target_conversation_id, {});
}

MessageResult ControlPlaneClient::forward_message_with_options(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& target_conversation_id, const backend::MessageForwardOptions& options) {
    MessageResult result;
    const auto valid_identifier = [](const std::string& value) {
        return !value.empty() && value.size() <= 256 && value.find('\0') == std::string::npos;
    };
    if (!options.valid() || !valid_identifier(source_conversation_id) || !valid_identifier(source_message_id)
            || !valid_identifier(target_conversation_id)) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id_;
    const auto key = quote(actor) + ":message_forward:" + quote(source_conversation_id)
        + ":" + quote(source_message_id) + ":" + quote(target_conversation_id)
        + (options.drop_author ? ":no-author" : ":author")
        + (options.drop_media_captions ? ":no-captions" : ":captions")
        + (options.silent ? ":silent" : "")
        + (options.scheduled_at_ms ? ":schedule:" + std::to_string(options.scheduled_at_ms) : "");
    const auto request_id = mutation_requests_->acquire(key);
    if (!request_id) {
        result.error_code = "rate_limited";
        return result;
    }
    result = forward_message_with_request(source_conversation_id, source_message_id,
        target_conversation_id, *request_id, options, actor);
    if (result.ok || result.error_code == "invalid_input_payload" || result.error_code == "unknown_conversation"
            || result.error_code == "conversation_access_denied" || result.error_code == "unknown_message"
            || result.error_code == "message_already_deleted" || result.error_code == "empty_message"
            || result.error_code == "conversation_permission_denied" || result.error_code == "unsupported_provider") {
        mutation_requests_->complete(key, *request_id);
    }
    return result;
}

MessageResult ControlPlaneClient::forward_message_once(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options) {
    const auto actor = user_id_;
    return forward_message_with_request(source_conversation_id, source_message_id,
        target_conversation_id, request_id, options, actor);
}

MessageResult ControlPlaneClient::forward_message_with_request(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options, const std::string& actor) {
    MessageResult result;
    const auto valid_identifier = [](const std::string& value) {
        return !value.empty() && value.size() <= 256 && value.find('\0') == std::string::npos;
    };
    if (!options.valid() || !backend::valid_text_send_request_id(request_id)
            || !valid_identifier(source_conversation_id) || !valid_identifier(source_message_id)
            || !valid_identifier(target_conversation_id)) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    if (options.silent || options.scheduled_at_ms) {
        const auto session = session_id_;
        const auto features = account_features_get();
        if (!features.ok) {
            result.error_code = features.error_code;
            result.error_message = features.error_message;
            return result;
        }
        if (actor.empty() || session.empty() || features.user_id != actor
                || user_id_ != actor || session_id_ != session) {
            result.error_code = "invalid_session";
            return result;
        }
        if ((options.silent && !features.message_forward_silent_supported)
                || (options.scheduled_at_ms && !features.message_forward_schedule_supported)) {
            result.error_code = "unsupported_provider";
            return result;
        }
    }
    const auto response = send_and_wait("message_forward",
        "{\"source_conversation_id\":" + quote(source_conversation_id)
        + ",\"source_message_id\":" + quote(source_message_id)
        + ",\"target_conversation_id\":" + quote(target_conversation_id)
        + ",\"drop_author\":" + (options.drop_author ? "true" : "false")
        + ",\"drop_media_captions\":" + (options.drop_media_captions ? "true" : "false")
        + (options.silent ? ",\"silent\":true" : "")
        + (options.scheduled_at_ms ? ",\"scheduled_at_ms\":" + std::to_string(options.scheduled_at_ms) : "")
        + ",\"request_id\":" + quote(request_id) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto body = parse_payload(*response);
    if (!body) {
        result.error_code = "bad_response";
        return result;
    }
    const auto type = extract_type(*response);
    if (type != "message_deliver") {
        result.error_code = type == "error" ? extract_string(*body, "code") : "bad_response";
        result.error_message = extract_string(*body, "message");
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto boolean = [&](std::string_view name) -> const bool* {
        const auto* value = find_member(*body, name);
        return value ? std::get_if<bool>(&value->storage) : nullptr;
    };
    const auto* replayed = boolean("replayed");
    const auto* drop_author = boolean("drop_author");
    const auto* drop_captions = boolean("drop_media_captions");
    const auto* silent = boolean("silent");
    const auto* message = find_member(*body, "message_id");
    const auto* text = find_member(*body, "text");
    if (!replayed || !drop_author || *drop_author != options.drop_author
            || !silent || *silent != options.silent
            || !drop_captions || *drop_captions != options.drop_media_captions
            || extract_string(*body, "request_id") != request_id
            || extract_string(*body, "conversation_id") != target_conversation_id
            || extract_string(*body, "sender_user_id") != actor
            || extract_string(*body, "source_conversation_id") != source_conversation_id
            || extract_string(*body, "source_message_id") != source_message_id
            || !message || !message->is_string() || !valid_identifier(*message->as_string())
            || !text || !text->is_string()) {
        result.error_code = "bad_response";
        return result;
    }
    fill_message_result(result, *body);
    if (options.scheduled_at_ms) {
        const auto* scheduled = boolean("scheduled");
        const auto* date_value = find_member(*body, "scheduled_at_ms");
        const auto* date = date_value ? std::get_if<double>(&date_value->storage) : nullptr;
        const auto* created_value = find_member(*body, "created_at_ms");
        const auto* created = created_value ? std::get_if<double>(&created_value->storage) : nullptr;
        const auto repeat = read_schedule_repeat_period(*body);
        if (!scheduled || !date || !std::isfinite(*date) || *date < 0
                || *date > 253402300799999.0 || std::floor(*date) != *date
                || !created || !std::isfinite(*created) || *created <= 0
                || *created > 253402300799999.0 || std::floor(*created) != *created
                || *scheduled != (*date > 0) || !repeat || *repeat
                || (*scheduled && result.created_at_ms != static_cast<long long>(*date))
                || (!*replayed && (!*scheduled || static_cast<long long>(*date) != options.scheduled_at_ms))) {
            result = {};
            result.error_code = "bad_response";
            return result;
        }
    }
    const auto valid_checklist = [&] {
        const auto* value = find_member(*body, "checklist");
        if (!value || std::holds_alternative<std::nullptr_t>(value->storage)) {
            return true;
        }
        const auto* object = value->as_object();
        if (!object || !result.checklist) {
            return false;
        }
        for (const auto name : {"allow_add", "allow_mark"}) {
            const auto* flag = find_member(*object, name);
            if (!flag || !std::get_if<bool>(&flag->storage)) {
                return false;
            }
        }
        const auto* tasks = find_member(*object, "tasks");
        for (const auto& item : *tasks->as_array()) {
            const auto& task = *item.as_object();
            const auto* actor = find_member(task, "done_by");
            if (actor && !actor->is_string()) {
                return false;
            }
            const auto* completed = find_member(task, "done_at_ms");
            if (completed) {
                const auto* timestamp = std::get_if<double>(&completed->storage);
                if (!timestamp || !std::isfinite(*timestamp) || *timestamp < 0
                        || *timestamp > 9007199254740991.0 || std::floor(*timestamp) != *timestamp) {
                    return false;
                }
            }
        }
        return true;
    };
    if (!valid_checklist() || !valid_optional_poll(*body) || !valid_optional_contact_card(*body)) {
        result = {};
        result.error_code = "bad_response";
        return result;
    }
    // Replay resolves the current authorized copy, which another device may
    // have edited. Bind its receipt; only a fresh delivery asserts caption removal.
    if ((options.drop_author && (!result.forwarded_from_conversation_id.empty()
            || !result.forwarded_from_message_id.empty() || !result.forwarded_from_sender_user_id.empty()
            || !result.forwarded_from_name.empty()))
            || (options.drop_media_captions && !*replayed && !result.poll && !result.attachment_id.empty()
                && (!result.text.empty() || !result.formatting.empty()))) {
        result = {};
        result.error_code = "bad_response";
        return result;
    }
    result.conversation_id = target_conversation_id;
    result.request_id = request_id;
    result.replayed = *replayed;
    return result;
}

MessageReactionResult ControlPlaneClient::toggle_reaction(const std::string& conversation_id,
                                                          const std::string& message_id,
                                                          const std::string& emoji) {
    MessageReactionResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"message_id\":" + quote(message_id)
                        + ",\"emoji\":" + quote(emoji) + "}";
    auto response = send_and_wait("message_reaction", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "message_reaction_updated") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.conversation_id = extract_string(*payload_obj, "conversation_id");
    result.message_id = extract_string(*payload_obj, "message_id");
    result.actor_user_id = extract_string(*payload_obj, "actor_user_id");
    result.emoji = extract_string(*payload_obj, "emoji");
    result.reaction_summary = extract_string(*payload_obj, "reaction_summary");
    return result;
}

MessagePinResult ControlPlaneClient::set_message_pin(const std::string& conversation_id,
                                                     const std::string& message_id,
                                                     bool pinned) {
    MessagePinResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"message_id\":" + quote(message_id)
                        + ",\"pinned\":" + (pinned ? "true" : "false") + "}";
    auto response = send_and_wait("message_pin", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "message_pin_updated") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.conversation_id = extract_string(*payload_obj, "conversation_id");
    result.message_id = extract_string(*payload_obj, "message_id");
    result.actor_user_id = extract_string(*payload_obj, "actor_user_id");
    result.pinned = extract_bool(*payload_obj, "pinned");
    return result;
}

MessagePinResult ControlPlaneClient::set_message_pin_scoped(
    const std::string& conversation_id, const std::string& message_id,
    bool pinned, backend::MessagePinScope scope) {
    if (scope != backend::MessagePinScope::Everyone && scope != backend::MessagePinScope::OnlyMe) {
        MessagePinResult result;
        result.error_code = "invalid_input_payload";
        return result;
    }
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_id\":" + quote(message_id)
        + ",\"pinned\":" + (pinned ? "true" : "false")
        + ",\"only_for_me\":" + (scope == backend::MessagePinScope::OnlyMe ? "true}" : "false}");
    return request_pin_update("message_pin_scoped_request", payload, conversation_id, message_id, pinned);
}

MessagePinResult ControlPlaneClient::set_message_pin_notify(
    const std::string& conversation_id, const std::string& message_id, bool notify_members) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_id\":" + quote(message_id)
        + ",\"notify_members\":" + (notify_members ? "true}" : "false}");
    return request_pin_update("message_pin_notify_request", payload, conversation_id, message_id, true);
}

namespace {

bool read_pin_integer(const JsonObject& object, const char* key, int& output, int minimum = 0) {
    const auto* value = find_member(object, key);
    const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
    if (!number || !std::isfinite(*number) || std::floor(*number) != *number
            || *number < minimum || *number > 2'147'483'647) {
        return false;
    }
    output = static_cast<int>(*number);
    return true;
}

bool read_pin_boolean(const JsonObject& object, const char* key, bool& output) {
    const auto* value = find_member(object, key);
    const auto* boolean = value ? std::get_if<bool>(&value->storage) : nullptr;
    if (!boolean) {
        return false;
    }
    output = *boolean;
    return true;
}

bool read_pin_string(const JsonObject& object, const char* key, std::string& output) {
    const auto* value = find_member(object, key);
    if (!value || !value->is_string()) {
        return false;
    }
    output = *value->as_string();
    return true;
}

std::string pin_query_json(const backend::MessagePinsQuery& query) {
    return "{\"conversation_id\":" + quote(query.conversation_id)
        + ",\"around_message_id\":" + quote(query.around_message_id)
        + ",\"include_anchor\":" + (query.include_anchor ? "true" : "false")
        + ",\"before_message_id\":" + quote(query.before_message_id)
        + ",\"after_message_id\":" + quote(query.after_message_id)
        + ",\"limit\":" + std::to_string(query.limit)
        + ",\"text_query\":" + quote(query.text_query)
        + ",\"expected_token\":" + quote(query.expected_token)
        + ",\"sender_user_id\":" + quote(query.sender_user_id)
        + ",\"around_created_at_ms\":" + std::to_string(query.around_created_at_ms) + "}";
}

bool pin_message_shape(const JsonObject& object) {
    bool pinned = false, deleted = true, scheduled = true;
    return read_pin_boolean(object, "pinned", pinned) && pinned
        && read_pin_boolean(object, "deleted", deleted) && !deleted
        && read_pin_boolean(object, "scheduled", scheduled) && !scheduled;
}

bool read_pins_payload(const JsonObject& fields, const backend::MessagePinsQuery& query,
                       backend::MessagePinsResult& result) {
    const auto* echoed = find_member(fields, "query");
    const auto* echo = echoed ? echoed->as_object() : nullptr;
    backend::MessagePinsQuery parsed;
    const auto* timestamp_value = echo ? find_member(*echo, "around_created_at_ms") : nullptr;
    const auto* timestamp = timestamp_value ? std::get_if<double>(&timestamp_value->storage) : nullptr;
    if (!timestamp || !std::isfinite(*timestamp) || std::floor(*timestamp) != *timestamp
            || *timestamp < 0 || *timestamp > 9'007'199'254'740'991.0) {
        return false;
    }
    parsed.around_created_at_ms = static_cast<long long>(*timestamp);
    if (!echo || echo->size() != 10
            || !read_pin_string(*echo, "conversation_id", parsed.conversation_id)
            || !read_pin_string(*echo, "around_message_id", parsed.around_message_id)
            || !read_pin_boolean(*echo, "include_anchor", parsed.include_anchor)
            || !read_pin_string(*echo, "before_message_id", parsed.before_message_id)
            || !read_pin_string(*echo, "after_message_id", parsed.after_message_id)
            || !read_pin_integer(*echo, "limit", parsed.limit)
            || !read_pin_string(*echo, "text_query", parsed.text_query)
            || !read_pin_string(*echo, "expected_token", parsed.expected_token)
            || !read_pin_string(*echo, "sender_user_id", parsed.sender_user_id)
            || parsed != query
            || !read_pin_integer(fields, "count", result.count)
            || !read_pin_integer(fields, "matched_count", result.matched_count)
            || !read_pin_integer(fields, "start_index", result.start_index)
            || !read_pin_integer(fields, "selected_index", result.selected_index, -1)
            || !read_pin_string(fields, "top_message_id", result.top_message_id)
            || !read_pin_string(fields, "oldest_message_id", result.oldest_message_id)
            || !read_pin_string(fields, "next_before_message_id", result.next_before_message_id)
            || !read_pin_string(fields, "next_after_message_id", result.next_after_message_id)
            || !read_pin_string(fields, "state_token", result.state_token)
            || !read_pin_string(fields, "page_token", result.page_token)
            || !read_pin_boolean(fields, "can_manage", result.can_manage)
            || !read_pin_boolean(fields, "target_can_pin", result.target_can_pin)
            || !read_pin_boolean(fields, "target_pinned", result.target_pinned)
            || !read_pin_boolean(fields, "target_is_old", result.target_is_old)
            || (!query.expected_token.empty() && query.expected_token != result.page_token)) {
        return false;
    }
    const auto* conversation_value = find_member(fields, "conversation");
    const auto* conversation_object = conversation_value ? conversation_value->as_object() : nullptr;
    const auto* messages = conversation_object ? find_member(*conversation_object, "messages") : nullptr;
    if (!conversation_object || !messages || !messages->is_array()) {
        return false;
    }
    for (const auto& value : *messages->as_array()) {
        if (!value.is_object() || !pin_message_shape(*value.as_object())) {
            return false;
        }
    }
    auto conversation = parse_conversation_descriptor(*conversation_object);
    if (!conversation || conversation->messages.size() != messages->as_array()->size()
            || conversation->conversation_id != query.conversation_id
            || std::find(conversation->participant_user_ids.begin(), conversation->participant_user_ids.end(),
                std::string{}) != conversation->participant_user_ids.end()) {
        return false;
    }
    const auto* selected = find_member(fields, "selected_message");
    if (!selected) {
        return false;
    }
    if (!std::holds_alternative<std::nullptr_t>(selected->storage)) {
        if (!selected->is_object() || !pin_message_shape(*selected->as_object())) {
            return false;
        }
        auto wrapper = *conversation_object;
        wrapper["messages"] = JsonValue{JsonArray{*selected}};
        auto selected_conversation = parse_conversation_descriptor(wrapper);
        if (!selected_conversation || selected_conversation->messages.size() != 1) {
            return false;
        }
        result.selected_message = std::move(selected_conversation->messages.front());
    }
    result.conversation = std::move(*conversation);
    result.query = query;
    result.ok = true;
    auto initial = result;
    initial.query.before_message_id.clear();
    initial.query.after_message_id.clear();
    chat::PinnedMessagesState validation;
    validation.reset("response", query.conversation_id);
    return validation.apply("response", initial);
}

} // namespace

backend::MessagePinsResult ControlPlaneClient::message_pins(const backend::MessagePinsQuery& query) {
    backend::MessagePinsResult result;
    if (!chat::valid_message_pins_query(query)) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id();
    const auto session = session_id();
    const auto response = send_and_wait("message_pins_request", pin_query_json(query));
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object() || actor.empty() || session.empty()
            || user_id() != actor || session_id() != session
            || string_or_empty(*root.as_object(), "actor_user_id") != actor
            || string_or_empty(*root.as_object(), "session_id") != session) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* value = find_member(envelope, "payload");
    const auto* fields = value ? value->as_object() : nullptr;
    if (fields && string_or_empty(envelope, "type") == "error") {
        fill_ack_error(result, *fields);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    if (!fields || string_or_empty(envelope, "type") != "message_pins_response"
            || !read_pins_payload(*fields, query, result)
            || std::find(result.conversation.participant_user_ids.begin(),
                result.conversation.participant_user_ids.end(), actor) == result.conversation.participant_user_ids.end()) {
        result = {};
        result.error_code = "bad_response";
    }
    return result;
}

backend::MessagePinsClearResult ControlPlaneClient::clear_message_pins(
    const std::string& conversation_id, const std::string& expected_token, int expected_count) {
    backend::MessagePinsClearResult result;
    if (conversation_id.empty() || !chat::valid_pin_token(expected_token) || expected_count < 0) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id();
    const auto session = session_id();
    const auto response = send_and_wait("message_pins_clear_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"expected_token\":" + quote(expected_token) + ",\"expected_count\":" + std::to_string(expected_count) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object() || actor.empty() || session.empty()
            || user_id() != actor || session_id() != session
            || string_or_empty(*root.as_object(), "actor_user_id") != actor
            || string_or_empty(*root.as_object(), "session_id") != session) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* value = find_member(envelope, "payload");
    const auto* fields = value ? value->as_object() : nullptr;
    if (fields && string_or_empty(envelope, "type") == "error") {
        fill_ack_error(result, *fields);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    if (!fields || string_or_empty(envelope, "type") != "message_pins_clear_response"
            || !read_pin_string(*fields, "conversation_id", result.conversation_id)
            || result.conversation_id != conversation_id
            || !read_pin_string(*fields, "expected_token", result.expected_token)
            || result.expected_token != expected_token
            || !read_pin_integer(*fields, "affected_count", result.affected_count)
            || (result.affected_count != 0 && result.affected_count != expected_count)
            || !read_pin_integer(*fields, "remaining_count", result.remaining_count) || result.remaining_count != 0
            || !read_pin_string(*fields, "state_token", result.state_token) || !chat::valid_pin_token(result.state_token)
            || !read_pin_integer(*fields, "version", result.version)) {
        result = {};
        result.error_code = "bad_response";
        return result;
    }
    result.ok = true;
    return result;
}

MessagePinResult ControlPlaneClient::request_pin_update(
    const std::string& operation, const std::string& payload,
    const std::string& conversation_id, const std::string& message_id, bool pinned) {
    MessagePinResult result;
    if (conversation_id.empty() || message_id.empty()) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto expected_actor = user_id();
    const auto expected_session = session_id();
    const auto response = send_and_wait(operation, payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || expected_actor.empty() || expected_session.empty()
            || user_id() != expected_actor || session_id() != expected_session
            || string_or_empty(*root.as_object(), "actor_user_id") != expected_actor
            || string_or_empty(*root.as_object(), "session_id") != expected_session) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* body = find_member(envelope, "payload");
    const auto* fields = body ? body->as_object() : nullptr;
    if (fields && string_or_empty(envelope, "type") == "error") {
        result.error_code = string_or_empty(*fields, "code");
        result.error_message = string_or_empty(*fields, "message");
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto* value = fields ? find_member(*fields, "pinned") : nullptr;
    const auto* confirmed = value ? std::get_if<bool>(&value->storage) : nullptr;
    if (string_or_empty(envelope, "type") != "message_pin_updated" || !confirmed
            || *confirmed != pinned
            || string_or_empty(*fields, "conversation_id") != conversation_id
            || string_or_empty(*fields, "message_id") != message_id
            || string_or_empty(*fields, "actor_user_id") != expected_actor) {
        result.error_code = "bad_response";
        return result;
    }
    result.conversation_id = conversation_id;
    result.message_id = message_id;
    result.actor_user_id = expected_actor;
    result.pinned = *confirmed;
    result.ok = true;
    return result;
}

MessageResult ControlPlaneClient::send_attachment(const std::string& conversation_id,
                                                  const std::string& caption,
                                                  const std::string& filename,
                                                  const std::string& mime_type,
                                                  const std::string& content) {
    MessageResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"caption\":" + quote(caption)
                        + ",\"filename\":" + quote(filename)
                        + ",\"mime_type\":" + quote(mime_type.empty() ? "application/octet-stream" : mime_type)
                        + ",\"content_b64\":" + quote(base64_encode(content))
                        + ",\"size_bytes\":" + std::to_string(content.size()) + "}";
    auto response = send_and_wait("message_send_attachment", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "message_deliver") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    fill_message_result(result, *payload_obj);
    if (starts_with(result.mime_type, "text/")) {
        result.preview_text = text_preview(content);
    }
    return result;
}

MessageResult ControlPlaneClient::send_attachment_chunked(
    const std::string& conversation_id,
    const std::string& caption,
    const std::string& filename,
    const std::string& mime_type,
    const std::string& content,
    ChunkedUploadProgressCallback progress,
    std::size_t chunk_size) {
    return send_configured_attachment(conversation_id, caption, filename, mime_type, content, {}, {}, progress, chunk_size);
}

MessageResult ControlPlaneClient::send_configured_attachment(
    const std::string& conversation_id,
    const std::string& caption,
    const std::string& filename,
    const std::string& mime_type,
    const std::string& content,
    const backend::MessageSendOptions& options,
    const backend::TextFormatting& formatting,
    ChunkedUploadProgressCallback progress,
    std::size_t chunk_size,
    const media::DocumentMedia* attributes) {
    return upload_attachment(conversation_id, caption, filename, mime_type, content, options, formatting,
                             attributes, std::move(progress), chunk_size);
}

MessageResult ControlPlaneClient::send_attachment_with_document_media(
    const std::string& conversation_id, const std::string& caption, const std::string& filename,
    const std::string& mime_type, const std::string& content, const media::DocumentMedia& attributes) {
    return send_attachment_chunked_with_document_media(
        conversation_id, caption, filename, mime_type, content, attributes, {}, 256 * 1024);
}

MessageResult ControlPlaneClient::send_attachment_chunked_with_document_media(
    const std::string& conversation_id, const std::string& caption, const std::string& filename,
    const std::string& mime_type, const std::string& content, const media::DocumentMedia& attributes,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return upload_attachment(conversation_id, caption, filename, mime_type, content, {}, {},
                             &attributes, std::move(progress), chunk_size);
}

MessageResult ControlPlaneClient::send_attachment_once(
    const std::string& conversation_id, const std::string& caption, const std::string& filename,
    const std::string& mime_type, const std::string& content, const std::string& request_id,
    const backend::MessageSendOptions& options, const backend::TextFormatting& formatting,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size, const media::DocumentMedia* attributes) {
    if (!backend::valid_send_request_id(request_id) || options.media_clear_draft.value_or(false)) {
        MessageResult result;
        result.error_code = "invalid_input_payload";
        result.error_message = "Reliable media sends require a valid operation key and preserve the cloud draft.";
        return result;
    }
    const auto frozen_peer = conversation_id;
    const auto frozen_caption = caption;
    const auto frozen_filename = filename;
    const auto frozen_mime = mime_type;
    const auto frozen_key = request_id;
    const auto frozen_options = options;
    const auto frozen_formatting = formatting;
    const std::optional<media::DocumentMedia> frozen_attributes = attributes
        ? std::optional<media::DocumentMedia>(*attributes) : std::nullopt;
    // The synchronous caller retains the stable body; metadata cannot change in progress callbacks.
    return upload_attachment(frozen_peer, frozen_caption, frozen_filename, frozen_mime, content,
        frozen_options, frozen_formatting, frozen_attributes ? &*frozen_attributes : nullptr,
        std::move(progress), chunk_size, frozen_key);
}

std::optional<std::string> ControlPlaneClient::upload_content(
    const ChunkedUploadRequest& request, const std::string& content,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size, backend::AckResult& error) {
    const bool once = !request.request_id.empty();
    const auto current = [&] {
        return !request.require_binding
            || (user_id_ == request.expected_actor && session_id_ == request.expected_session);
    };
    const auto failed = [&](const char* code, const char* message) -> std::optional<std::string> {
        error.error_code = code;
        error.error_message = message;
        return {};
    };
    const auto retired = [&] {
        return failed("invalid_session", "The account changed while sending this attachment.");
    };
    const auto invalid = [&] {
        return failed("bad_response", "The attachment acknowledgement does not match the original upload.");
    };
    if (!current()) {
        return retired();
    }
    const auto init_response = send_and_wait(request.init_type, request.init_payload);
    if (!current()) {
        return retired();
    }
    const auto initialized = parse_domain_response(init_response, "attachment_upload_init_response", error);
    if (!initialized) {
        return {};
    }
    if (once && extract_string(*initialized, "request_id") != request.request_id) {
        return invalid();
    }
    const auto upload_id = extract_string(*initialized, "upload_id");
    if (upload_id.empty()) {
        return invalid();
    }
    const auto suggested = read_nonnegative_integer(*initialized, "chunk_size");
    if (once && (!suggested || *suggested == 0)) {
        return invalid();
    }
    const auto server_chunk = suggested ? static_cast<std::size_t>(*suggested) : 0;
    if (server_chunk > 0 && server_chunk < chunk_size) {
        chunk_size = server_chunk;
    }
    if (chunk_size == 0) {
        chunk_size = 256 * 1024;
    }
    const auto request_key = once ? ",\"request_id\":" + quote(request.request_id) : std::string();
    const auto total = content.size();
    if (progress) {
        progress(0, total);
    }
    std::size_t offset = 0;
    int sequence = 0;
    while (offset < total) {
        if (!current()) {
            return retired();
        }
        const auto size = (std::min)(chunk_size, total - offset);
        const auto payload = "{\"upload_id\":" + quote(upload_id) + request_key
            + ",\"sequence\":" + std::to_string(sequence)
            + ",\"content_b64\":" + quote(base64_encode(content.substr(offset, size))) + '}';
        const auto response = send_and_wait(
            once ? "attachment_upload_chunk_once_request" : "attachment_upload_chunk_request", payload);
        if (!current()) {
            return retired();
        }
        const auto chunk = parse_domain_response(response, "attachment_upload_chunk_ack", error);
        if (!chunk) {
            return {};
        }
        if (once && (extract_string(*chunk, "request_id") != request.request_id
            || extract_string(*chunk, "upload_id") != upload_id
            || read_nonnegative_integer(*chunk, "sequence") != sequence
            || read_nonnegative_integer(*chunk, "received_bytes") != static_cast<long long>(offset + size))) {
            return invalid();
        }
        offset += size;
        if (progress) {
            progress(offset, total);
        }
        ++sequence;
    }
    if (!current()) {
        return retired();
    }
    const auto response = send_and_wait(request.complete_type,
        "{\"upload_id\":" + quote(upload_id) + request_key + request.complete_fields + '}');
    if (!current()) {
        return retired();
    }
    if (!response) {
        error.error_code = "transport_error";
    }
    return response;
}

MessageResult ControlPlaneClient::upload_attachment(
    const std::string& conversation_id, const std::string& caption, const std::string& filename,
    const std::string& mime_type, const std::string& content, const backend::MessageSendOptions& options,
    const backend::TextFormatting& formatting, const media::DocumentMedia* attributes,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size, const std::string& request_id) {
    MessageResult result;
    const bool once = !request_id.empty();
    if (attributes && !media::valid_document_media_for_mime(*attributes, mime_type)) {
        result.error_code = "invalid_document_media";
        result.error_message = "Invalid document media attributes.";
        return result;
    }
    if (!backend::valid_message_send_options(options)) {
        result.error_code = "invalid_attachment_payload";
        return result;
    }
    if (!options.clear_draft) {
        result.error_code = "unsupported_provider";
        result.error_message = "Keeping the cloud draft for media isn't supported by this provider.";
        return result;
    }

    const auto expected_actor = user_id_;
    const auto expected_session = session_id_;
    const auto support = check_send_support(options,
        once ? SendCapabilityMode::ReliableMedia : SendCapabilityMode::Media);
    if (!support.ok) {
        result.error_code = support.error_code;
        result.error_message = support.error_message;
        return result;
    }

    // ---- 1. init ----
    std::string init_payload =
        "{\"conversation_id\":" + quote(conversation_id)
      + ",\"filename\":" + quote(filename)
      + ",\"mime_type\":" + quote(mime_type.empty() ? "application/octet-stream" : mime_type)
      + ",\"total_size_bytes\":" + std::to_string(content.size());
    if (once) {
        init_payload += ",\"request_id\":" + quote(request_id);
    }
    const bool configured = attributes || !options.is_default() || !formatting.empty();
    if (configured) {
        init_payload += ",\"options\":{\"silent\":" + std::string(options.silent ? "true" : "false")
            + ",\"scheduled_at_ms\":" + std::to_string(options.scheduled_at_ms)
            + ",\"reply_to_message_id\":" + quote(options.reply_to_message_id);
        if (options.schedule_repeat_period != 0) {
            init_payload += ",\"schedule_repeat_period\":" + std::to_string(options.schedule_repeat_period);
        }
        if (options.media_clear_draft.has_value()) {
            init_payload += ",\"clear_draft\":" + std::string(*options.media_clear_draft ? "true" : "false");
        }
        if (!formatting.empty()) {
            std::ostringstream encoded;
            write_text_formatting(encoded, formatting, [](auto& out, const auto& value) { out << quote(value); });
            init_payload += ",\"formatting\":" + encoded.str();
        }
        if (attributes) {
            init_payload += ",\"document_media\":" + document_media_json(*attributes);
        }
        init_payload += '}';
    }
    init_payload += '}';
    ChunkedUploadRequest request;
    request.init_type = once ? "attachment_upload_init_once_request"
        : configured ? "attachment_upload_init_configured_request" : "attachment_upload_init_request";
    request.init_payload = std::move(init_payload);
    request.complete_type = once ? "attachment_upload_complete_once_request" : "attachment_upload_complete_request";
    request.complete_fields = ",\"caption\":" + quote(caption);
    request.request_id = request_id;
    request.expected_actor = expected_actor;
    request.expected_session = expected_session;
    request.require_binding = once || options.media_clear_draft.has_value();
    backend::AckResult upload_error;
    const auto complete_resp = upload_content(request, content, std::move(progress), chunk_size, upload_error);
    if (!complete_resp) {
        result.error_code = std::move(upload_error.error_code);
        result.error_message = std::move(upload_error.error_message);
        return result;
    }
    const auto invalid_acknowledgement = [] {
        MessageResult error;
        error.error_code = "bad_response";
        error.error_message = "The attachment acknowledgement does not match the original upload.";
        return error;
    };
    auto complete_obj = parse_payload(*complete_resp);
    if (!complete_obj || extract_type(*complete_resp) != "message_deliver") {
        if (complete_obj) {
            result.error_code = extract_string(*complete_obj, "code");
            result.error_message = extract_string(*complete_obj, "message");
        } else {
            result.error_code = "bad_response";
        }
        return result;
    }
    bool replayed = false;
    if (once) {
        const auto* value = find_member(*complete_obj, "replayed");
        const auto* flag = value ? std::get_if<bool>(&value->storage) : nullptr;
        if (!flag || extract_string(*complete_obj, "request_id") != request_id) {
            return invalid_acknowledgement();
        }
        replayed = *flag;
    }
    const auto size = read_nonnegative_integer(*complete_obj, "size_bytes");
    if ((once || options.media_clear_draft.has_value())
            && (!size || *size <= 0 || (!replayed && *size != static_cast<long long>(content.size())))) {
        return invalid_acknowledgement();
    }
    fill_message_result(result, *complete_obj);
    if ((once || options.media_clear_draft.has_value())
            && (result.conversation_id != conversation_id || result.sender_user_id != expected_actor
                || result.message_id.empty() || result.attachment_id.empty()
                || (once && (result.filename.empty() || result.mime_type.empty()))
                || (!replayed && (result.filename != filename
                    || (once && result.mime_type != (mime_type.empty() ? "application/octet-stream" : mime_type))
                    || result.size_bytes != static_cast<long long>(content.size()))))) {
        return invalid_acknowledgement();
    }
    if (once) {
        result.request_id = request_id;
        result.replayed = replayed;
    }
    return result;
}

AttachmentFetchResult ControlPlaneClient::fetch_attachment(const std::string& attachment_id) {
    AttachmentFetchResult result;
    std::string payload = "{\"attachment_id\":" + quote(attachment_id) + "}";
    auto response = send_and_wait("attachment_fetch_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "attachment_fetch_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.attachment_id = extract_string(*payload_obj, "attachment_id");
    result.conversation_id = extract_string(*payload_obj, "conversation_id");
    result.uploader_user_id = extract_string(*payload_obj, "uploader_user_id");
    result.filename = extract_string(*payload_obj, "filename");
    result.mime_type = extract_string(*payload_obj, "mime_type");
    result.size_bytes = extract_number(*payload_obj, "size_bytes");
    result.content = base64_decode(extract_string(*payload_obj, "content_b64"));
    return result;
}

backend::AttachmentChunkResult ControlPlaneClient::fetch_attachment_chunk(const std::string& attachment_id,
                                                                          long long offset_bytes,
                                                                          std::size_t limit_bytes) {
    backend::AttachmentChunkResult result;
    if (attachment_id.empty() || offset_bytes < 0 || limit_bytes == 0 ||
        limit_bytes > backend::attachment_chunk_max_bytes) {
        result.error_code = "invalid_attachment_chunk";
        return result;
    }
    const auto payload = "{\"attachment_id\":" + quote(attachment_id) +
                         ",\"offset_bytes\":" + std::to_string(offset_bytes) +
                         ",\"limit_bytes\":" + std::to_string(limit_bytes) + "}";
    const auto response = send_and_wait("attachment_fetch_chunk_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto object = parse_payload(*response);
    if (!object) {
        result.error_code = "bad_attachment_chunk";
        return result;
    }
    if (extract_type(*response) != "attachment_fetch_chunk_response") {
        result.error_code = extract_string(*object, "code");
        result.error_message = extract_string(*object, "message");
        if (result.error_code.empty()) {
            result.error_code = "bad_attachment_chunk";
        }
        return result;
    }
    const auto invalid = [&] {
        result.content.clear();
        result.error_code = "bad_attachment_chunk";
        result.error_message = "The service returned an invalid attachment byte range.";
        return result;
    };
    for (const auto key :
         {"attachment_id", "conversation_id", "uploader_user_id", "filename", "mime_type", "content_b64"}) {
        const auto* value = find_member(*object, key);
        if (!value || !value->is_string()) {
            return invalid();
        }
    }
    const auto size = read_nonnegative_integer(*object, "size_bytes");
    const auto offset = read_nonnegative_integer(*object, "offset_bytes");
    const auto* complete_value = find_member(*object, "complete");
    const auto* complete = complete_value ? std::get_if<bool>(&complete_value->storage) : nullptr;
    if (!size || !offset || !complete || *offset != offset_bytes || *offset > *size ||
        extract_string(*object, "attachment_id") != attachment_id) {
        return invalid();
    }
    const auto expected = std::min<long long>(static_cast<long long>(limit_bytes), *size - *offset);
    const auto encoded = extract_string(*object, "content_b64");
    if (encoded.size() != (static_cast<std::size_t>(expected) + 2) / 3 * 4 ||
        *complete != (*offset + expected == *size)) {
        return invalid();
    }
    auto content = base64_decode(encoded);
    if (content.size() != static_cast<std::size_t>(expected) || base64_encode(content) != encoded) {
        return invalid();
    }
    result.attachment_id = attachment_id;
    result.conversation_id = extract_string(*object, "conversation_id");
    result.uploader_user_id = extract_string(*object, "uploader_user_id");
    result.filename = extract_string(*object, "filename");
    result.mime_type = extract_string(*object, "mime_type");
    result.size_bytes = *size;
    result.offset_bytes = *offset;
    result.complete = *complete;
    result.content = std::move(content);
    result.ok = true;
    return result;
}

AckResult ControlPlaneClient::send_typing_pulse(const std::string& conversation_id,
                                                bool is_typing) {
    // M147: pure passthrough — server fanouts to other participants.
    // Callers typically fire-and-forget; we still parse the response so
    // a CONVERSATION_ACCESS_DENIED / UNKNOWN_CONVERSATION can surface
    // through ok=false on the caller side.
    AckResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"is_typing\":" + (is_typing ? "true" : "false") + "}";
    auto response = send_and_wait("typing_pulse", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type == "typing_pulse") {
        result.ok = true;
    } else {
        auto payload_obj = parse_payload(*response);
        if (payload_obj) {
            result.error_code = extract_string(*payload_obj, "code");
            result.error_message = extract_string(*payload_obj, "message");
        } else {
            result.error_code = "bad_response";
        }
    }
    return result;
}

AckResult ControlPlaneClient::mark_read(const std::string& conversation_id,
                                        const std::string& message_id) {
    AckResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"message_id\":" + quote(message_id) + "}";
    auto response = send_and_wait("message_read", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type == "message_read_update") {
        result.ok = true;
    } else {
        auto payload_obj = parse_payload(*response);
        if (payload_obj) {
            result.error_code = extract_string(*payload_obj, "code");
            result.error_message = extract_string(*payload_obj, "message");
        } else {
            result.error_code = "bad_response";
        }
    }
    return result;
}

backend::MessageMentionsResult ControlPlaneClient::mark_message_mentions_read(
        const std::string& conversation_id, const std::vector<std::string>& message_ids) {
    backend::MessageMentionsResult result;
    std::set<std::string> expected;
    if (conversation_id.empty() || conversation_id.size() > 256
            || message_ids.empty() || message_ids.size() > 100) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    for (const auto& id : message_ids) {
        if (id.empty() || id.size() > 256 || !expected.insert(id).second) {
            result.error_code = "invalid_input_payload";
            return result;
        }
    }
    const auto owner = user_id();
    const auto session = session_id();
    const auto response = send_and_wait("message_mentions_read_request",
        "{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_ids\":" + quote_string_array(message_ids) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || owner != user_id() || session != session_id()
            || string_or_empty(*root.as_object(), "actor_user_id") != owner) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    if (string_or_empty(envelope, "type") == "error"
            && string_or_empty(envelope, "session_id") == session) {
        const auto* value = find_member(envelope, "payload");
        const auto* fields = value ? value->as_object() : nullptr;
        result.error_code = fields ? string_or_empty(*fields, "code") : "bad_response";
        result.error_message = fields ? string_or_empty(*fields, "message") : std::string();
        return result;
    }
    const auto parsed = read_message_mentions_update(envelope, session, owner);
    if (!parsed || parsed->state.conversation_id != conversation_id
            || parsed->messages.size() != expected.size()
            || string_or_empty(envelope, "type") != "message_mentions_read_response") {
        result.error_code = "bad_response";
        return result;
    }
    for (const auto& row : parsed->messages) {
        if (!expected.contains(row.message_id) || row.status.unread) {
            result.error_code = "bad_response";
            return result;
        }
    }
    return *parsed;
}

backend::MessageMediaReadResult ControlPlaneClient::mark_message_media_read(
        const backend::MessageMediaReadTarget& target) {
    backend::MessageMediaReadResult result;
    if (target.conversation_id.empty() || target.conversation_id.size() > 256
            || target.message_id.empty() || target.message_id.size() > 256
            || target.attachment_id.empty() || target.attachment_id.size() > 256) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto expected_user = user_id();
    const auto expected_session = session_id();
    const auto response = send_and_wait("message_media_read", "{\"conversation_id\":" + quote(target.conversation_id)
        + ",\"message_id\":" + quote(target.message_id) + ",\"attachment_id\":" + quote(target.attachment_id) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || expected_user.empty() || expected_session.empty()
            || user_id() != expected_user || session_id() != expected_session
            || string_or_empty(*root.as_object(), "session_id") != expected_session
            || string_or_empty(*root.as_object(), "actor_user_id") != expected_user) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    if (string_or_empty(envelope, "type") == "error") {
        const auto* value = find_member(envelope, "payload");
        const auto* fields = value ? value->as_object() : nullptr;
        if (fields) {
            fill_ack_error(result, *fields);
        }
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto confirmed = read_media_read_update(envelope);
    if (!confirmed || *confirmed != target) {
        result.error_code = "bad_response";
        return result;
    }
    result.target = *confirmed;
    result.ok = true;
    return result;
}

backend::ConversationReadResult ControlPlaneClient::mark_read_with_state(
        const std::string& conversation_id, const std::string& message_id) {
    backend::ConversationReadResult result;
    const auto expected_user = user_id();
    const auto expected_session = session_id();
    const auto response = send_and_wait("message_read", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_id\":" + quote(message_id) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* payload_value = find_member(envelope, "payload");
    const auto* payload = payload_value ? payload_value->as_object() : nullptr;
    if (string_or_empty(envelope, "type") == "error" && payload) {
        result.error_code = string_or_empty(*payload, "code");
        result.error_message = string_or_empty(*payload, "message");
        return result;
    }
    if (!payload || string_or_empty(envelope, "type") != "message_read_update"
            || string_or_empty(envelope, "session_id") != expected_session
            || string_or_empty(envelope, "actor_user_id") != expected_user
            || string_or_empty(*payload, "conversation_id") != conversation_id
            || string_or_empty(*payload, "reader_user_id") != expected_user
            || string_or_empty(*payload, "last_read_message_id").empty()) {
        result.error_code = "bad_response";
        return result;
    }
    if (find_member(envelope, "unread_state")) {
        result.unread_state = parse_conversation_unread_state(envelope);
        if (!result.unread_state || result.unread_state->user_id != expected_user
                || result.unread_state->conversation_id != conversation_id) {
            result.error_code = "bad_response";
            result.unread_state.reset();
            return result;
        }
    }
    if (!valid_conversation_preferences_state(envelope)) {
        result.error_code = "bad_response";
        return result;
    }
    result.preferences_state = parse_conversation_preferences_state(envelope);
    if (result.preferences_state && (result.preferences_state->user_id != expected_user
            || result.preferences_state->conversation_id != conversation_id)) {
        result.error_code = "bad_response";
        result.preferences_state.reset();
        return result;
    }
    result.ok = true;
    result.conversation_id = conversation_id;
    result.last_read_message_id = string_or_empty(*payload, "last_read_message_id");
    return result;
}

MessageResult ControlPlaneClient::edit_message(const std::string& conversation_id,
                                               const std::string& message_id,
                                               const std::string& new_text) {
    return edit_text(conversation_id, message_id, new_text, nullptr);
}

MessageResult ControlPlaneClient::edit_formatted_message(const std::string& conversation_id, const std::string& message_id,
    const std::string& text, const backend::TextFormatting& formatting) {
    return edit_text(conversation_id, message_id, text, &formatting);
}

MessageResult ControlPlaneClient::edit_text(const std::string& conversation_id, const std::string& message_id,
    const std::string& new_text, const backend::TextFormatting* formatting) {
    MessageResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"message_id\":" + quote(message_id)
                        + ",\"text\":" + quote(new_text);
    if (formatting) {
        std::ostringstream encoded;
        write_text_formatting(encoded, *formatting, [](auto& out, const auto& string) { out << quote(string); });
        payload += ",\"formatting\":" + encoded.str();
    }
    auto response = send_and_wait(formatting ? "message_edit_formatted" : "message_edit", payload + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "message_edited") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.message_id = extract_string(*payload_obj, "message_id");
    result.sender_user_id = extract_string(*payload_obj, "sender_user_id");
    result.text = extract_string(*payload_obj, "text");
    result.formatting = read_text_formatting(*payload_obj);
    return result;
}

AckResult ControlPlaneClient::delete_message(const std::string& conversation_id,
                                             const std::string& message_id) {
    AckResult result;
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"message_id\":" + quote(message_id) + "}";
    auto response = send_and_wait("message_delete", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type == "message_deleted") {
        result.ok = true;
    } else {
        auto payload_obj = parse_payload(*response);
        if (payload_obj) {
            result.error_code = extract_string(*payload_obj, "code");
            result.error_message = extract_string(*payload_obj, "message");
        } else {
            result.error_code = "bad_response";
        }
    }
    return result;
}

AckResult ControlPlaneClient::delete_messages(const std::string& conversation_id,
                                             const std::vector<std::string>& message_ids,
                                             bool for_everyone) {
    const auto valid_identifier = [](const std::string& value) {
        return !value.empty() && value.size() <= 256 && value.find('\0') == std::string::npos;
    };
    if (!valid_identifier(conversation_id) || message_ids.empty() || message_ids.size() > 100
        || !std::all_of(message_ids.begin(), message_ids.end(), valid_identifier)) {
        return {false, "invalid_input_payload", "Choose valid messages to delete."};
    }
    const std::set<std::string> expected(message_ids.begin(), message_ids.end());
    if (expected.size() != message_ids.size()) {
        return {false, "invalid_input_payload", "Choose unique messages to delete."};
    }
    const std::vector<std::string> canonical(expected.begin(), expected.end());
    const auto key = quote(user_id_) + ":message_delete:" + quote(conversation_id)
        + ":" + quote_string_array(canonical) + (for_everyone ? ":everyone" : ":account");
    const auto request_id = mutation_requests_->acquire(key);
    if (!request_id) {
        return {false, "rate_limited", "Could not start another pending deletion. Try again later."};
    }
    using WireType = telegram_like::shared::protocol::MessageType;
    const auto response = send_and_wait(
        std::string(telegram_like::shared::protocol::to_string(WireType::kMessageDeleteBatchRequest)),
        "{\"conversation_id\":" + quote(conversation_id)
            + ",\"message_ids\":" + quote_string_array(message_ids)
            + ",\"for_everyone\":" + (for_everyone ? "true" : "false")
            + ",\"request_id\":" + quote(*request_id) + "}");
    auto result = parse_ack_response(response, std::string(
        telegram_like::shared::protocol::to_string(WireType::kMessageDeleteBatchResponse)));
    if (!result.ok) {
        if (result.error_code == "invalid_input_payload" || result.error_code == "unknown_conversation"
            || result.error_code == "conversation_access_denied" || result.error_code == "message_delete_denied"
            || result.error_code == "conversation_permission_denied" || result.error_code == "unknown_message"
            || result.error_code == "unsupported_provider") {
            mutation_requests_->complete(key, *request_id);
        }
        return result;
    }
    const auto body = response ? parse_payload(*response) : std::nullopt;
    const auto* removed = body ? find_member(*body, "deleted_message_ids") : nullptr;
    const auto* everyone = body ? find_member(*body, "for_everyone") : nullptr;
    const auto* scope = everyone ? std::get_if<bool>(&everyone->storage) : nullptr;
    if (!body || !removed || !removed->is_array() || !scope || *scope != for_everyone
        || extract_string(*body, "conversation_id") != conversation_id
        || extract_string(*body, "request_id") != *request_id) {
        return {false, "bad_response", "The server did not confirm this deletion request."};
    }
    std::set<std::string> actual;
    for (const auto& value : *removed->as_array()) {
        if (!value.is_string() || !actual.insert(*value.as_string()).second) {
            return {false, "bad_response", "The server returned invalid message identifiers."};
        }
    }
    if (actual != expected) {
        return {false, "bad_response", "The server did not confirm the complete selection."};
    }
    mutation_requests_->complete(key, *request_id);
    return result;
}

namespace {
backend::ContactNote read_contact_note(const JsonObject& value) {
    backend::ContactNote note;
    note.text = extract_string(value, "text");
    if (const auto* spans = find_member(value, "spans"); spans && spans->is_array()) {
        for (const auto& span : *spans->as_array()) {
            if (const auto* entry = span.as_object()) {
                note.spans.push_back({static_cast<int>(extract_number(*entry, "offset")),
                                      static_cast<int>(extract_number(*entry, "length")), extract_string(*entry, "tags")});
            }
        }
    }
    if (const auto* blocks = find_member(value, "blocks"); blocks && blocks->is_array()) {
        for (const auto& block : *blocks->as_array()) {
            if (const auto* entry = block.as_object()) {
                note.blocks.push_back({static_cast<int>(extract_number(*entry, "position")),
                                       static_cast<int>(extract_number(*entry, "length")), extract_string(*entry, "tag"),
                                       static_cast<int>(extract_number(*entry, "quote_id"))});
            }
        }
    }
    return note;
}

bool valid_contact_note_payload(const JsonObject& note) {
    const auto valid_text = [](std::string_view value, std::size_t limit, std::set<int>* boundaries) {
        std::size_t offset = 0;
        std::size_t count = 0;
        int units = 0;
        if (boundaries) {
            boundaries->insert(0);
        }
        while (offset < value.size()) {
            std::uint32_t scalar = 0;
            if (!backend::detail::read_contact_scalar(value, offset, scalar) || scalar == 0 || ++count > limit) {
                return false;
            }
            units += scalar > 0xffff ? 2 : 1;
            if (boundaries) {
                boundaries->insert(units);
            }
        }
        return true;
    };
    const auto integer = [](const JsonObject& value, const char* name) -> std::optional<int> {
        const auto* field = find_member(value, name);
        const auto* number = field ? std::get_if<double>(&field->storage) : nullptr;
        if (!number || !std::isfinite(*number) || *number < 0 || *number > (std::numeric_limits<int>::max)() ||
            std::floor(*number) != *number) {
            return std::nullopt;
        }
        return static_cast<int>(*number);
    };
    const auto* text = find_member(note, "text");
    std::set<int> boundaries;
    if (!text || !text->is_string() || !valid_text(*text->as_string(), 128, &boundaries)) {
        return false;
    }
    const int total = *boundaries.rbegin();
    for (const auto field : {"spans", "blocks"}) {
        const auto* parts = find_member(note, field);
        if (!parts) {
            continue;
        }
        if (!parts->is_array() || parts->as_array()->size() > 128) {
            return false;
        }
        const bool block = std::string_view(field) == "blocks";
        for (const auto& part : *parts->as_array()) {
            const auto* span = part.as_object();
            const auto* tag = span ? find_member(*span, block ? "tag" : "tags") : nullptr;
            if (!tag || !tag->is_string() || tag->as_string()->empty() ||
                !valid_text(*tag->as_string(), 2048, nullptr)) {
                return false;
            }
            const auto position = integer(*span, block ? "position" : "offset");
            const auto length = integer(*span, "length");
            if (!position || !length || (!block && *length == 0) || *position > total || *length > total ||
                *position + *length > total || !boundaries.contains(*position) ||
                !boundaries.contains(*position + *length) || (block && !integer(*span, "quote_id"))) {
                return false;
            }
        }
    }
    return true;
}

ContactListResult parse_contact_list(const std::string& response) {
    ContactListResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    std::string type = extract_type(response);
    if (type != "contact_list_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    const auto* contacts = find_member(*payload_obj, "contacts");
    if (contacts && contacts->is_array()) {
        for (const auto& c_val : *contacts->as_array()) {
            if (!c_val.is_object()) continue;
            const auto* c_obj = c_val.as_object();
            ContactEntry e;
            e.user_id = extract_string(*c_obj, "user_id");
            e.display_name = extract_string(*c_obj, "display_name");
            e.online = extract_bool(*c_obj, "online");
            if (const auto* note = find_member(*c_obj, "note"); note && note->is_object()) {
                e.note = read_contact_note(*note->as_object());
            }
            result.contacts.push_back(std::move(e));
        }
    }
    return result;
}

ContactShareResult parse_contact_share(const std::string& response) {
    ContactShareResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    std::string type = extract_type(response);
    if (type != "contact_share_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.user_id = extract_string(*payload_obj, "user_id");
    result.display_name = extract_string(*payload_obj, "display_name");
    result.username = extract_string(*payload_obj, "username");
    result.share_text = extract_string(*payload_obj, "share_text");
    return result;
}

SharedMediaPageResult parse_shared_media_page(const std::string& response) {
    SharedMediaPageResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    std::string type = extract_type(response);
    if (type != "shared_media_page_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.conversation_id = extract_string(*payload_obj, "conversation_id");
    result.kind = extract_string(*payload_obj, "kind");
    result.next_offset = static_cast<int>(extract_number(*payload_obj, "next_offset"));
    result.has_more = extract_bool(*payload_obj, "has_more");
    const auto* entries = find_member(*payload_obj, "entries");
    if (entries && entries->is_array()) {
        for (const auto& value : *entries->as_array()) {
            if (!value.is_object()) continue;
            const auto* object = value.as_object();
            SharedMediaEntry entry;
            entry.conversation_id = extract_string(*object, "conversation_id");
            entry.message_id = extract_string(*object, "message_id");
            entry.sender_user_id = extract_string(*object, "sender_user_id");
            entry.text = extract_string(*object, "text");
            entry.created_at_ms = extract_number(*object, "created_at_ms");
            entry.attachment_id = extract_string(*object, "attachment_id");
            entry.filename = extract_string(*object, "filename");
            entry.mime_type = extract_string(*object, "mime_type");
            entry.size_bytes = extract_number(*object, "size_bytes");
            entry.link = extract_string(*object, "link");
            result.entries.push_back(std::move(entry));
        }
    }
    return result;
}

AccountSettingsResult parse_account_settings(const std::string& response) {
    AccountSettingsResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "account_settings_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.user_id = extract_string(*payload_obj, "user_id");
    result.notifications_enabled = extract_bool(*payload_obj, "notifications_enabled", true);
    result.message_preview_enabled = extract_bool(*payload_obj, "message_preview_enabled", true);
    result.who_can_add_to_groups = extract_string(*payload_obj, "who_can_add_to_groups");
    result.phone_number_visibility = extract_string(*payload_obj, "phone_number_visibility");
    result.two_step_verification_enabled = extract_bool(*payload_obj, "two_step_verification_enabled");
    result.passcode_lock_enabled = extract_bool(*payload_obj, "passcode_lock_enabled");
    result.proxy_mode = extract_string(*payload_obj, "proxy_mode");
    result.proxy_host = extract_string(*payload_obj, "proxy_host");
    result.proxy_port = static_cast<int>(extract_number(*payload_obj, "proxy_port"));
    result.proxy_secret = extract_string(*payload_obj, "proxy_secret");
    const auto* allowed = find_member(*payload_obj, "group_invite_always_allow_user_ids");
    const auto* denied = find_member(*payload_obj, "group_invite_never_allow_user_ids");
    if (allowed && allowed->is_array() && denied && denied->is_array()) {
        const auto ids = [](const JsonValue& value) {
            std::vector<std::string> users;
            for (const auto& item : *value.as_array()) {
                if (item.is_string()) users.push_back(*item.as_string());
            }
            return users;
        };
        result.group_invite_exceptions = backend::GroupInviteExceptions{ids(*allowed), ids(*denied)};
    }
    return result;
}

AccountFeaturesResult parse_account_features(const std::string& response) {
    AccountFeaturesResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "account_features_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.user_id = extract_string(*payload_obj, "user_id");
    result.premium = extract_bool(*payload_obj, "premium");
    result.scheduled_repeats_supported = extract_bool(*payload_obj, "scheduled_repeats_supported");
    result.text_send_clear_draft_supported = extract_bool(*payload_obj, "text_send_clear_draft_supported");
    result.media_send_clear_draft_supported = extract_bool(*payload_obj, "media_send_clear_draft_supported");
    result.media_send_once_supported = extract_bool(*payload_obj, "media_send_once_supported");
    result.photo_album_send_supported = extract_bool(*payload_obj, "photo_album_send_supported");
    result.photo_album_send_schedule_supported = extract_bool(*payload_obj, "photo_album_send_schedule_supported");
    result.media_album_send_supported = extract_bool(*payload_obj, "media_album_send_supported");
    result.media_album_send_schedule_supported = extract_bool(*payload_obj, "media_album_send_schedule_supported");
    result.photo_album_forward_supported = extract_bool(*payload_obj, "photo_album_forward_supported");
    result.media_album_forward_supported = extract_bool(*payload_obj, "media_album_forward_supported");
    result.media_album_forward_silent_supported = extract_bool(*payload_obj, "media_album_forward_silent_supported");
    result.media_album_forward_schedule_supported = extract_bool(*payload_obj, "media_album_forward_schedule_supported");
    result.message_forward_silent_supported = extract_bool(*payload_obj, "message_forward_silent_supported");
    result.photo_album_forward_silent_supported = extract_bool(*payload_obj, "photo_album_forward_silent_supported");
    result.message_forward_schedule_supported = extract_bool(*payload_obj, "message_forward_schedule_supported");
    result.photo_album_forward_schedule_supported = extract_bool(*payload_obj, "photo_album_forward_schedule_supported");
    result.stars_balance = static_cast<int>(extract_number(*payload_obj, "stars_balance"));
    result.wallet_balance = static_cast<int>(extract_number(*payload_obj, "wallet_balance"));
    result.gifts_available = static_cast<int>(extract_number(*payload_obj, "gifts_available"));
    result.stories_count = static_cast<int>(extract_number(*payload_obj, "stories_count"));
    result.emoji_status = extract_string(*payload_obj, "emoji_status");
    result.last_story_title = extract_string(*payload_obj, "last_story_title");
    result.last_gift_title = extract_string(*payload_obj, "last_gift_title");
    return result;
}

template <typename Accept>
bool visit_profile_text(const std::string& value, Accept accept) {
    for (std::size_t offset = 0; offset < value.size();) {
        const auto start = offset;
        const auto lead = static_cast<unsigned char>(value[offset++]);
        std::uint32_t point = lead;
        int continuation = 0;
        std::uint32_t minimum = 0;
        if (lead >= 0xc2 && lead <= 0xdf) {
            continuation = 1;
            point = lead & 0x1f;
            minimum = 0x80;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            continuation = 2;
            point = lead & 0xf;
            minimum = 0x800;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            continuation = 3;
            point = lead & 7;
            minimum = 0x10000;
        } else if (lead >= 0x80) {
            return false;
        }
        for (int index = 0; index < continuation; ++index) {
            if (offset == value.size()) {
                return false;
            }
            const auto byte = static_cast<unsigned char>(value[offset++]);
            if ((byte & 0xc0) != 0x80) {
                return false;
            }
            point = (point << 6) | (byte & 0x3f);
        }
        if (point < minimum || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)
            || !accept(point, start, offset)) {
            return false;
        }
    }
    return true;
}

bool profile_whitespace(std::uint32_t point) {
    // Python str.strip's Unicode whitespace, including its four ASCII separators.
    return point == 0x20 || (point >= 9 && point <= 13) || (point >= 0x1c && point <= 0x1f)
        || point == 0x85 || point == 0xa0 || point == 0x1680 || (point >= 0x2000 && point <= 0x200a)
        || point == 0x2028 || point == 0x2029 || point == 0x202f || point == 0x205f || point == 0x3000;
}

bool valid_profile_name_part(const std::string& value, bool allow_empty) {
    if (value.empty()) {
        return allow_empty;
    }
    std::size_t count = 0;
    return visit_profile_text(value, [&](std::uint32_t point, std::size_t start, std::size_t end) {
        return point >= 0x20 && !(point >= 0x7f && point <= 0x9f)
            && !((start == 0 || end == value.size()) && profile_whitespace(point)) && ++count <= 64;
    });
}

std::optional<std::string> normalized_profile_bio(const std::string& value) {
    std::string result;
    std::size_t first = std::string::npos;
    std::size_t last = 0;
    std::size_t characters = 0;
    std::size_t last_character = 0;
    std::size_t first_character = 0;
    bool carriage_return = false;
    if (!visit_profile_text(value, [&](std::uint32_t point, std::size_t start, std::size_t end) {
        if (!point) {
            return false;
        }
        if (point == '\n' && carriage_return) {
            carriage_return = false;
            return true;
        }
        carriage_return = point == '\r';
        ++characters;
        if (!profile_whitespace(point)) {
            if (first == std::string::npos) {
                first = result.size();
                first_character = characters;
            }
            last = result.size() + end - start;
            last_character = characters;
        }
        if (point == '\r' || point == '\n') {
            result += ' ';
        } else {
            result.append(value, start, end - start);
        }
        return true;
    })) {
        return std::nullopt;
    }
    if (first == std::string::npos) {
        return std::string();
    }
    if (last_character - first_character + 1 > 140) {
        return std::nullopt;
    }
    return result.substr(first, last - first);
}

ProfileResult parse_profile_response(const std::string& response) {
    ProfileResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "profile_response") {
        result.error_code = type == "error" ? extract_string(*payload_obj, "code") : "bad_response";
        result.error_message = type == "error" ? extract_string(*payload_obj, "message") : "";
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    result.ok = true;
    result.user_id = extract_string(*payload_obj, "user_id");
    result.username = extract_string(*payload_obj, "username");
    result.display_name = extract_string(*payload_obj, "display_name");
    result.email = extract_string(*payload_obj, "email");
    result.avatar_attachment_id = extract_string(*payload_obj, "avatar_attachment_id");
    result.bio = extract_string(*payload_obj, "bio");
    result.bio_limit = static_cast<int>(extract_number(*payload_obj, "bio_limit"));
    result.can_change_username = extract_bool(*payload_obj, "can_change_username");
    const auto* capability = find_member(*payload_obj, "supports_name_parts");
    const auto* first = find_member(*payload_obj, "first_name");
    const auto* last = find_member(*payload_obj, "last_name");
    const auto* supported = capability ? std::get_if<bool>(&capability->storage) : nullptr;
    const auto bad = [] {
        ProfileResult failed;
        failed.error_code = "bad_response";
        return failed;
    };
    if (!capability && !first && !last) {
        return result;
    }
    if (!supported || !*supported || !first || !last) {
        return bad();
    }
    result.name_parts_supported = true;
    if (std::holds_alternative<std::nullptr_t>(first->storage)
        && std::holds_alternative<std::nullptr_t>(last->storage)) {
        return result;
    }
    if (!first->is_string() || !last->is_string()
        || !valid_profile_name_part(*first->as_string(), false)
        || !valid_profile_name_part(*last->as_string(), true)) {
        return bad();
    }
    const auto full_name = *first->as_string()
        + (last->as_string()->empty() ? "" : " " + *last->as_string());
    if (result.display_name != full_name) {
        return bad();
    }
    result.name_parts = backend::ProfileNameParts{*first->as_string(), *last->as_string()};
    return result;
}

UserSearchResult parse_user_search_response(const std::string& response) {
    UserSearchResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "user_search_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    const auto* results = find_member(*payload_obj, "results");
    if (results && results->is_array()) {
        for (const auto& u_val : *results->as_array()) {
            if (!u_val.is_object()) continue;
            const auto* u_obj = u_val.as_object();
            UserSearchEntry e;
            e.user_id = extract_string(*u_obj, "user_id");
            e.username = extract_string(*u_obj, "username");
            e.display_name = extract_string(*u_obj, "display_name");
            e.online = extract_bool(*u_obj, "online");
            e.is_contact = extract_bool(*u_obj, "is_contact");
            result.results.push_back(std::move(e));
        }
    }
    return result;
}

MessageSearchResult parse_message_search_response(const std::string& response) {
    MessageSearchResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "message_search_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.next_offset = static_cast<int>(extract_number(*payload_obj, "next_offset"));
    result.has_more = extract_bool(*payload_obj, "has_more");
    const auto* results = find_member(*payload_obj, "results");
    if (results && results->is_array()) {
        for (const auto& value : *results->as_array()) {
            if (!value.is_object()) continue;
            const auto* object = value.as_object();
            MessageSearchEntry entry;
            entry.conversation_id = extract_string(*object, "conversation_id");
            entry.conversation_title = extract_string(*object, "conversation_title");
            entry.message_id = extract_string(*object, "message_id");
            entry.sender_user_id = extract_string(*object, "sender_user_id");
            entry.text = extract_string(*object, "text");
            entry.created_at_ms = extract_number(*object, "created_at_ms");
            entry.attachment_id = extract_string(*object, "attachment_id");
            entry.filename = extract_string(*object, "filename");
            entry.snippet = extract_string(*object, "snippet");
            result.results.push_back(std::move(entry));
        }
    }
    return result;
}

DeviceListResult parse_device_list_response(const std::string& response) {
    DeviceListResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "device_list_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    const auto* devices = find_member(*payload_obj, "devices");
    if (devices && devices->is_array()) {
        for (const auto& d_val : *devices->as_array()) {
            if (!d_val.is_object()) continue;
            const auto* d_obj = d_val.as_object();
            DeviceEntry d;
            d.device_id = extract_string(*d_obj, "device_id");
            d.label = extract_string(*d_obj, "label");
            d.platform = extract_string(*d_obj, "platform");
            d.trusted = extract_bool(*d_obj, "trusted");
            d.active = extract_bool(*d_obj, "active");
            result.devices.push_back(std::move(d));
        }
    }
    return result;
}
}

ContactListResult ControlPlaneClient::list_contacts() {
    auto response = send_and_wait("contact_list_request", "{}");
    if (!response) {
        ContactListResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_contact_list(*response);
}

ContactListResult ControlPlaneClient::add_contact(const std::string& target_user_id) {
    return add_contact_with_alias(target_user_id, {});
}

ContactListResult ControlPlaneClient::add_contact_with_alias(const std::string& target_user_id, const std::string& display_name) {
    auto payload = "{\"target_user_id\":" + quote(target_user_id);
    if (!display_name.empty()) payload += ",\"display_name\":" + quote(display_name);
    auto response = send_and_wait("contact_add", payload + "}");
    if (!response) {
        ContactListResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_contact_list(*response);
}

ContactListResult ControlPlaneClient::remove_contact(const std::string& target_user_id) {
    std::string payload = "{\"target_user_id\":" + quote(target_user_id) + "}";
    auto response = send_and_wait("contact_remove", payload);
    if (!response) {
        ContactListResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_contact_list(*response);
}

ContactListResult ControlPlaneClient::save_contact_with_note(const std::string& target_user_id,
    const std::string& display_name, const backend::ContactNote& note, bool editing) {
    std::ostringstream payload;
    payload << "{\"target_user_id\":" << quote(target_user_id) << ",\"display_name\":" << quote(display_name)
            << ",\"note\":{\"text\":" << quote(note.text) << ",\"spans\":[";
    for (std::size_t i = 0; i != note.spans.size(); ++i) {
        const auto& span = note.spans[i];
        if (i) payload << ',';
        payload << "{\"offset\":" << span.offset << ",\"length\":" << span.length << ",\"tags\":" << quote(span.tags) << '}';
    }
    payload << "],\"blocks\":[";
    for (std::size_t i = 0; i != note.blocks.size(); ++i) {
        const auto& block = note.blocks[i];
        if (i) payload << ',';
        payload << "{\"position\":" << block.position << ",\"length\":" << block.length << ",\"tag\":" << quote(block.tag)
                << ",\"quote_id\":" << block.quote_id << '}';
    }
    payload << "]}}";
    const auto response = send_and_wait(editing ? "contact_edit" : "contact_add", payload.str());
    return response ? parse_contact_list(*response) : ContactListResult{false, {}, "transport_error", {}};
}

ContactListResult ControlPlaneClient::remove_contacts(const std::vector<std::string>& target_user_ids) {
    const auto selected = backend::normalized_contact_selection(target_user_ids);
    if (!selected) {
        return {false,
                {},
                std::string(telegram_like::shared::protocol::to_wire(
                    telegram_like::shared::protocol::ErrorCode::kInvalidContactSelection)),
                "The selected contacts are invalid."};
    }
    const auto owner = user_id_;
    if (owner.empty()) {
        return {false, {}, "invalid_session", {}};
    }
    std::ostringstream payload;
    payload << "{\"target_user_ids\":[";
    for (std::size_t index = 0; index < selected->size(); ++index) {
        if (index) {
            payload << ',';
        }
        payload << quote((*selected)[index]);
    }
    payload << "]}";
    using WireType = telegram_like::shared::protocol::MessageType;
    const auto response = send_and_wait(
        std::string(telegram_like::shared::protocol::to_string(WireType::kContactRemoveMany)), payload.str());
    if (!response) {
        return {false, {}, "transport_error", "Could not confirm removal. Reconnect and try again."};
    }
    const auto body = parse_payload(*response);
    if (!body) {
        return {false, {}, "bad_response", "The server did not confirm the selected contacts."};
    }
    const auto type = extract_type(*response);
    if (type == "error") {
        auto result = parse_contact_list(*response);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto bad_response = [] {
        return ContactListResult{
            false, {}, "bad_response", "The server did not confirm the complete contact selection."};
    };
    JsonValue root;
    JsonParser parser(*response);
    if (type != "contact_list_response" || !parser.parse(root) || !root.is_object() ||
        string_or_empty(*root.as_object(), "actor_user_id") != owner || user_id_ != owner) {
        return bad_response();
    }
    const auto* contacts = find_member(*body, "contacts");
    if (!contacts || !contacts->is_array()) {
        return bad_response();
    }
    const std::set<std::string> removed(selected->begin(), selected->end());
    std::set<std::string> returned;
    for (const auto& value : *contacts->as_array()) {
        const auto* entry = value.as_object();
        if (!entry) {
            return bad_response();
        }
        const auto* id = find_member(*entry, "user_id");
        const auto* name = find_member(*entry, "display_name");
        const auto* online = find_member(*entry, "online");
        if (!id || !id->is_string() || !backend::valid_contact_user_id(*id->as_string()) || !name ||
            !name->is_string() || !online || !std::holds_alternative<bool>(online->storage) ||
            removed.contains(*id->as_string()) || !returned.insert(*id->as_string()).second) {
            return bad_response();
        }
        const auto* note = find_member(*entry, "note");
        if (note && !std::holds_alternative<std::nullptr_t>(note->storage) &&
            (!note->is_object() || !valid_contact_note_payload(*note->as_object()))) {
            return bad_response();
        }
    }
    return parse_contact_list(*response);
}

ContactListResult ControlPlaneClient::edit_contact(const std::string& target_user_id,
                                                   const std::string& display_name) {
    std::string payload = "{\"target_user_id\":" + quote(target_user_id)
                        + ",\"display_name\":" + quote(display_name) + "}";
    auto response = send_and_wait("contact_edit", payload);
    if (!response) {
        ContactListResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_contact_list(*response);
}

ContactShareResult ControlPlaneClient::share_contact(const std::string& target_user_id) {
    std::string payload = "{\"target_user_id\":" + quote(target_user_id) + "}";
    auto response = send_and_wait("contact_share_request", payload);
    if (!response) {
        ContactShareResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_contact_share(*response);
}

AccountSettingsResult ControlPlaneClient::account_settings_get() {
    auto response = send_and_wait("account_settings_get_request", "{}");
    if (!response) {
        AccountSettingsResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_account_settings(*response);
}

AccountSettingsResult ControlPlaneClient::set_group_invite_privacy(const std::string& audience,
    const std::optional<backend::GroupInviteExceptions>& exceptions) {
    auto payload = "{\"audience\":" + quote(audience);
    if (exceptions) {
        payload += ",\"always_allow_user_ids\":" + quote_string_array(exceptions->always_allow_user_ids)
            + ",\"never_allow_user_ids\":" + quote_string_array(exceptions->never_allow_user_ids);
    }
    const auto response = send_and_wait("group_invite_privacy_update_request", payload + "}");
    if (!response) {
        AccountSettingsResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_account_settings(*response);
}

AccountSettingsResult ControlPlaneClient::account_settings_update(
        bool notifications_enabled,
        bool message_preview_enabled,
        const std::string& who_can_add_to_groups,
        const std::string& phone_number_visibility,
        bool two_step_verification_enabled,
        bool passcode_lock_enabled,
        const std::string& proxy_mode,
        const std::string& proxy_host,
        int proxy_port,
        const std::string& proxy_secret) {
    std::string payload = "{\"notifications_enabled\":" + std::string(notifications_enabled ? "true" : "false")
                        + ",\"message_preview_enabled\":" + std::string(message_preview_enabled ? "true" : "false")
                        + ",\"who_can_add_to_groups\":" + quote(who_can_add_to_groups)
                        + ",\"phone_number_visibility\":" + quote(phone_number_visibility)
                        + ",\"two_step_verification_enabled\":" + std::string(two_step_verification_enabled ? "true" : "false")
                        + ",\"passcode_lock_enabled\":" + std::string(passcode_lock_enabled ? "true" : "false")
                        + ",\"proxy_mode\":" + quote(proxy_mode)
                        + ",\"proxy_host\":" + quote(proxy_host)
                        + ",\"proxy_port\":" + std::to_string(proxy_port)
                        + ",\"proxy_secret\":" + quote(proxy_secret) + "}";
    auto response = send_and_wait("account_settings_update_request", payload);
    if (!response) {
        AccountSettingsResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_account_settings(*response);
}

backend::StarsHistoryResult ControlPlaneClient::stars_history_get(const backend::StarsHistoryRequest& request) {
    const auto filter = stars_filter_name(request.filter);
    if (filter.empty() || request.cursor.size() > 1024 || request.limit < 1 || request.limit > 100) {
        backend::StarsHistoryResult result;
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto user = user_id();
    const auto session = session_id();
    const auto payload = "{\"filter\":" + quote(filter) + ",\"cursor\":" + quote(request.cursor)
        + ",\"limit\":" + std::to_string(request.limit) + "}";
    const auto response = send_and_wait("stars_history_request", payload);
    if (!response) {
        backend::StarsHistoryResult result;
        result.error_code = "transport_error";
        return result;
    }
    auto result = parse_stars_history(*response, user, session, request);
    if (result.ok && (user_id() != user || session_id() != session)) {
        result = {};
        result.error_code = "bad_response";
    }
    return result;
}

backend::StarsReceiptResult ControlPlaneClient::stars_receipt_get(const std::string& id) {
    if (id.empty() || id.size() > 2048) {
        backend::StarsReceiptResult result;
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto user = user_id();
    const auto session = session_id();
    const auto response = send_and_wait("stars_receipt_request", "{\"id\":" + quote(id) + "}");
    if (!response) {
        backend::StarsReceiptResult result;
        result.error_code = "transport_error";
        return result;
    }
    auto result = parse_stars_receipt(*response, user, session, id);
    if (result.ok && (user_id() != user || session_id() != session)) {
        result = {};
        result.error_code = "bad_response";
    }
    return result;
}

AccountFeaturesResult ControlPlaneClient::account_features_get() {
    auto response = send_and_wait("account_features_get_request", "{}");
    if (!response) {
        AccountFeaturesResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_account_features(*response);
}

AccountFeaturesResult ControlPlaneClient::account_features_update(
        const std::string& emoji_status,
        const std::string& story_title,
        const std::string& story_text,
        const std::string& gift_title,
        const std::string& gift_recipient_user_id) {
    std::string payload = "{\"emoji_status\":" + quote(emoji_status)
                        + ",\"story_title\":" + quote(story_title)
                        + ",\"story_text\":" + quote(story_text)
                        + ",\"gift_title\":" + quote(gift_title)
                        + ",\"gift_recipient_user_id\":" + quote(gift_recipient_user_id) + "}";
    auto response = send_and_wait("account_features_update_request", payload);
    if (!response) {
        AccountFeaturesResult r;
        r.error_code = "transport_error";
        return r;
    }
    return parse_account_features(*response);
}

ProfileResult ControlPlaneClient::profile_get() {
    const auto expected_user = user_id();
    const auto expected_session = session_id();
    auto response = send_and_wait("profile_get_request", "{}");
    if (!response) {
        ProfileResult result;
        result.error_code = "transport_error";
        return result;
    }
    auto result = parse_profile_response(*response);
    if (result.ok && result.name_parts_supported) {
        JsonValue root;
        if (!JsonParser(*response).parse(root) || !root.is_object()
            || expected_user.empty() || expected_session.empty()
            || user_id() != expected_user || session_id() != expected_session
            || string_or_empty(*root.as_object(), "actor_user_id") != expected_user
            || string_or_empty(*root.as_object(), "session_id") != expected_session
            || result.user_id != expected_user) {
            result = {};
            result.error_code = "bad_response";
        }
    }
    return result;
}

backend::UserAvatarResult ControlPlaneClient::user_avatar(const std::string& target_user_id) {
    backend::UserAvatarResult result;
    // The service bounds Unicode characters; continuation bytes do not add characters.
    const auto characters = std::count_if(target_user_id.begin(), target_user_id.end(), [](unsigned char byte) {
        return (byte & 0xc0) != 0x80;
    });
    if (target_user_id.empty() || target_user_id.size() > 512 || characters > 128) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto expected_user = user_id();
    const auto expected_session = session_id();
    const auto response = send_and_wait("user_avatar_get_request", "{\"user_id\":" + quote(target_user_id) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || expected_user.empty() || expected_session.empty()
            || user_id() != expected_user || session_id() != expected_session
            || string_or_empty(*root.as_object(), "session_id") != expected_session
            || string_or_empty(*root.as_object(), "actor_user_id") != expected_user) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* value = find_member(envelope, "payload");
    const auto* fields = value ? value->as_object() : nullptr;
    if (fields && string_or_empty(envelope, "type") == "error") {
        fill_ack_error(result, *fields);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto* user = fields ? find_member(*fields, "user_id") : nullptr;
    const auto* photo = fields ? find_member(*fields, "avatar_attachment_id") : nullptr;
    if (string_or_empty(envelope, "type") != "user_avatar_response"
            || !user || !user->is_string() || *user->as_string() != target_user_id
            || !photo || !photo->is_string()) {
        result.error_code = "bad_response";
        return result;
    }
    result.user_id = *user->as_string();
    result.avatar_attachment_id = *photo->as_string();
    result.ok = true;
    return result;
}

ProfileResult ControlPlaneClient::profile_update(const std::string& display_name) {
    auto response = send_and_wait("profile_update_request", "{\"display_name\":" + quote(display_name) + "}");
    if (!response) {
        ProfileResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_profile_response(*response);
}

ProfileResult ControlPlaneClient::profile_update_name_parts(const backend::ProfileNameParts& parts) {
    ProfileResult result;
    if (!valid_profile_name_part(parts.first_name, false) || !valid_profile_name_part(parts.last_name, true)) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto expected_user = user_id();
    const auto expected_session = session_id();
    const auto response = send_and_wait("profile_name_parts_update_request",
        "{\"first_name\":" + quote(parts.first_name) + ",\"last_name\":" + quote(parts.last_name) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
        || expected_user.empty() || expected_session.empty()
        || user_id() != expected_user || session_id() != expected_session
        || string_or_empty(*root.as_object(), "actor_user_id") != expected_user
        || string_or_empty(*root.as_object(), "session_id") != expected_session) {
        result.error_code = "bad_response";
        return result;
    }
    result = parse_profile_response(*response);
    if (result.ok && (!result.name_parts_supported || !result.name_parts
        || result.user_id != expected_user || result.name_parts->first_name != parts.first_name
        || result.name_parts->last_name != parts.last_name)) {
        result = {};
        result.error_code = "bad_response";
    }
    return result;
}

ProfileResult ControlPlaneClient::profile_bio_update(const std::string& bio) {
    const auto response = send_and_wait("profile_bio_update_request", "{\"bio\":" + quote(bio) + "}");
    if (!response) {
        ProfileResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_profile_response(*response);
}

backend::ProfileUsernameCheckResult ControlPlaneClient::profile_username_check(const std::string& username) {
    backend::ProfileUsernameCheckResult result;
    const auto response = send_and_wait("profile_username_check_request", "{\"username\":" + quote(username) + "}");
    static_cast<AckResult&>(result) = parse_ack_response(response, "profile_username_check_response");
    if (!result.ok) return result;
    if (const auto payload = parse_payload(*response)) result.username = extract_string(*payload, "username");
    if (!username.empty() && result.username.empty()) {
        result.ok = false;
        result.error_code = "bad_response";
    }
    return result;
}

ProfileResult ControlPlaneClient::profile_username_update(const std::string& username) {
    const auto response = send_and_wait("profile_username_update_request", "{\"username\":" + quote(username) + "}");
    if (!response) {
        ProfileResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_profile_response(*response);
}

UserSearchResult ControlPlaneClient::search_users(const std::string& query, int limit) {
    std::string payload = "{\"query\":" + quote(query)
                        + ",\"limit\":" + std::to_string(limit) + "}";
    auto response = send_and_wait("user_search_request", payload);
    if (!response) {
        UserSearchResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_user_search_response(*response);
}

MessageSearchResult ControlPlaneClient::search_messages(const std::string& query, const std::string& conversation_id,
                                                        int limit, int offset) {
    return search_messages_impl(query, conversation_id, limit, offset, false);
}

MessageSearchResult ControlPlaneClient::search_archived_messages(const std::string& query, int limit, int offset) {
    return search_messages_impl(query, {}, limit, offset, true);
}

MessageSearchResult ControlPlaneClient::search_messages_impl(const std::string& query,
                                                             const std::string& conversation_id, int limit, int offset,
                                                             bool archived_only) {
    std::string payload = "{\"query\":" + quote(query) + ",\"conversation_id\":" + quote(conversation_id) +
                          ",\"limit\":" + std::to_string(limit) + ",\"offset\":" + std::to_string(offset);
    if (archived_only) {
        payload += ",\"archived_only\":true";
    }
    payload += "}";
    auto response = send_and_wait("message_search_request", payload);
    if (!response) {
        MessageSearchResult result;
        result.error_code = "transport_error";
        return result;
    }
    auto result = parse_message_search_response(*response);
    if (archived_only && result.ok) {
        const auto payload_object = parse_payload(*response);
        if (!payload_object || !extract_bool(*payload_object, "archived_only")) {
            result = {};
            result.error_code = "archive_search_unavailable";
            result.error_message = "Archived message search is unavailable on this server.";
        }
    }
    return result;
}

namespace {
ConversationActionResult parse_conversation_action_response(const std::string& response) {
    ConversationActionResult result;
    auto payload_obj = parse_payload(response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(response);
    if (type != "conversation_updated") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    auto conversation = parse_conversation_descriptor(*payload_obj);
    if (!conversation) {
        result.error_code = "bad_response";
        return result;
    }
    result.conversation = std::move(*conversation);
    result.ok = true;
    return result;
}
}

ConversationActionResult ControlPlaneClient::create_conversation(
    const std::vector<std::string>& participant_user_ids,
    const std::string& title) {
    return create_group(participant_user_ids, title, std::nullopt);
}

ConversationActionResult ControlPlaneClient::create_group(const std::vector<std::string>& participants,
    const std::string& title, std::optional<int> auto_delete_seconds) {
    return create_group_request(participants,title,auto_delete_seconds,{});
}

ConversationActionResult ControlPlaneClient::create_group_with_avatar(const std::vector<std::string>& participants,
    const std::string& title, std::optional<int> auto_delete_seconds, const std::string& photo_png) {
    if (photo_png.empty()) return {false, {}, "invalid_attachment_payload", {}};
    return create_group_request(participants,title,auto_delete_seconds,photo_png);
}

ConversationActionResult ControlPlaneClient::create_group_request(const std::vector<std::string>& participants,
    const std::string& title, std::optional<int> auto_delete_seconds, const std::string& photo_png) {
    auto payload = "{\"participant_user_ids\":" + quote_string_array(participants) + ",\"title\":" + quote(title);
    if (auto_delete_seconds) payload += ",\"auto_delete_seconds\":" + std::to_string(*auto_delete_seconds);
    if (!photo_png.empty()) payload += ",\"avatar_content_b64\":" + quote(base64_encode(photo_png));
    auto response = send_and_wait(photo_png.empty() ? "conversation_create" : "conversation_create_with_avatar", payload + "}");
    if (!response) {
        ConversationActionResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::open_support_conversation() {
    const auto response = send_and_wait("support_chat_request", "{}");
    if (!response) {
        return {false, {}, "transport_error", {}};
    }
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::open_direct_conversation(const std::string& target_user_id) {
    const auto response = send_and_wait("conversation_open_direct_request", "{\"target_user_id\":" + quote(target_user_id) + "}");
    if (!response) return {false, {}, "transport_error", {}};
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::create_channel(
    const std::string& title, const std::string& description, const std::string& username) {
    return create_channel_request(title,description,username,{});
}

ConversationActionResult ControlPlaneClient::create_channel_with_avatar(const std::string& title,
    const std::string& description, const std::string& username, const std::string& photo_png) {
    if (photo_png.empty()) return {false, {}, "invalid_attachment_payload", {}};
    return create_channel_request(title,description,username,photo_png);
}

ConversationActionResult ControlPlaneClient::create_channel_request(const std::string& title,
    const std::string& description, const std::string& username, const std::string& photo_png) {
    auto payload="{\"peer_kind\":\"channel\",\"title\":" + quote(title)
        + ",\"channel_description\":" + quote(description) + ",\"channel_username\":" + quote(username);
    if (!photo_png.empty()) payload += ",\"avatar_content_b64\":" + quote(base64_encode(photo_png));
    const auto response = send_and_wait(photo_png.empty() ? "conversation_create" : "conversation_create_with_avatar",payload + "}");
    if (!response) return {false, {}, "transport_error", {}};
    return parse_conversation_action_response(*response);
}

backend::GroupPolicyResult ControlPlaneClient::group_policy(const std::string& conversation_id,
    const std::optional<backend::GroupPolicy>& update) {
    std::string payload="{\"conversation_id\":" + quote(conversation_id);
    if (update) {
        payload += ",\"allowed\":" + std::to_string(update->allowed)
            + ",\"slowmode_seconds\":" + std::to_string(update->slowmode_seconds)
            + ",\"revision\":" + std::to_string(update->revision);
    }
    const auto response=send_and_wait("group_policy_request",payload + "}");
    if (!response) return {false, {}, "transport_error", {}};
    const auto object=parse_payload(*response);
    if (!object) return {false, {}, "bad_response", {}};
    if (extract_type(*response)!="group_policy_response") {
        return {false, {}, extract_string(*object,"code"), extract_string(*object,"message")};
    }
    return {true, {
        static_cast<int>(extract_number(*object,"allowed")),
        static_cast<int>(extract_number(*object,"supported")),
        static_cast<int>(extract_number(*object,"slowmode_seconds")),
        static_cast<int>(extract_number(*object,"revision")),
    }, {}, {}};
}

backend::ChannelLookupResult ControlPlaneClient::lookup_channel(const std::string& username) {
    backend::ChannelLookupResult result;
    const auto response = send_and_wait("channel_lookup_request", "{\"username\":" + quote(username) + "}");
    if (!response) return result;
    const auto payload = parse_payload(*response);
    if (!payload) return result;
    if (extract_type(*response) != "channel_lookup_response") {
        result.error_message = extract_string(*payload, "message");
        return result;
    }
    result.conversation_id = extract_string(*payload, "conversation_id");
    result.ok = !result.conversation_id.empty();
    result.title = extract_string(*payload, "title");
    result.username = extract_string(*payload, "username");
    result.description = extract_string(*payload, "description");
    result.joined = extract_bool(*payload, "joined");
    return result;
}

ConversationActionResult ControlPlaneClient::update_channel_profile(const std::string& conversation_id,
    const std::string& title, const std::string& description, const std::string& username) {
    const auto response = send_and_wait("channel_profile_update_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"title\":" + quote(title) + ",\"description\":" + quote(description) + ",\"username\":" + quote(username) + "}");
    if (!response) return {false, {}, "transport_error", {}};
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::update_group_profile(const std::string& conversation_id, const std::string& title,
    const std::string& description, int version) {
    const auto payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"title\":" + quote(title)
        + ",\"description\":" + quote(description) + ",\"version\":" + std::to_string(version) + '}';
    const auto response = send_and_wait("group_profile_update_request", payload);
    return response ? parse_conversation_action_response(*response) : ConversationActionResult{false, {}, "transport_error", {}};
}

ConversationActionResult ControlPlaneClient::join_channel(const std::string& username) {
    const auto response = send_and_wait("channel_join_request", "{\"username\":" + quote(username) + "}");
    if (!response) return {false, {}, "transport_error", {}};
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::transfer_channel_ownership(const std::string& conversation_id,
    const std::string& target_user_id) {
    const auto response = send_and_wait("channel_transfer_owner_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"target_user_id\":" + quote(target_user_id) + "}");
    if (!response) return {false, {}, "transport_error", {}};
    return parse_conversation_action_response(*response);
}

namespace {
bool valid_response_context(const std::string& response,
    const std::string& actor, const std::string& session) {
    JsonValue root;
    return JsonParser(response).parse(root) && root.is_object()
        && string_or_empty(*root.as_object(), "actor_user_id") == actor
        && string_or_empty(*root.as_object(), "session_id") == session;
}

std::optional<JsonObject> invitation_payload(AckResult& result, const std::optional<std::string>& response,
                                             std::string_view expected_type) {
    result = parse_ack_response(response, expected_type);
    return result.ok ? parse_payload(*response) : std::nullopt;
}

backend::ConversationInvite parse_invitation(const JsonObject& payload) {
    return {extract_string(payload, "invite_id"), extract_bool(payload, "approval_required"),
            extract_number(payload, "expires_at_ms")};
}
}

backend::ConversationInviteSourceResult ControlPlaneClient::conversation_invite_source(
    const std::string& conversation_id, const std::string& invite_id, const std::string& token) {
    backend::ConversationInviteSourceResult result;
    const bool valid_id = invite_id.size() == 64
        && std::all_of(invite_id.begin(), invite_id.end(), [](unsigned char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
    if (conversation_id.empty() || conversation_id.size() > 1024
            || conversation_id.find('\0') != std::string::npos || !valid_id
            || !backend::valid_invitation_token(token)) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id_, session = session_id_;
    const auto response = send_and_wait("invite_link_source_request",
        "{\"conversation_id\":" + quote(conversation_id) + ",\"invite_id\":" + quote(invite_id)
        + ",\"token\":" + quote(token) + "}");
    const auto invalid = [&]() {
        result = {};
        result.error_code = "bad_response";
        result.error_message = "The invitation source response is invalid.";
    };
    if (response && extract_type(*response) != "invite_link_source_response" && extract_type(*response) != "error") {
        invalid();
        return result;
    }
    const auto payload = invitation_payload(result, response, "invite_link_source_response");
    if (!result.ok) {
        return result;
    }
    if (!payload || actor.empty() || session.empty() || actor != user_id_ || session != session_id_
            || !valid_response_context(*response, actor, session)) {
        invalid();
        return result;
    }
    const auto* approval_value = find_member(*payload, "approval_required");
    const auto* approval = approval_value ? std::get_if<bool>(&approval_value->storage) : nullptr;
    const auto* permanent_value = find_member(*payload, "permanent");
    const auto* permanent = permanent_value ? std::get_if<bool>(&permanent_value->storage) : nullptr;
    const auto* expiry_value = find_member(*payload, "expires_at_ms");
    const auto* expiry = expiry_value ? std::get_if<double>(&expiry_value->storage) : nullptr;
    const auto url = extract_string(*payload, "url");
    if (extract_string(*payload, "conversation_id") != conversation_id
            || extract_string(*payload, "invite_id") != invite_id || extract_string(*payload, "token") != token
            || backend::invitation_token_from_link(url) != token || !approval || !permanent || !expiry
            || !std::isfinite(*expiry) || *expiry < 0 || *expiry >= 9223372036854775808.0
            || std::floor(*expiry) != *expiry || (*permanent && (*approval || *expiry != 0))) {
        invalid();
        return result;
    }
    result.invite = {invite_id, *approval, static_cast<long long>(*expiry)};
    result.conversation_id = conversation_id;
    result.token = token;
    result.url = url;
    result.permanent = *permanent;
    return result;
}

backend::CreateConversationInviteResult ControlPlaneClient::ensure_primary_conversation_invite(
    const std::string& conversation_id) {
    backend::CreateConversationInviteResult result;
    if (conversation_id.empty() || conversation_id.size() > 1024
            || conversation_id.find('\0') != std::string::npos) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id_, session = session_id_;
    const auto response = send_and_wait("invite_link_primary_request",
        "{\"conversation_id\":" + quote(conversation_id) + "}");
    if (response && extract_type(*response) != "invite_link_primary_response" && extract_type(*response) != "error") {
        result.error_code = "bad_response";
        result.error_message = "The primary invitation response is invalid.";
        return result;
    }
    if (const auto payload = invitation_payload(result, response, "invite_link_primary_response")) {
        const auto identifier = extract_string(*payload, "invite_id");
        const auto token = extract_string(*payload, "token");
        const auto* primary_value = find_member(*payload, "permanent");
        const auto* primary = primary_value ? std::get_if<bool>(&primary_value->storage) : nullptr;
        const auto* approval_value = find_member(*payload, "approval_required");
        const auto* approval = approval_value ? std::get_if<bool>(&approval_value->storage) : nullptr;
        const auto* expiry_value = find_member(*payload, "expires_at_ms");
        const auto* expiry = expiry_value ? std::get_if<double>(&expiry_value->storage) : nullptr;
        const bool valid_id = identifier.size() == 64
            && std::all_of(identifier.begin(), identifier.end(), [](unsigned char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
        const bool valid_token = token.size() == 36 && token.starts_with("iv1_")
            && std::all_of(token.begin() + 4, token.end(), [](unsigned char c) {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                    || (c >= '0' && c <= '9') || c == '_' || c == '-';
            });
        if (actor.empty() || session.empty() || actor != user_id_ || session != session_id_
                || extract_string(*payload, "creator_user_id") != actor
                || extract_string(*payload, "conversation_id") != conversation_id
                || !primary || !*primary || !approval || *approval || !expiry || *expiry != 0
                || !valid_id || !valid_token) {
            result.ok = false;
            result.error_code = "bad_response";
            result.error_message = "The primary invitation response is invalid.";
            return result;
        }
        result.invite = {identifier, false, 0};
        result.token = token;
    }
    if (!result.ok && result.error_code.empty()) {
        result.error_code = "bad_response";
        result.error_message = "The primary invitation response is invalid.";
    }
    return result;
}

backend::CreateConversationInviteResult ControlPlaneClient::create_conversation_invite(
    const std::string& conversation_id, bool approval_required, long long expires_at_ms) {
    backend::CreateConversationInviteResult result;
    const auto response = send_and_wait("invite_link_create_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"approval_required\":" + (approval_required ? "true" : "false")
        + ",\"expires_at_ms\":" + std::to_string(expires_at_ms) + "}");
    if (const auto payload = invitation_payload(result, response, "invite_link_create_response")) {
        result.invite = parse_invitation(*payload);
        result.token = extract_string(*payload, "token");
        if (result.invite.invite_id.empty() || result.token.empty()) {
            result.ok = false;
            result.error_code = "bad_response";
        }
    }
    return result;
}

backend::ConversationInvitesResult ControlPlaneClient::conversation_invites(const std::string& conversation_id) {
    backend::ConversationInvitesResult result;
    const auto response = send_and_wait("invite_link_list_request", "{\"conversation_id\":" + quote(conversation_id) + "}");
    if (const auto payload = invitation_payload(result, response, "invite_link_list_response")) {
        const auto* links = find_member(*payload, "links");
        if (!links || !links->is_array()) {
            result.ok = false;
            result.error_code = "bad_response";
            return result;
        }
        for (const auto& entry : *links->as_array()) {
            if (!entry.is_object()) continue;
            auto link = parse_invitation(*entry.as_object());
            if (!link.invite_id.empty()) result.links.push_back(std::move(link));
        }
    }
    return result;
}

AckResult ControlPlaneClient::revoke_conversation_invite(const std::string& conversation_id, const std::string& invite_id) {
    return parse_ack_response(send_and_wait("invite_link_revoke_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"invite_id\":" + quote(invite_id) + "}"), "invite_link_revoke_response");
}

backend::RedeemConversationInviteResult ControlPlaneClient::redeem_conversation_invite(const std::string& token) {
    backend::RedeemConversationInviteResult result;
    const auto response = send_and_wait("invite_link_redeem_request", "{\"token\":" + quote(token) + "}");
    if (const auto payload = invitation_payload(result, response, "invite_link_redeem_response")) {
        const auto status = extract_string(*payload, "status");
        result.pending = status == "pending";
        if (!result.pending && status == "joined") {
            const auto* descriptor = find_member(*payload, "conversation");
            if (descriptor && descriptor->is_object()) {
                if (auto conversation = parse_conversation_descriptor(*descriptor->as_object())) {
                    result.conversation = std::move(*conversation);
                }
            }
        }
        if (!result.pending && result.conversation.conversation_id.empty()) {
            result.ok = false;
            result.error_code = "bad_response";
        }
    }
    return result;
}

backend::ConversationJoinRequestsResult ControlPlaneClient::conversation_join_requests(const std::string& conversation_id) {
    backend::ConversationJoinRequestsResult result;
    const auto actor = user_id();
    const auto session = session_id();
    const auto response = send_and_wait("join_request_list_request", "{\"conversation_id\":" + quote(conversation_id) + "}");
    const auto payload = invitation_payload(result, response, "join_request_list_response");
    if (!payload) {
        return result;
    }
    const auto malformed = [&result] {
        result = {};
        result.error_code = "bad_response";
        return result;
    };
    const auto* requests = find_member(*payload, "requests");
    if (actor.empty() || session.empty() || !valid_response_context(*response, actor, session)
        || extract_string(*payload, "conversation_id") != conversation_id
        || !requests || !requests->is_array()) {
        return malformed();
    }
    std::vector<backend::ConversationJoinRequest> parsed;
    std::set<std::string> identifiers;
    for (const auto& entry : *requests->as_array()) {
        const auto* row = entry.as_object();
        if (!row) {
            return malformed();
        }
        const auto* user_value = find_member(*row, "user_id");
        const auto* invite_value = find_member(*row, "invite_id");
        const auto* name_value = find_member(*row, "display_name");
        const auto* user = user_value ? user_value->as_string() : nullptr;
        const auto* invite = invite_value ? invite_value->as_string() : nullptr;
        const auto* name = name_value ? name_value->as_string() : nullptr;
        const auto requested = read_nonnegative_integer(*row, "requested_at_ms");
        if (!user || user->empty() || !invite || invite->empty() || !requested
            || (name_value && !name) || !identifiers.insert(*user).second) {
            return malformed();
        }
        parsed.push_back({*user, *invite, *requested, name ? *name : std::string()});
    }
    if (user_id() != actor || session_id() != session) {
        return malformed();
    }
    result.requests = std::move(parsed);
    return result;
}

AckResult ControlPlaneClient::resolve_conversation_join_request(const std::string& conversation_id,
    const std::string& user_id, bool approved) {
    const auto actor = this->user_id();
    const auto session = session_id();
    const auto response = send_and_wait("join_request_resolve_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"user_id\":" + quote(user_id) + ",\"approved\":" + (approved ? "true" : "false") + "}");
    auto result = parse_ack_response(response, "join_request_resolve_response");
    if (!result.ok) {
        return result;
    }
    const auto payload = parse_payload(*response);
    const auto* decision = payload ? find_member(*payload, "approved") : nullptr;
    const auto* value = decision ? std::get_if<bool>(&decision->storage) : nullptr;
    if (actor.empty() || session.empty() || !valid_response_context(*response, actor, session)
        || !payload || extract_string(*payload, "conversation_id") != conversation_id
        || extract_string(*payload, "user_id") != user_id || !value || *value != approved
        || this->user_id() != actor || session_id() != session) {
        result = {};
        result.error_code = "bad_response";
    }
    return result;
}

ConversationActionResult ControlPlaneClient::add_conversation_participant(
    const std::string& conversation_id,
    const std::string& user_id) {
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"user_id\":" + quote(user_id) + "}";
    auto response = send_and_wait("conversation_add_participant", payload);
    if (!response) {
        ConversationActionResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::remove_conversation_participant(
        const std::string& conversation_id,
        const std::string& user_id) {
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"user_id\":" + quote(user_id) + "}";
    auto response = send_and_wait("conversation_remove_participant", payload);
    if (!response) {
        ConversationActionResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_conversation_action_response(*response);
}

ConversationActionResult ControlPlaneClient::leave_conversation(const std::string& conversation_id,
                                                                bool confirmed) {
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"confirmed\":" + std::string(confirmed ? "true" : "false") + "}";
    auto response = send_and_wait("conversation_leave_request", payload);
    if (!response) {
        ConversationActionResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_conversation_action_response(*response);
}

AckResult ControlPlaneClient::report_conversation(const std::string& conversation_id,
                                                  const std::string& reason,
                                                  const std::string& comment) {
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"reason\":" + quote(reason)
                        + ",\"comment\":" + quote(comment) + "}";
    return parse_ack_response(send_and_wait("report_conversation_request", payload),
                              "report_conversation_response");
}

AckResult ControlPlaneClient::report_messages(const std::string& conversation_id,
    const std::vector<std::string>& message_ids, const std::string& reason, const std::string& comment) {
    const auto payload="{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_ids\":" + quote_string_array(message_ids)
        + ",\"reason\":" + quote(reason) + ",\"comment\":" + quote(comment) + "}";
    return parse_ack_response(send_and_wait("report_messages_request",payload),"report_conversation_response");
}

SharedMediaPageResult ControlPlaneClient::shared_media_page(const std::string& conversation_id,
                                                            const std::string& kind,
                                                            int offset,
                                                            int limit) {
    std::string payload = "{\"conversation_id\":" + quote(conversation_id)
                        + ",\"kind\":" + quote(kind)
                        + ",\"offset\":" + std::to_string(offset)
                        + ",\"limit\":" + std::to_string(limit) + "}";
    auto response = send_and_wait("shared_media_page_request", payload);
    if (!response) {
        SharedMediaPageResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_shared_media_page(*response);
}

namespace {
bool saved_group_string(const JsonObject& object, std::string_view key, bool empty = true) {
    const auto* value = find_member(object, key);
    return value && value->is_string() && (empty || !value->as_string()->empty());
}

bool saved_group_integer(const JsonObject& object, std::string_view key, long long& result) {
    const auto* value = find_member(object, key);
    const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
    if (!number || !std::isfinite(*number) || *number < 0 || *number > 9007199254740991.0 ||
        std::floor(*number) != *number) {
        return false;
    }
    result = static_cast<long long>(*number);
    return true;
}

bool saved_group_message(const JsonObject& message, const std::string& actor) {
    long long timestamp = 0;
    const auto* deleted = find_member(message, "deleted");
    const auto* scheduled = find_member(message, "scheduled");
    return saved_group_string(message, "message_id", false) && saved_group_string(message, "sender_user_id", false) &&
        extract_string(message, "sender_user_id") == actor && saved_group_string(message, "text") &&
        saved_group_integer(message, "created_at_ms", timestamp) &&
        deleted && std::holds_alternative<bool>(deleted->storage) && !extract_bool(message, "deleted") &&
        scheduled && std::holds_alternative<bool>(scheduled->storage) && !extract_bool(message, "scheduled");
}

std::optional<backend::SavedMessageGroup> parse_saved_group(const JsonObject& object,
                                                          const std::string& conversation_id,
                                                          const std::string& actor) {
    if (!saved_group_string(object, "group_id", false) || extract_string(object, "group_id").size() > 128 ||
        !saved_group_string(object, "kind", false) || !saved_group_string(object, "title", false) ||
        !saved_group_string(object, "source_conversation_id") || !saved_group_string(object, "peer_user_id")) {
        return {};
    }
    backend::SavedMessageGroup group;
    group.group_id = extract_string(object, "group_id");
    group.title = extract_string(object, "title");
    group.source_conversation_id = extract_string(object, "source_conversation_id");
    group.peer_user_id = extract_string(object, "peer_user_id");
    const auto* opened = find_member(object, "can_open_source");
    const auto* last = find_member(object, "last_message");
    if (!opened || !std::holds_alternative<bool>(opened->storage) || !last || !last->is_object() ||
        !saved_group_integer(object, "message_count", group.message_count) || group.message_count < 1 ||
        !saved_group_message(*last->as_object(), actor)) {
        return {};
    }
    group.can_open_source = extract_bool(object, "can_open_source");
    const auto kind = extract_string(object, "kind");
    using Kind = backend::SavedMessageGroupKind;
    if (kind == "notes") {
        group.kind = Kind::Notes;
        if (group.peer_user_id != actor || group.can_open_source || !group.source_conversation_id.empty()) {
            return {};
        }
    } else if (kind == "chat") {
        group.kind = Kind::Chat;
        if (group.can_open_source != !group.source_conversation_id.empty() ||
            group.source_conversation_id == conversation_id) {
            return {};
        }
    } else if (kind == "author") {
        group.kind = Kind::Author;
        if (group.peer_user_id.empty() || group.peer_user_id == actor || group.can_open_source ||
            !group.source_conversation_id.empty()) {
            return {};
        }
    } else if (kind == "hidden_author") {
        group.kind = Kind::HiddenAuthor;
        if (!group.peer_user_id.empty() || group.can_open_source || !group.source_conversation_id.empty()) {
            return {};
        }
    } else {
        return {};
    }
    JsonObject wrapper;
    wrapper.emplace("conversation_id", JsonValue{conversation_id});
    wrapper.emplace("messages", JsonValue{JsonArray{*last}});
    const auto parsed = parse_conversation_descriptor(wrapper);
    if (!parsed || parsed->messages.size() != 1) {
        return {};
    }
    group.last_message = parsed->messages.front();
    return group;
}

template <typename Result>
std::optional<JsonObject> saved_groups_payload(Result& result, const std::optional<std::string>& response,
                                              std::string_view type, const std::string& actor,
                                              const std::string& session) {
    result.error_code = response ? "bad_response" : "transport_error";
    if (!response) {
        return {};
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()) {
        return {};
    }
    const auto& envelope = *root.as_object();
    if (!saved_group_string(envelope, "actor_user_id", false) || extract_string(envelope, "actor_user_id") != actor ||
        !saved_group_string(envelope, "session_id", false) || extract_string(envelope, "session_id") != session) {
        return {};
    }
    const auto* payload = find_member(envelope, "payload");
    if (!payload || !payload->is_object()) {
        return {};
    }
    if (extract_string(envelope, "type") == "error") {
        if (saved_group_string(*payload->as_object(), "code", false)) {
            result.error_code = extract_string(*payload->as_object(), "code");
            result.error_message = extract_string(*payload->as_object(), "message");
        }
        return {};
    }
    if (extract_string(envelope, "type") != type) {
        return {};
    }
    return *payload->as_object();
}
} // namespace

backend::SavedMessageGroupsResult ControlPlaneClient::saved_message_groups(const std::string& before, int limit) {
    backend::SavedMessageGroupsResult result;
    if (before.size() > 512 || limit < 1 || limit > 100) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id_;
    const auto session = session_id_;
    const auto response = send_and_wait("saved_messages_groups_request",
        "{\"before\":" + quote(before) + ",\"limit\":" + std::to_string(limit) + "}");
    const auto payload = saved_groups_payload(result, response, "saved_messages_groups_response", actor, session);
    if (!payload || actor != user_id_ || session != session_id_ || !saved_group_string(*payload, "conversation_id") ||
        !saved_group_string(*payload, "next_before") || extract_string(*payload, "next_before").size() > 512) {
        return result;
    }
    const auto* rows = find_member(*payload, "groups");
    if (!rows || !rows->is_array() || rows->as_array()->size() > static_cast<std::size_t>(limit)) {
        return result;
    }
    long long version = 0;
    if (!saved_group_integer(*payload, "version", version)) {
        return result;
    }
    const auto conversation = extract_string(*payload, "conversation_id");
    const auto next = extract_string(*payload, "next_before");
    if (conversation.empty() && version != 0) {
        return result;
    }
    if ((conversation.empty() && !rows->as_array()->empty()) ||
        (!next.empty() && (rows->as_array()->empty() || next == before))) {
        return result;
    }
    std::set<std::string> unique;
    std::vector<backend::SavedMessageGroup> groups;
    for (const auto& row : *rows->as_array()) {
        const auto group = row.is_object() ? parse_saved_group(*row.as_object(), conversation, actor) : std::nullopt;
        if (!group || !unique.insert(group->group_id).second) {
            return result;
        }
        groups.push_back(*group);
    }
    result.ok = true;
    result.error_code.clear();
    result.conversation_id = conversation;
    result.next_before = next;
    result.version = version;
    result.groups = std::move(groups);
    return result;
}

backend::SavedMessageGroupHistoryResult ControlPlaneClient::saved_message_group_history(
    const std::string& group_id, const std::string& before_message_id, int limit) {
    backend::SavedMessageGroupHistoryResult result;
    if (group_id.empty() || group_id.size() > 128 || before_message_id.size() > 128 || limit < 1 || limit > 100) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto actor = user_id_;
    const auto session = session_id_;
    const auto response = send_and_wait("saved_messages_group_history_request", "{\"group_id\":" + quote(group_id)
        + ",\"before_message_id\":" + quote(before_message_id) + ",\"limit\":" + std::to_string(limit) + "}");
    const auto payload = saved_groups_payload(result, response, "saved_messages_group_history_response", actor, session);
    if (!payload || actor != user_id_ || session != session_id_ || !saved_group_string(*payload, "group_id", false) ||
        extract_string(*payload, "group_id") != group_id) {
        return result;
    }
    const auto* row = find_member(*payload, "group");
    const auto* raw = find_member(*payload, "conversation");
    if (!row || !row->is_object() || !raw || !raw->is_object()) {
        return result;
    }
    const auto& object = *raw->as_object();
    const auto* participants = find_member(object, "participant_user_ids");
    const auto* messages = find_member(object, "messages");
    const auto* full = find_member(object, "full_snapshot");
    const auto* more = find_member(object, "has_more");
    if (!saved_group_string(object, "conversation_id", false) || !saved_group_string(object, "peer_kind", false) ||
        extract_string(object, "peer_kind") != "user" || !participants || !participants->is_array() ||
        participants->as_array()->size() != 1 || !participants->as_array()->front().is_string() ||
        *participants->as_array()->front().as_string() != actor || !messages || !messages->is_array() ||
        messages->as_array()->size() > static_cast<std::size_t>(limit) || !full ||
        !std::holds_alternative<bool>(full->storage) || extract_bool(object, "full_snapshot") ||
        !more || !std::holds_alternative<bool>(more->storage) || !saved_group_string(object, "next_before_message_id")) {
        return result;
    }
    const auto conversation_id = extract_string(object, "conversation_id");
    const auto group = parse_saved_group(*row->as_object(), conversation_id, actor);
    if (!group || group->group_id != group_id ||
        group->message_count < static_cast<long long>(messages->as_array()->size())) {
        return result;
    }
    std::set<std::string> unique;
    for (const auto& message : *messages->as_array()) {
        if (!message.is_object() || !saved_group_message(*message.as_object(), actor) ||
            !unique.insert(extract_string(*message.as_object(), "message_id")).second) {
            return result;
        }
    }
    const auto conversation = parse_conversation_descriptor(object);
    if (!conversation || conversation->messages.size() != messages->as_array()->size() ||
        conversation->has_more != !conversation->next_before_message_id.empty() ||
        (conversation->has_more && (conversation->messages.empty() ||
         conversation->next_before_message_id != conversation->messages.front().message_id)) ||
        (!before_message_id.empty() && unique.contains(before_message_id))) {
        return result;
    }
    result.ok = true;
    result.error_code.clear();
    result.group = *group;
    result.conversation = *conversation;
    return result;
}

backend::SessionCallSettingsResult ControlPlaneClient::session_call_settings(std::optional<bool> calls_disabled) {
    backend::SessionCallSettingsResult result;
    const auto expected_actor = user_id();
    const auto expected_session = session_id();
    const auto payload = calls_disabled.has_value()
        ? std::string("{\"calls_disabled\":") + (*calls_disabled ? "true}" : "false}")
        : std::string("{}");
    const auto response = send_and_wait(calls_disabled.has_value()
        ? "session_call_settings_update_request" : "session_call_settings_get_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || expected_actor.empty() || expected_session.empty()
            || user_id() != expected_actor || session_id() != expected_session
            || string_or_empty(*root.as_object(), "actor_user_id") != expected_actor
            || string_or_empty(*root.as_object(), "session_id") != expected_session) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* body = find_member(envelope, "payload");
    const auto* fields = body ? body->as_object() : nullptr;
    if (fields && string_or_empty(envelope, "type") == "error") {
        fill_ack_error(result, *fields);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto* setting = fields ? find_member(*fields, "calls_disabled") : nullptr;
    const auto* disabled = setting ? std::get_if<bool>(&setting->storage) : nullptr;
    if (string_or_empty(envelope, "type") != "session_call_settings" || !disabled) {
        result.error_code = "bad_response";
        return result;
    }
    result.calls_disabled = *disabled;
    result.ok = true;
    return result;
}

DeviceListResult ControlPlaneClient::list_devices() {
    auto response = send_and_wait("device_list_request", "{}");
    if (!response) {
        DeviceListResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_device_list_response(*response);
}

DeviceListResult ControlPlaneClient::revoke_device(const std::string& device_id) {
    auto response = send_and_wait("device_revoke_request", "{\"device_id\":" + quote(device_id) + "}");
    if (!response) {
        DeviceListResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_device_list_response(*response);
}

DeviceListResult ControlPlaneClient::update_device_trust(const std::string& device_id, bool trusted) {
    std::string payload = "{\"device_id\":" + quote(device_id)
                        + ",\"trusted\":" + (trusted ? "true" : "false") + "}";
    auto response = send_and_wait("device_trust_update_request", payload);
    if (!response) {
        DeviceListResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_device_list_response(*response);
}

static backend::PresenceUser read_presence_user(const JsonObject& body) {
    backend::PresenceUser result{extract_string(body, "user_id"), extract_bool(body, "online"),
                                 extract_number(body, "last_seen_at_ms")};
    using Approximation = backend::PresenceApproximation;
    const auto approximate = extract_string(body, "approximate");
    if (approximate == "recently") result.approximation = Approximation::Recently;
    else if (approximate == "week") result.approximation = Approximation::Week;
    else if (approximate == "month") result.approximation = Approximation::Month;
    else if (approximate == "long_ago") result.approximation = Approximation::LongAgo;
    return result;
}

PresenceResult ControlPlaneClient::presence_query(const std::vector<std::string>& user_ids) {
    PresenceResult result;
    std::string payload = "{\"user_ids\":[";
    for (std::size_t i = 0; i < user_ids.size(); ++i) {
        if (i > 0) payload += ",";
        payload += quote(user_ids[i]);
    }
    payload += "]}";
    auto response = send_and_wait("presence_query_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type != "presence_query_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    const auto* users = find_member(*payload_obj, "users");
    if (users && users->is_array()) {
        for (const auto& u_val : *users->as_array()) {
            if (!u_val.is_object()) continue;
            result.users.push_back(read_presence_user(*u_val.as_object()));
        }
    }
    return result;
}

std::optional<backend::PresenceUser> parse_presence_event(const std::string& envelope) {
    if (extract_type(envelope) != "presence_update") return std::nullopt;
    const auto body = parse_payload(envelope);
    if (!body) return std::nullopt;
    auto status = read_presence_user(*body);
    if (status.user_id.empty()) return std::nullopt;
    return status;
}

std::optional<SessionEndReason> parse_session_end_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    JsonValue value;
    if (session_id.empty() || user_id.empty() || !JsonParser(envelope).parse(value) || !value.is_object())
        return std::nullopt;
    const auto& event = *value.as_object();
    if (extract_string(event, "type") != "session_ended" || extract_string(event, "session_id") != session_id
        || extract_string(event, "actor_user_id") != user_id) return std::nullopt;
    const auto* payload = find_member(event, "payload");
    if (!payload || !payload->is_object()) return std::nullopt;
    const auto reason = extract_string(*payload->as_object(), "reason");
    if (reason == "device_revoked") return SessionEndReason::DeviceRevoked;
    if (reason == "password_reset") return SessionEndReason::PasswordReset;
    if (reason == "account_deleted") return SessionEndReason::AccountDeleted;
    return std::nullopt;
}

AckResult ControlPlaneClient::heartbeat_ping() {
    AckResult result;
    auto response = send_and_wait("heartbeat_ping", "{\"client_timestamp_ms\":0}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const std::string type = extract_type(*response);
    if (type == "heartbeat_ack") {
        result.ok = true;
    } else {
        auto payload_obj = parse_payload(*response);
        if (payload_obj) {
            result.error_code = extract_string(*payload_obj, "code");
            result.error_message = extract_string(*payload_obj, "message");
        } else {
            result.error_code = "bad_response";
        }
    }
    return result;
}

AckResult ControlPlaneClient::phone_otp_request(const std::string& phone_number) {
    return parse_ack_response(
        send_and_wait("phone_otp_request", "{\"phone_number\":" + quote(phone_number) + "}"),
        "phone_otp_request_response");
}

backend::PhoneOtpChallengeResult ControlPlaneClient::phone_otp_challenge(const std::string& phone_number) {
    const auto response = send_and_wait("phone_otp_request", "{\"phone_number\":" + quote(phone_number) + "}");
    backend::PhoneOtpChallengeResult result;
    static_cast<AckResult&>(result) = parse_ack_response(response, "phone_otp_request_response");
    if (!result.ok) {
        if (result.error_code.empty() || (response && extract_type(*response) != "error" &&
                                          extract_type(*response) != "phone_otp_request_response")) {
            result.error_code = "bad_response";
            result.error_message = "The server returned an invalid phone sign-in challenge.";
        }
        return result;
    }
    result.ok = false;
    result.error_code = "bad_response";
    result.error_message = "The server returned an invalid phone sign-in challenge.";
    JsonValue envelope;
    if (!response || !JsonParser(*response).parse(envelope) || !envelope.is_object()) {
        return result;
    }
    const auto& fields = *envelope.as_object();
    for (const auto* key : {"session_id", "actor_user_id"}) {
        const auto* value = find_member(fields, key);
        const auto* text = value ? std::get_if<std::string>(&value->storage) : nullptr;
        if (!text || !text->empty()) {
            return result;
        }
    }
    const auto* payload = find_member(fields, "payload");
    if (!payload || !payload->is_object()) {
        return result;
    }
    const auto& body = *payload->as_object();
    const auto* value = find_member(body, "phone_number");
    const auto* phone = value ? std::get_if<std::string>(&value->storage) : nullptr;
    const auto length = read_nonnegative_integer(body, "code_length", 32);
    const auto expiry = read_nonnegative_integer(body, "expires_in_seconds", (std::numeric_limits<int>::max)());
    if (!phone || *phone != phone_number || phone->size() < 8 || phone->size() > 16 || phone->front() != '+' ||
        (*phone)[1] < '1' || (*phone)[1] > '9' ||
        !std::all_of(phone->begin() + 1, phone->end(), [](char digit) { return digit >= '0' && digit <= '9'; }) ||
        !length || *length == 0 || !expiry || *expiry == 0) {
        return result;
    }
    const auto* signup = find_member(body, "supports_signup");
    if (signup && !std::holds_alternative<bool>(signup->storage)) {
        return result;
    }
    result.supports_signup = signup && std::get<bool>(signup->storage);
    result.phone_number = *phone;
    result.code_length = static_cast<int>(*length);
    result.expires_in_seconds = static_cast<int>(*expiry);
    result.error_code.clear();
    result.error_message.clear();
    result.ok = true;
    return result;
}

LoginResult ControlPlaneClient::phone_otp_verify(const std::string& phone_number, const std::string& code,
                                                 const std::string& device_id, const std::string& display_name) {
    return phone_otp_verify_with_two_factor(phone_number, code, device_id, display_name, {});
}

LoginResult ControlPlaneClient::phone_otp_verify_with_two_factor(const std::string& phone_number,
                                                                 const std::string& code, const std::string& device_id,
                                                                 const std::string& display_name,
                                                                 const std::string& factor) {
    return verify_phone_otp({phone_number, code, device_id, factor, std::nullopt}, display_name, false);
}

LoginResult ControlPlaneClient::phone_otp_sign_in(const backend::PhoneOtpSignInRequest& request) {
    return verify_phone_otp(request, {}, true);
}

LoginResult ControlPlaneClient::verify_phone_otp(const backend::PhoneOtpSignInRequest& request,
                                                 const std::string& display_name, bool require_signup) {
    LoginResult result;
    if (!session_id_.empty()) {
        result.error_code = "auth_flow_required";
        result.error_message = "Phone sign-in requires a separate unauthenticated backend session.";
        return result;
    }
    std::string payload = "{\"phone_number\":" + quote(request.phone_number) + ",\"code\":" + quote(request.code) +
                          ",\"device_id\":" + quote(request.device_id) + ",\"display_name\":" + quote(display_name);
    if (!request.two_factor_code.empty()) {
        payload += ",\"two_fa_code\":" + quote(request.two_factor_code);
    }
    if (require_signup) {
        payload += ",\"require_signup\":true";
        if (request.names) {
            payload += ",\"first_name\":" + quote(request.names->first_name) +
                       ",\"last_name\":" + quote(request.names->last_name);
        }
    }
    payload += "}";
    const auto response = send_and_wait("phone_otp_verify_request", payload);
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto payload_obj = parse_payload(*response);
    if (!payload_obj) {
        result.error_code = "bad_response";
        return result;
    }
    if (extract_type(*response) != "phone_otp_verify_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    const auto* created = find_member(*payload_obj, "new_account");
    if (created && !std::holds_alternative<bool>(created->storage)) {
        result.error_code = "bad_response";
        return result;
    }
    result.ok = true;
    result.new_account = created && std::get<bool>(created->storage);
    result.session_id = extract_string(*payload_obj, "session_id");
    result.user_id = extract_string(*payload_obj, "user_id");
    result.display_name = extract_string(*payload_obj, "display_name");
    result.device_id = extract_string(*payload_obj, "device_id");
    bind_authenticated_session(result.session_id, result.user_id);
    return result;
}

backend::TwoFaStatusResult ControlPlaneClient::two_fa_status() {
    const auto response = send_and_wait("two_fa_status_request", "{}");
    if (!response) return {};
    const auto payload = parse_payload(*response);
    if (!payload) return {};
    if (extract_type(*response) != "two_fa_status_response")
        return {false, false, extract_string(*payload, "message")};
    const auto* enabled = find_member(*payload, "enabled");
    if (!enabled || !std::holds_alternative<bool>(enabled->storage)) return {};
    return {true, extract_bool(*payload, "enabled"), {}};
}

TwoFaSetupResult ControlPlaneClient::two_fa_begin_enable() {
    TwoFaSetupResult result;
    auto response = send_and_wait("two_fa_enable_request", "{}");
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) { result.error_code = "bad_response"; return result; }
    if (extract_type(*response) != "two_fa_enable_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.secret = extract_string(*payload_obj, "secret");
    result.provisioning_uri = extract_string(*payload_obj, "provisioning_uri");
    return result;
}

AckResult ControlPlaneClient::two_fa_confirm_enable(const std::string& code) {
    return parse_ack_response(
        send_and_wait("two_fa_verify_request", "{\"code\":" + quote(code) + "}"),
        "two_fa_verify_response");
}

AckResult ControlPlaneClient::two_fa_disable(const std::string& code) {
    return parse_ack_response(
        send_and_wait("two_fa_disable_request", "{\"code\":" + quote(code) + "}"),
        "two_fa_disable_response");
}

AccountExportResult ControlPlaneClient::account_export() {
    AccountExportResult result;
    auto response = send_and_wait("account_export_request", "{}");
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) { result.error_code = "bad_response"; return result; }
    if (extract_type(*response) != "account_export_response") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.ok = true;
    result.user_id = extract_string(*payload_obj, "user_id");
    result.exported_at_ms = extract_number(*payload_obj, "exported_at_ms");
    result.devices = extract_array_size(*payload_obj, "devices");
    result.sessions = extract_array_size(*payload_obj, "sessions");
    result.contacts = extract_array_size(*payload_obj, "contacts");
    result.push_tokens = extract_array_size(*payload_obj, "push_tokens");
    result.authored_messages = extract_array_size(*payload_obj, "authored_messages");
    return result;
}

backend::AccountArchiveIndex ControlPlaneClient::account_archive_index(const std::string& after_chat_id,
    bool include_chats, const std::vector<std::string>& sections) {
    backend::AccountArchiveIndex result;
    std::string payload = "{\"after_chat_id\":" + quote(after_chat_id)
        + ",\"include_chats\":" + (include_chats ? "true" : "false") + ",\"sections\":[";
    bool first = true;
    for (const auto& section : sections) {
        if (!first) payload += ',';
        first = false;
        payload += quote(section);
    }
    payload += "]}";
    const auto response = send_and_wait("account_archive_index_request", payload);
    if (!response) { result.error_code = "transport_error"; return result; }
    const auto data = parse_payload(*response);
    if (!data) { result.error_code = "bad_response"; return result; }
    if (extract_type(*response) != "account_archive_index_response") {
        result.error_code = extract_string(*data, "code");
        result.error_message = extract_string(*data, "message");
        return result;
    }
    const auto* chats = find_member(*data, "chats");
    if (!chats || !chats->is_array()) { result.error_code = "bad_response"; return result; }
    for (const auto& chat : *chats->as_array()) {
        const auto* entry = chat.as_object();
        if (!entry) { result.error_code = "bad_response"; return result; }
        auto id = extract_string(*entry, "id");
        if (id.empty()) { result.error_code = "bad_response"; return result; }
        result.chats.push_back({std::move(id), extract_string(*entry, "title"),
            extract_string(*entry, "kind"), extract_bool(*entry, "public")});
    }
    result.user_id = extract_string(*data, "user_id");
    result.metadata_json = extract_string(*data, "metadata_json");
    result.next_after_chat_id = extract_string(*data, "next_after_chat_id");
    result.ok = !result.user_id.empty() && !result.metadata_json.empty();
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

static std::optional<JsonObject> parse_domain_response(const std::optional<std::string>& response,
    std::string_view expected_type, AckResult& result) {
    if (!response) { result.error_code = "transport_error"; return {}; }
    auto body = parse_payload(*response);
    if (!body) { result.error_code = "bad_response"; return {}; }
    if (extract_type(*response) != expected_type) {
        result.error_code = extract_string(*body, "code");
        result.error_message = extract_string(*body, "message");
        return {};
    }
    return body;
}

static backend::StoryItem story_item(const JsonObject& body) {
    backend::StoryItem item;
    item.id = extract_string(body, "story_id");
    item.owner_user_id = extract_string(body, "owner_user_id");
    item.caption = extract_string(body, "caption");
    item.audience = extract_string(body, "audience");
    item.created_at_ms = extract_number(body, "created_at_ms");
    item.expires_at_ms = extract_number(body, "expires_at_ms");
    item.on_profile = extract_bool(body, "on_profile");
    item.viewed = extract_bool(body, "viewed");
    item.read = item.viewed;
    if (const auto* value = find_member(body, "pinned_to_top")) {
        const auto* flag = std::get_if<bool>(&value->storage);
        if (!flag) {
            return {};
        }
        item.pinned_to_top = *flag;
    }
    if (const auto* value = find_member(body, "read")) {
        const auto* flag = std::get_if<bool>(&value->storage);
        if (!flag) {
            return {};
        }
        item.read = *flag;
    }
    if (const auto* value = find_member(body, "publication_order")) {
        const auto* order = std::get_if<double>(&value->storage);
        if (!order || !std::isfinite(*order) || *order < 0 || *order > 9007199254740991. ||
            std::floor(*order) != *order) {
            return {};
        }
        item.publication_order = static_cast<long long>(*order);
    }
    item.view_count = static_cast<int>(std::clamp(extract_number(body, "view_count"), -1LL, 2147483647LL));
    item.liked = extract_bool(body, "liked");
    if (find_member(body, "like_count"))
        item.like_count = static_cast<int>(std::clamp(extract_number(body, "like_count"), -1LL, 2147483647LL));
    if (find_member(body, "mime_type")) item.mime_type = extract_string(body, "mime_type");
    return item;
}

backend::StoryResult ControlPlaneClient::mark_story_read(const std::string& id, bool record_view) {
    backend::StoryResult result;
    const auto payload = parse_domain_response(send_and_wait("story_read_request",
        "{\"story_id\":" + quote(id) + ",\"record_view\":" + (record_view ? "true" : "false") + '}'),
        "story_updated", result);
    if (!payload) {
        return result;
    }
    result.story = story_item(*payload);
    result.ok = result.story.id == id && !result.story.owner_user_id.empty() &&
                (result.story.read || result.story.viewed) && (!record_view || result.story.viewed);
    if (!result.ok) {
        result.error_code = "bad_response";
    }
    return result;
}

backend::StoryResult ControlPlaneClient::publish_story(const backend::StoryOptions& options, const std::string& contents) {
    const auto request = "{\"caption\":" + quote(options.caption) + ",\"audience\":" + quote(options.audience)
        + ",\"selected_user_ids\":" + quote_string_array(options.selected_user_ids)
        + ",\"duration_hours\":" + std::to_string(options.duration_hours)
        + ",\"on_profile\":" + (options.on_profile ? "true" : "false")
        + ",\"mime_type\":" + quote(options.mime_type)
        + ",\"content_b64\":" + quote(base64_encode(contents)) + '}';
    backend::StoryResult result;
    const auto payload = parse_domain_response(send_and_wait("story_publish_request", request), "story_updated", result);
    if (!payload) return result;
    result.story = story_item(*payload);
    result.ok = !result.story.id.empty() && !result.story.owner_user_id.empty();
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::StoryListResult ControlPlaneClient::list_stories(const std::string& owner, const std::string& section,
    const std::string& before) {
    const auto request = "{\"owner_user_id\":" + quote(owner) + ",\"section\":" + quote(section)
        + ",\"before\":" + quote(before) + '}';
    backend::StoryListResult result;
    const auto payload = parse_domain_response(send_and_wait("story_list_request", request), "story_list_response", result);
    if (!payload) return result;
    const auto* limit = find_member(*payload, "pin_limit");
    const auto* count = find_member(*payload, "pinned_count");
    if (limit || count) {
        const auto* maximum = limit ? std::get_if<double>(&limit->storage) : nullptr;
        const auto* current = count ? std::get_if<double>(&count->storage) : nullptr;
        if (!maximum || !current || !std::isfinite(*maximum) || !std::isfinite(*current)
            || *maximum < 0 || *maximum > 100 || std::floor(*maximum) != *maximum
            || *current < 0 || *current > *maximum || std::floor(*current) != *current
            || owner != user_id_ || section != "profile") {
            result.error_code = "bad_response";
            return result;
        }
        result.pin_limit = static_cast<int>(*maximum);
        result.pinned_count = static_cast<int>(*current);
    }
    const auto* rows = find_member(*payload, "stories");
    if (!rows || !rows->is_array() || rows->as_array()->size() > 50) { result.error_code = "bad_response"; return result; }
    for (const auto& row : *rows->as_array()) {
        const auto* body = row.as_object();
        if (!body) { result.error_code = "bad_response"; return result; }
        auto item = story_item(*body);
        if (item.id.empty() || item.owner_user_id.empty() || (!owner.empty() && item.owner_user_id != owner)) {
            result.error_code = "bad_response";
            return result;
        }
        result.stories.push_back(std::move(item));
    }
    result.next_before = extract_string(*payload, "next_before");
    result.ok = true;
    return result;
}

backend::StoryPhotoResult ControlPlaneClient::story_photo(const std::string& id, bool mark_viewed) {
    const auto request = "{\"story_id\":" + quote(id) + ",\"mark_viewed\":" + (mark_viewed ? "true}" : "false}");
    backend::StoryPhotoResult result;
    const auto payload = parse_domain_response(send_and_wait("story_photo_request", request), "story_photo_response", result);
    if (!payload) return result;
    const auto content = extract_string(*payload, "content_b64");
    if (extract_string(*payload, "story_id") != id || content.size() > 12 * 1024 * 1024) {
        result.error_code = "bad_response";
        return result;
    }
    result.contents = base64_decode(content);
    result.ok = !result.contents.empty() && result.contents.size() <= 8 * 1024 * 1024;
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::StoryMediaResult ControlPlaneClient::story_media(const std::string& id, bool mark_viewed) {
    const auto request = "{\"story_id\":" + quote(id) + ",\"mark_viewed\":" + (mark_viewed ? "true}" : "false}");
    backend::StoryMediaResult result;
    const auto payload = parse_domain_response(send_and_wait("story_media_request", request), "story_media_response", result);
    if (!payload) return result;
    const auto content = extract_string(*payload, "content_b64");
    result.mime_type = extract_string(*payload, "mime_type");
    if (extract_string(*payload, "story_id") != id || content.size() > 12 * 1024 * 1024
        || (result.mime_type != "image/png" && result.mime_type != "video/mp4")) {
        result.error_code = "bad_response";
        return result;
    }
    result.contents = base64_decode(content);
    result.ok = !result.contents.empty() && result.contents.size() <= 8 * 1024 * 1024;
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::StoryResult ControlPlaneClient::story_details(const std::string& id) {
    backend::StoryResult result;
    const auto payload = parse_domain_response(send_and_wait("story_details_request", "{\"story_id\":" + quote(id) + '}'),
        "story_updated", result);
    if (!payload) return result;
    result.story = story_item(*payload);
    result.ok = result.story.id == id && !result.story.owner_user_id.empty();
    return result;
}

backend::MessageResult ControlPlaneClient::send_story_reply(const std::string& id, const std::string& text,
    const std::string& send_key, const backend::TextFormatting& formatting) {
    std::ostringstream encoded;
    write_text_formatting(encoded, formatting, [](auto& out, const auto& value) { out << quote(value); });
    const auto request = "{\"story_id\":" + quote(id) + ",\"text\":" + quote(text)
        + ",\"send_key\":" + quote(send_key) + ",\"formatting\":" + encoded.str() + '}';
    backend::MessageResult result;
    backend::AckResult status;
    const auto payload = parse_domain_response(send_and_wait("story_reply_request", request), "message_deliver", status);
    if (!payload) {
        result.error_code = std::move(status.error_code);
        result.error_message = std::move(status.error_message);
        return result;
    }
    fill_message_result(result, *payload);
    result.conversation_id = extract_string(*payload, "conversation_id");
    result.ok = result.story_reply_to_id == id && !result.message_id.empty() && !result.conversation_id.empty();
    return result;
}

backend::GroupMemberTags ControlPlaneClient::group_member_tags(const std::string& conversation_id,
    const std::optional<backend::GroupMemberTagUpdate>& update) {
    auto request = "{\"conversation_id\":" + quote(conversation_id);
    if (update) request += ",\"target_user_id\":" + quote(update->target_user_id)
        + ",\"tag\":" + quote(update->tag) + ",\"revision\":" + std::to_string(update->revision);
    backend::GroupMemberTags result;
    const auto payload = parse_domain_response(send_and_wait("group_member_tags_request", request + '}'),
        "group_member_tags_response", result);
    if (!payload) return result;
    result.conversation_id = extract_string(*payload, "conversation_id");
    const auto* tags = find_member(*payload, "tags");
    if (result.conversation_id != conversation_id || !tags || !tags->is_object()) return result;
    result.current.revision = extract_number(*payload, "revision");
    result.can_manage = extract_bool(*payload, "can_manage");
    result.can_edit_own = extract_bool(*payload, "can_edit_own");
    for (const auto& [user, tag] : *tags->as_object())
        if (const auto* text = tag.as_string(); text && !text->empty())
            result.current.tags.emplace(user, *text);
    result.ok = true;
    return result;
}

backend::StoryAlbums ControlPlaneClient::story_albums(const std::string& owner,
    const std::optional<backend::StoryAlbumMutation>& update) {
    auto request = "{\"owner_user_id\":" + quote(owner);
    if (update) {
        const auto operation = update->operation == backend::StoryAlbumOperation::Create ? "create"
            : update->operation == backend::StoryAlbumOperation::Update ? "update" : "delete";
        request += ",\"operation\":" + quote(operation) + ",\"album_id\":" + quote(update->id)
            + ",\"title\":" + quote(update->title) + ",\"revision\":" + std::to_string(update->revision)
            + ",\"story_ids\":" + quote_string_array(update->story_ids);
    }
    return request_story_albums(update ? "story_album_mutate_request" : "story_albums_request", request + '}', owner);
}

backend::StoryAlbums ControlPlaneClient::reorder_story_albums(const std::string& owner, long long revision,
    const std::vector<std::string>& album_ids) {
    if (revision < 0 || revision > 9007199254740990LL || album_ids.size() > 100
        || std::set<std::string>(album_ids.begin(), album_ids.end()).size() != album_ids.size()
        || std::any_of(album_ids.begin(), album_ids.end(), [](const auto& id) {
            return id.size() != 38 || !id.starts_with("album_")
                || id.find_first_not_of("0123456789abcdef", 6) != std::string::npos;
        })) {
        backend::StoryAlbums result;
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto request = "{\"owner_user_id\":" + quote(owner) + ",\"revision\":" + std::to_string(revision)
        + ",\"album_ids\":" + quote_string_array(album_ids) + '}';
    auto result = request_story_albums("story_albums_reorder_request", request, owner);
    if (result.ok) {
        std::vector<std::string> confirmed;
        for (const auto& album : result.albums) {
            confirmed.push_back(album.id);
        }
        if (!result.can_edit || !result.can_reorder || confirmed != album_ids
            || (result.revision != revision && result.revision != revision + 1)) {
            result.ok = false;
            result.error_code = "bad_response";
        }
    }
    return result;
}

backend::StoryAlbums ControlPlaneClient::request_story_albums(const std::string& type,
    const std::string& request, const std::string& owner) {
    backend::StoryAlbums result;
    const auto payload = parse_domain_response(send_and_wait(type, request), "story_albums_response", result);
    if (!payload) return result;
    result.owner_user_id = extract_string(*payload, "owner_user_id");
    const auto revision = read_nonnegative_integer(*payload, "revision");
    const auto* editable = find_member(*payload, "can_edit");
    const auto* reorderable = find_member(*payload, "can_reorder");
    const auto* own_stories = find_member(*payload, "has_own_stories");
    const auto* shareable = find_member(*payload, "can_share");
    result.error_code = "bad_response";
    if (!revision || !editable || !std::holds_alternative<bool>(editable->storage)
        || (reorderable && !std::holds_alternative<bool>(reorderable->storage))
        || (own_stories && !std::holds_alternative<bool>(own_stories->storage))
        || (shareable && !std::holds_alternative<bool>(shareable->storage))) {
        return result;
    }
    result.revision = *revision;
    result.can_edit = extract_bool(*payload, "can_edit");
    result.can_reorder = extract_bool(*payload, "can_reorder");
    result.has_own_stories = extract_bool(*payload, "has_own_stories");
    result.can_share = extract_bool(*payload, "can_share");
    const auto* albums = find_member(*payload, "albums");
    if (result.owner_user_id.empty() || (!owner.empty() && result.owner_user_id != owner)
        || !albums || !albums->is_array() || albums->as_array()->size() > 100) return result;
    std::set<std::string> album_ids;
    for (const auto& value : *albums->as_array()) {
        const auto* row = value.as_object();
        if (!row) return result;
        auto id = extract_string(*row, "album_id");
        auto title = extract_string(*row, "title");
        const auto* stories = find_member(*row, "stories");
        if (id.empty() || title.empty() || !album_ids.insert(id).second
            || !stories || !stories->is_array() || stories->as_array()->size() > 100) return result;
        backend::StoryAlbum album{std::move(id), std::move(title), {}};
        std::set<std::string> story_ids;
        for (const auto& value : *stories->as_array()) {
            const auto* story = value.as_object();
            if (!story) return result;
            auto item = story_item(*story);
            if (item.id.empty() || item.owner_user_id != result.owner_user_id
                || !story_ids.insert(item.id).second) return result;
            album.stories.push_back(std::move(item));
        }
        result.albums.push_back(std::move(album));
    }
    result.error_code.clear();
    result.ok = true;
    return result;
}

backend::StoryAlbumLink ControlPlaneClient::story_album_link(
    const std::string& owner, const std::string& album_id) {
    return request_story_album_link("story_album_link_request",
        "{\"owner_user_id\":" + quote(owner) + ",\"album_id\":" + quote(album_id) + '}',
        owner.empty() ? user_id_ : owner, album_id, {});
}

backend::StoryAlbumLink ControlPlaneClient::resolve_story_album_link(const std::string& url) {
    return request_story_album_link("story_album_resolve_request", "{\"url\":" + quote(url) + '}',
        {}, {}, url);
}

backend::StoryAlbumLink ControlPlaneClient::request_story_album_link(const std::string& type,
    const std::string& request, const std::string& owner, const std::string& album_id,
    const std::string& url) {
    backend::StoryAlbumLink result;
    const auto payload = parse_domain_response(send_and_wait(type, request), "story_album_link_response", result);
    if (!payload) {
        return result;
    }
    const auto invalid = [] {
        backend::StoryAlbumLink rejected;
        rejected.error_code = "bad_response";
        return rejected;
    };
    result.url = extract_string(*payload, "url");
    result.owner_user_id = extract_string(*payload, "owner_user_id");
    result.owner_name = extract_string(*payload, "owner_name");
    const auto linked_id = backend::story_album_id_from_public_link(result.url);
    // The existing profile API allows 64 Unicode scalars in each name part.
    constexpr auto max_owner_name_bytes = 2U * 64U * 4U + 1U;
    const auto* value = find_member(*payload, "album");
    const auto* album = value ? value->as_object() : nullptr;
    if (linked_id.empty() || (!url.empty() && result.url != url)
        || (!owner.empty() && result.owner_user_id != owner)
        || (!album_id.empty() && linked_id != album_id)
        || result.owner_user_id.empty() || result.owner_user_id.size() > 128
        || result.owner_user_id.find('\0') != std::string::npos
        || result.owner_name.empty() || result.owner_name.size() > max_owner_name_bytes || !album) {
        return invalid();
    }
    result.album.id = extract_string(*album, "album_id");
    result.album.title = extract_string(*album, "title");
    const auto* stories = find_member(*album, "stories");
    if (result.album.id != linked_id || result.album.title.empty() || result.album.title.size() > 256
        || !stories || !stories->is_array() || stories->as_array()->size() > 100
        || (result.owner_user_id != user_id_ && stories->as_array()->empty())) {
        return invalid();
    }
    std::set<std::string> ids;
    for (const auto& value : *stories->as_array()) {
        const auto* row = value.as_object();
        if (!row) {
            return invalid();
        }
        for (const auto* key : {"on_profile", "viewed", "read", "liked", "pinned_to_top"}) {
            const auto* flag = find_member(*row, key);
            if (!flag || !std::holds_alternative<bool>(flag->storage)) {
                return invalid();
            }
        }
        for (const auto* key : {"caption", "audience", "mime_type"}) {
            const auto* text = find_member(*row, key);
            if (!text || !text->as_string()) {
                return invalid();
            }
        }
        for (const auto* key : {"view_count", "like_count"}) {
            const auto* value = find_member(*row, key);
            const auto* count = value ? std::get_if<double>(&value->storage) : nullptr;
            if (!count || !std::isfinite(*count) || std::floor(*count) != *count
                || *count < -1 || *count > 9007199254740991.
                || (result.owner_user_id == user_id_ ? *count < 0 : *count != -1)) {
                return invalid();
            }
        }
        const auto created = read_nonnegative_integer(*row, "created_at_ms");
        const auto expires = read_nonnegative_integer(*row, "expires_at_ms");
        auto item = story_item(*row);
        if (!created || !expires || *expires <= *created || item.id.size() != 38
            || !item.id.starts_with("story_") || item.owner_user_id != result.owner_user_id
            || !std::all_of(item.id.begin() + 6, item.id.end(), [](char value) {
                return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
            }) || (result.owner_user_id != user_id_ && (!item.on_profile || !item.audience.empty()))
            || !ids.insert(item.id).second
            || (item.mime_type != "image/png" && item.mime_type != "video/mp4")) {
            return invalid();
        }
        result.album.stories.push_back(std::move(item));
    }
    result.error_code.clear();
    result.ok = true;
    return result;
}

backend::StoryResult ControlPlaneClient::manage_story(const std::string& id, const std::string& operation) {
    const auto request = "{\"story_id\":" + quote(id) + ",\"operation\":" + quote(operation) + '}';
    backend::StoryResult result;
    const auto payload = parse_domain_response(send_and_wait("story_manage_request", request), "story_updated", result);
    if (!payload) return result;
    result.story = story_item(*payload);
    result.removed = extract_bool(*payload, "removed");
    result.ok = result.story.id == id && (result.removed || !result.story.owner_user_id.empty());
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::AckResult ControlPlaneClient::manage_stories(const std::vector<std::string>& ids,
    backend::StoryManageOperation operation) {
    const char* wire_operation = nullptr;
    switch (operation) {
    case backend::StoryManageOperation::Delete:
        wire_operation = "delete";
        break;
    case backend::StoryManageOperation::AddToProfile:
        wire_operation = "add_to_profile";
        break;
    case backend::StoryManageOperation::RemoveFromProfile:
        wire_operation = "remove_from_profile";
        break;
    case backend::StoryManageOperation::PinToTop:
        wire_operation = "pin_to_top";
        break;
    case backend::StoryManageOperation::UnpinFromTop:
        wire_operation = "unpin_from_top";
        break;
    default:
        return {false, "invalid_input_payload", "Choose a valid Story action."};
    }
    if (ids.empty() || ids.size() > 100 || std::any_of(ids.begin(), ids.end(), [](const auto& id) {
            return id.size() != 38 || id.find('\0') != std::string::npos;
        })) {
        return {false, "invalid_input_payload", "Choose up to 100 valid stories."};
    }
    const std::set<std::string> expected(ids.begin(), ids.end());
    if (expected.size() != ids.size()) {
        return {false, "invalid_input_payload", "Choose unique stories."};
    }
    const std::vector<std::string> canonical(expected.begin(), expected.end());
    const auto key = quote(user_id_) + ":story_manage:" + wire_operation + ":" + quote_string_array(canonical);
    const auto request_id = mutation_requests_->acquire(key);
    if (!request_id) {
        return {false, "rate_limited", "Could not start another pending Story action. Try again later."};
    }
    const auto response = send_and_wait("story_manage_batch_request",
        "{\"story_ids\":" + quote_string_array(ids) + ",\"operation\":" + quote(wire_operation)
            + ",\"request_id\":" + quote(*request_id) + '}');
    auto result = parse_ack_response(response, "story_manage_batch_response");
    if (!result.ok) {
        if (result.error_code == "invalid_input_payload" || result.error_code == "unknown_message"
            || result.error_code == "conversation_access_denied" || result.error_code == "session_actor_mismatch"
            || result.error_code == "unsupported_message_type") {
            mutation_requests_->complete(key, *request_id);
        }
        return result;
    }
    const auto body = response ? parse_payload(*response) : std::nullopt;
    const auto* managed = body ? find_member(*body, "managed_story_ids") : nullptr;
    if (!body || !managed || !managed->is_array() || managed->as_array()->size() != expected.size()
        || extract_string(*body, "owner_user_id") != user_id_
        || extract_string(*body, "operation") != wire_operation
        || extract_string(*body, "request_id") != *request_id) {
        return {false, "bad_response", "The server did not confirm this Story action."};
    }
    std::set<std::string> actual;
    for (const auto& value : *managed->as_array()) {
        if (!value.is_string() || !actual.insert(*value.as_string()).second) {
            return {false, "bad_response", "The server returned invalid Story identifiers."};
        }
    }
    if (actual != expected) {
        return {false, "bad_response", "The server did not confirm the complete Story selection."};
    }
    mutation_requests_->complete(key, *request_id);
    return result;
}

backend::StoryResult ControlPlaneClient::set_story_like(const std::string& id, bool liked) {
    const auto request = "{\"story_id\":" + quote(id) + ",\"liked\":" + (liked ? "true" : "false") + '}';
    backend::StoryResult result;
    const auto payload = parse_domain_response(send_and_wait("story_like_request", request), "story_updated", result);
    if (!payload) return result;
    result.story = story_item(*payload);
    result.ok = result.story.id == id && !result.story.owner_user_id.empty() && result.story.liked == liked;
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::StoryViewers ControlPlaneClient::story_viewers(const std::string& id, bool liked_only, const std::string& before) {
    const auto request = "{\"story_id\":" + quote(id) + ",\"liked_only\":" + (liked_only ? "true" : "false")
        + ",\"before\":" + quote(before) + '}';
    backend::StoryViewers result;
    const auto payload = parse_domain_response(send_and_wait("story_viewers_request", request), "story_viewers_response", result);
    if (!payload) return result;
    const auto* viewers = find_member(*payload, "viewers");
    if (!viewers || !viewers->is_array()) return result;
    result.total = static_cast<int>(std::clamp(extract_number(*payload, "total"), 0LL, 2147483647LL));
    result.next_before = extract_string(*payload, "next_before");
    for (const auto& value : *viewers->as_array()) {
        const auto* viewer = value.as_object();
        if (!viewer) return result;
        result.viewers.push_back({extract_string(*viewer, "user_id"), extract_string(*viewer, "display_name"),
                                  extract_number(*viewer, "viewed_at_ms"), extract_bool(*viewer, "liked")});
    }
    result.ok = true;
    return result;
}

static bool notification_tone_integer(const JsonValue* value, double minimum, double maximum) {
    if (!value || !std::holds_alternative<double>(value->storage)) {
        return false;
    }
    const auto number = std::get<double>(value->storage);
    return std::isfinite(number) && number == std::floor(number) && number >= minimum && number <= maximum;
}

static bool notification_tone_hex(const std::string& value, std::size_t length) {
    return value.size() == length && std::all_of(value.begin(), value.end(), [](char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
    });
}

static bool notification_tone_id(const std::string& value) {
    return value.starts_with("tone_") && notification_tone_hex(value.substr(5), 32);
}

static bool read_notification_tone(const JsonObject& body, backend::NotificationTone& tone) {
    for (const auto key : {"tone_id", "file_name", "mime_type", "sha256"}) {
        const auto* value = find_member(body, key);
        if (!value || !value->is_string()) {
            return false;
        }
    }
    if (!notification_tone_integer(find_member(body, "size_bytes"), 1, 100 * 1024) ||
        !notification_tone_integer(find_member(body, "duration_ms"), 1, 5000) ||
        !notification_tone_integer(find_member(body, "created_at_ms"), 0, 9007199254740991.)) {
        return false;
    }
    tone.tone_id = extract_string(body, "tone_id");
    tone.file_name = extract_string(body, "file_name");
    tone.mime_type = extract_string(body, "mime_type");
    tone.sha256 = extract_string(body, "sha256");
    if (!notification_tone_id(tone.tone_id) || !notification_tone_hex(tone.sha256, 64) ||
        tone.file_name.empty() || tone.file_name.size() > 255 ||
        std::any_of(tone.file_name.begin(), tone.file_name.end(), [](unsigned char value) {
            return value == 0 || value == '/' || value == '\\' || value == '\r' || value == '\n';
        }) || (tone.mime_type != "audio/mpeg" && tone.mime_type != "audio/ogg" && tone.mime_type != "audio/wav")) {
        return false;
    }
    tone.size_bytes = int(extract_number(body, "size_bytes"));
    tone.duration_ms = int(extract_number(body, "duration_ms"));
    tone.created_at_ms = extract_number(body, "created_at_ms");
    return true;
}

static backend::NotificationToneCatalog read_notification_tone_catalog(const JsonObject& body) {
    backend::NotificationToneCatalog result;
    const auto fail = [&] {
        result.error_code = "bad_response";
        return result;
    };
    const auto* rows = find_member(body, "tones");
    const auto* limits = find_member(body, "limits");
    const auto* available = find_member(body, "upload_available");
    if (!notification_tone_integer(find_member(body, "revision"), 0, (std::numeric_limits<int>::max)()) ||
        !rows || !rows->is_array() || rows->as_array()->size() > 100 || !limits || !limits->is_object() ||
        !available || !std::holds_alternative<bool>(available->storage)) {
        return fail();
    }
    const auto& policy = *limits->as_object();
    if (!notification_tone_integer(find_member(policy, "max_size_bytes"), 1, 100 * 1024) ||
        !notification_tone_integer(find_member(policy, "max_duration_ms"), 1, 5000) ||
        !notification_tone_integer(find_member(policy, "max_saved_count"), 1, 100)) {
        return fail();
    }
    result.revision = int(extract_number(body, "revision"));
    result.upload_available = std::get<bool>(available->storage);
    result.limits = {int(extract_number(policy, "max_size_bytes")), int(extract_number(policy, "max_duration_ms")),
                     int(extract_number(policy, "max_saved_count"))};
    std::set<std::string> ids;
    for (const auto& value : *rows->as_array()) {
        backend::NotificationTone tone;
        if (!value.is_object() || !read_notification_tone(*value.as_object(), tone) || !ids.insert(tone.tone_id).second) {
            return fail();
        }
        result.tones.push_back(std::move(tone));
    }
    result.ok = true;
    return result;
}

std::optional<backend::NotificationToneCatalog> parse_notification_tones_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    JsonValue value;
    if (session_id.empty() || user_id.empty() || !JsonParser(envelope).parse(value) || !value.is_object()) {
        return std::nullopt;
    }
    const auto& event = *value.as_object();
    if (extract_string(event, "type") != "notification_tones_changed" ||
        extract_string(event, "session_id") != session_id || extract_string(event, "actor_user_id") != user_id) {
        return std::nullopt;
    }
    const auto* payload = find_member(event, "payload");
    if (!payload || !payload->is_object()) {
        return std::nullopt;
    }
    auto result = read_notification_tone_catalog(*payload->as_object());
    return result.ok ? std::optional(std::move(result)) : std::nullopt;
}

backend::NotificationToneCatalog ControlPlaneClient::notification_tones() {
    backend::NotificationToneCatalog result;
    const auto body = parse_domain_response(send_and_wait("notification_tones_list_request", "{}"),
                                            "notification_tones_response", result);
    return body ? read_notification_tone_catalog(*body) : result;
}

static backend::NotificationToneResult read_notification_tone_result(const JsonObject& body, bool require_content) {
    backend::NotificationToneResult result;
    const auto fail = [&] {
        result.error_code = "bad_response";
        return result;
    };
    const auto* tone = find_member(body, "tone");
    if (!tone || !tone->is_object() || !read_notification_tone(*tone->as_object(), result.tone)) {
        return fail();
    }
    if (const auto* catalog = find_member(body, "catalog")) {
        if (!catalog->is_object()) {
            return fail();
        }
        result.catalog = read_notification_tone_catalog(*catalog->as_object());
        if (!result.catalog.ok || std::none_of(result.catalog.tones.begin(), result.catalog.tones.end(),
                                               [&](const auto& item) { return item.tone_id == result.tone.tone_id; })) {
            return fail();
        }
    } else if (!require_content) {
        return fail();
    }
    if (require_content) {
        const auto* encoded = find_member(body, "content_b64");
        if (!encoded || !encoded->is_string() || encoded->as_string()->size() > ((100 * 1024 + 2) / 3) * 4) {
            return fail();
        }
        result.contents = base64_decode(*encoded->as_string());
        if (result.contents.size() != std::size_t(result.tone.size_bytes) ||
            base64_encode(result.contents) != *encoded->as_string()) {
            return fail();
        }
    }
    result.ok = true;
    return result;
}

backend::NotificationToneResult ControlPlaneClient::upload_notification_tone(
    const std::string& file_name, const std::string& mime_type, const std::string& contents) {
    backend::NotificationToneResult result;
    const auto request = "{\"file_name\":" + quote(file_name) + ",\"mime_type\":" + quote(mime_type) +
                         ",\"content_b64\":" + quote(base64_encode(contents)) + '}';
    const auto body = parse_domain_response(send_and_wait("notification_tone_upload_request", request),
                                            "notification_tone_response", result);
    return body ? read_notification_tone_result(*body, false) : result;
}

backend::NotificationToneResult ControlPlaneClient::notification_tone(const std::string& tone_id) {
    backend::NotificationToneResult result;
    const auto body = parse_domain_response(
        send_and_wait("notification_tone_get_request", "{\"tone_id\":" + quote(tone_id) + '}'),
        "notification_tone_response", result);
    if (!body) {
        return result;
    }
    result = read_notification_tone_result(*body, true);
    if (result.ok && result.tone.tone_id != tone_id) {
        result.ok = false;
        result.error_code = "bad_response";
    }
    return result;
}

backend::NotificationToneCatalog ControlPlaneClient::remove_notification_tone(const std::string& tone_id) {
    backend::NotificationToneCatalog result;
    const auto body = parse_domain_response(
        send_and_wait("notification_tone_delete_request", "{\"tone_id\":" + quote(tone_id) + '}'),
        "notification_tones_response", result);
    return body ? read_notification_tone_catalog(*body) : result;
}

backend::NotificationToneResult ControlPlaneClient::save_notification_tone(
    const std::string& conversation_id, const std::string& message_id) {
    backend::NotificationToneResult result;
    const auto request = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id) + '}';
    const auto body = parse_domain_response(send_and_wait("notification_tone_save_request", request),
                                            "notification_tone_response", result);
    return body ? read_notification_tone_result(*body, false) : result;
}

static backend::NotificationActivityPage read_notification_activity_page(const JsonObject& body) {
    backend::NotificationActivityPage result;
    const auto fail = [&] {
        result.ok = false;
        result.items.clear();
        result.error_code = "bad_response";
        result.error_message = "The service returned invalid notification activity.";
        return result;
    };
    const auto integer = [](const JsonValue* value, double minimum, double maximum) {
        const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
        return number && std::isfinite(*number) && *number >= minimum && *number <= maximum &&
               *number == std::floor(*number);
    };
    const auto* raw = find_member(body, "items");
    const auto* cursor = find_member(body, "next_cursor");
    if (!raw || !raw->is_array() || raw->as_array()->size() > 100 || !cursor || !cursor->is_string() ||
        cursor->as_string()->size() > 4096) {
        return fail();
    }
    for (const auto& value : *raw->as_array()) {
        const auto* item = value.as_object();
        if (!item) {
            return fail();
        }
        for (const auto key : {"event_id", "kind", "conversation_id", "message_id", "actor_user_id"}) {
            const auto* field = find_member(*item, key);
            if (!field || !field->is_string() || field->as_string()->empty() || field->as_string()->size() > 256) {
                return fail();
            }
        }
        for (const auto key : {"actor_display_name", "emoji", "target_text", "target_mime_type", "target_filename",
                               "poll_question", "poll_option"}) {
            const auto* field = find_member(*item, key);
            if (!field || !field->is_string() || field->as_string()->size() > 65536) {
                return fail();
            }
        }
        for (const auto key : {"unread", "can_notify", "notify", "show_sender", "show_preview", "poll_quiz"}) {
            const auto* field = find_member(*item, key);
            if (!field || !std::holds_alternative<bool>(field->storage)) {
                return fail();
            }
        }
        if (!integer(find_member(*item, "version"), 1, 9007199254740991.0) ||
            !integer(find_member(*item, "created_at_ms"), 0, 9007199254740991.0) ||
            !integer(find_member(*item, "option_index"), -1, 11)) {
            return fail();
        }
        const auto kind = extract_string(*item, "kind");
        if (kind != "reaction" && kind != "poll_vote") {
            return fail();
        }
        backend::NotificationActivity activity;
        activity.event_id = extract_string(*item, "event_id");
        activity.kind = kind == "reaction" ? backend::NotificationActivityKind::Reaction
                                           : backend::NotificationActivityKind::PollVote;
        activity.conversation_id = extract_string(*item, "conversation_id");
        activity.message_id = extract_string(*item, "message_id");
        activity.actor_user_id = extract_string(*item, "actor_user_id");
        activity.actor_display_name = extract_string(*item, "actor_display_name");
        activity.version = static_cast<long long>(extract_number(*item, "version"));
        activity.created_at_ms = static_cast<long long>(extract_number(*item, "created_at_ms"));
        activity.unread = extract_bool(*item, "unread");
        activity.can_notify = extract_bool(*item, "can_notify");
        activity.notify = extract_bool(*item, "notify");
        activity.show_sender = extract_bool(*item, "show_sender");
        activity.show_preview = extract_bool(*item, "show_preview");
        activity.emoji = extract_string(*item, "emoji");
        activity.option_index = static_cast<int>(extract_number(*item, "option_index"));
        activity.target_text = extract_string(*item, "target_text");
        activity.target_mime_type = extract_string(*item, "target_mime_type");
        activity.target_filename = extract_string(*item, "target_filename");
        activity.poll_question = extract_string(*item, "poll_question");
        activity.poll_option = extract_string(*item, "poll_option");
        activity.poll_quiz = extract_bool(*item, "poll_quiz");
        if ((activity.notify && (!activity.unread || !activity.can_notify)) ||
            (activity.can_notify && !activity.unread) ||
            (activity.unread && activity.kind == backend::NotificationActivityKind::Reaction &&
             activity.emoji.empty()) ||
            (activity.kind == backend::NotificationActivityKind::PollVote && activity.option_index < 0)) {
            return fail();
        }
        JsonObject target;
        if (const auto* formatting = find_member(*item, "target_formatting")) {
            if (!formatting->is_object()) {
                return fail();
            }
            target.emplace("formatting", *formatting);
            activity.target_formatting = read_text_formatting(target);
        }
        if (const auto* document = find_member(*item, "target_document_media");
            document && !std::holds_alternative<std::nullptr_t>(document->storage)) {
            if (!document->is_object()) {
                return fail();
            }
            target.emplace("document_media", *document);
            activity.target_document_media = read_document_media(target);
            if (!activity.target_document_media) {
                return fail();
            }
        }
        if (const auto* contact = find_member(*item, "target_contact_card");
            contact && !std::holds_alternative<std::nullptr_t>(contact->storage)) {
            const auto* card = contact->as_object();
            if (!card) {
                return fail();
            }
            for (const auto field : {"user_id", "display_name", "username"}) {
                const auto* text = find_member(*card, field);
                if (!text || !text->is_string()) {
                    return fail();
                }
            }
            target.emplace("contact_card", *contact);
            activity.target_contact_card = read_contact_card(target);
            if (!activity.target_contact_card) {
                return fail();
            }
        }
        result.items.push_back(std::move(activity));
    }
    result.next_cursor = *cursor->as_string();
    result.ok = true;
    return result;
}

std::optional<backend::NotificationActivityPage> parse_notification_activity_event(const std::string& envelope,
                                                                                   const std::string& session_id,
                                                                                   const std::string& user_id) {
    JsonValue value;
    if (session_id.empty() || user_id.empty() || !JsonParser(envelope).parse(value) || !value.is_object()) {
        return std::nullopt;
    }
    const auto& event = *value.as_object();
    if (extract_string(event, "type") != "notification_activity_changed" ||
        extract_string(event, "session_id") != session_id || extract_string(event, "actor_user_id") != user_id) {
        return std::nullopt;
    }
    const auto* payload = find_member(event, "payload");
    if (!payload || !payload->is_object()) {
        return std::nullopt;
    }
    auto result = read_notification_activity_page(*payload->as_object());
    return result.ok ? std::optional(std::move(result)) : std::nullopt;
}

backend::NotificationActivityPage ControlPlaneClient::notification_activity(const std::string& cursor, int limit) {
    backend::NotificationActivityPage result;
    const auto response = send_and_wait("notification_activity_list_request",
                                        "{\"cursor\":" + quote(cursor) + ",\"limit\":" + std::to_string(limit) + "}");
    const auto body = parse_domain_response(response, "notification_activity_response", result);
    return body ? read_notification_activity_page(*body) : result;
}

backend::NotificationActivityPage ControlPlaneClient::notification_activity_event(const std::string& conversation_id,
                                                                                  const std::string& message_id,
                                                                                  const std::string& event_id) {
    backend::NotificationActivityPage result;
    const auto response =
        send_and_wait("notification_activity_get_request", "{\"conversation_id\":" + quote(conversation_id) +
                                                               ",\"message_id\":" + quote(message_id) +
                                                               ",\"event_id\":" + quote(event_id) + "}");
    const auto body = parse_domain_response(response, "notification_activity_response", result);
    return body ? read_notification_activity_page(*body) : result;
}

backend::NotificationActivityPage
ControlPlaneClient::read_notification_activity(const std::string& conversation_id, const std::string& message_id,
                                               const std::vector<std::string>& event_ids) {
    std::string payload =
        "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id) + ",\"event_ids\":[";
    for (std::size_t i = 0; i != event_ids.size(); ++i) {
        if (i) {
            payload += ',';
        }
        payload += quote(event_ids[i]);
    }
    payload += "]}";
    backend::NotificationActivityPage result;
    const auto response = send_and_wait("notification_activity_read_request", payload);
    const auto body = parse_domain_response(response, "notification_activity_response", result);
    return body ? read_notification_activity_page(*body) : result;
}
static backend::ReactionNotificationSettings read_reaction_notification_settings(const JsonObject& body) {
    backend::ReactionNotificationSettings result;
    const auto integer = [](const JsonValue* value, int maximum) {
        if (!value || !std::holds_alternative<double>(value->storage)) {
            return false;
        }
        const auto number = std::get<double>(value->storage);
        return std::isfinite(number) && number == std::floor(number) && number >= 0 && number <= maximum;
    };
    const auto* previews = find_member(body, "show_previews");
    if (!integer(find_member(body, "revision"), (std::numeric_limits<int>::max)()) ||
        !integer(find_member(body, "messages_from"), 2) || !integer(find_member(body, "poll_votes_from"), 2) ||
        !previews || !std::holds_alternative<bool>(previews->storage)) {
        result.error_code = "bad_response";
        result.error_message = "The service returned invalid notification preferences.";
        return result;
    }
    result.revision = int(extract_number(body, "revision"));
    result.messages_from = static_cast<backend::ReactionNotificationSource>(int(extract_number(body, "messages_from")));
    result.poll_votes_from = static_cast<backend::ReactionNotificationSource>(int(extract_number(body, "poll_votes_from")));
    result.show_previews = std::get<bool>(previews->storage);
    result.ok = true;
    return result;
}

std::optional<backend::ReactionNotificationSettings> parse_reaction_notification_settings_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    JsonValue value;
    if (session_id.empty() || user_id.empty() || !JsonParser(envelope).parse(value) || !value.is_object()) {
        return std::nullopt;
    }
    const auto& event = *value.as_object();
    if (extract_string(event, "type") != "reaction_notification_settings_changed" ||
        extract_string(event, "session_id") != session_id || extract_string(event, "actor_user_id") != user_id) {
        return std::nullopt;
    }
    const auto* payload = find_member(event, "payload");
    if (!payload || !payload->is_object()) {
        return std::nullopt;
    }
    auto settings = read_reaction_notification_settings(*payload->as_object());
    return settings.ok ? std::optional(std::move(settings)) : std::nullopt;
}

backend::ReactionNotificationSettings ControlPlaneClient::reaction_notification_settings(
    const std::optional<backend::ReactionNotificationSettingsUpdate>& update) {
    std::string payload = "{}";
    if (update) {
        payload = "{\"revision\":" + std::to_string(update->revision);
        if (update->messages_from.has_value()) {
            payload += ",\"messages_from\":" + std::to_string(static_cast<int>(*update->messages_from));
        }
        if (update->poll_votes_from.has_value()) {
            payload += ",\"poll_votes_from\":" + std::to_string(static_cast<int>(*update->poll_votes_from));
        }
        if (update->show_previews.has_value()) {
            payload += ",\"show_previews\":";
            payload += *update->show_previews ? "true" : "false";
        }
        payload += '}';
    }
    backend::ReactionNotificationSettings result;
    const auto response = send_and_wait(update ? "reaction_notification_settings_update_request"
                                               : "reaction_notification_settings_get_request", payload);
    const auto body = parse_domain_response(response, "reaction_notification_settings_response", result);
    return body ? read_reaction_notification_settings(*body) : result;
}

static backend::NotificationRules read_notification_rules(const JsonObject& body) {
    backend::NotificationRules result;
    const auto fail = [&] {
        result.error_code = "bad_response";
        return result;
    };
    const auto integer = [](const JsonValue* value, double minimum, double maximum) {
        if (!value || !std::holds_alternative<double>(value->storage)) {
            return false;
        }
        const auto number = std::get<double>(value->storage);
        return std::isfinite(number) && number == std::floor(number) && number >= minimum && number <= maximum;
    };
    if (!integer(find_member(body, "revision"), 0, (std::numeric_limits<int>::max)())) {
        return fail();
    }
    for (const auto key : {"account_enabled", "account_previews"}) {
        const auto* value = find_member(body, key);
        if (value && !std::holds_alternative<bool>(value->storage)) {
            return fail();
        }
    }
    const auto* raw_categories = find_member(body, "categories");
    const auto* raw_exceptions = find_member(body, "exceptions");
    if (!raw_categories || !raw_categories->is_object() || !raw_exceptions || !raw_exceptions->is_array()) {
        result.error_code = "bad_response";
        return result;
    }
    result.revision = int(std::clamp(extract_number(body, "revision"), 0LL, 2147483647LL));
    result.account_enabled = extract_bool(body, "account_enabled", true);
    result.account_previews = extract_bool(body, "account_previews", true);
    const auto* category_sounds = find_member(body, "category_sounds");
    if (category_sounds && !category_sounds->is_object()) {
        return fail();
    }
    if (const auto* tones = find_member(body, "category_tones")) {
        if (!tones->is_object()) {
            return fail();
        }
        for (const auto& [category, value] : *tones->as_object()) {
            if ((category != "private" && category != "groups" && category != "channels") || !value.is_string() ||
                !notification_tone_id(*value.as_string())) {
                return fail();
            }
            result.category_tones[category] = *value.as_string();
        }
    }
    const auto* category_mutes = find_member(body, "category_mutes");
    if (category_mutes && !category_mutes->is_object()) {
        return fail();
    }
    for (const auto category : {"private", "groups", "channels"}) {
        const auto* enabled = find_member(*raw_categories->as_object(), category);
        if (enabled && !std::holds_alternative<bool>(enabled->storage)) {
            return fail();
        }
        result.categories[category] = extract_bool(*raw_categories->as_object(), category, true);
        if (category_sounds) {
            const auto* sound = find_member(*category_sounds->as_object(), category);
            if (!sound || !std::holds_alternative<bool>(sound->storage)) {
                return fail();
            }
            result.category_sounds[category] = std::get<bool>(sound->storage);
        } else {
            result.category_sounds[category] = true;
        }
        if (category_mutes && category_mutes->is_object()) {
            const auto* raw_until = find_member(*category_mutes->as_object(), category);
            if (raw_until && !integer(raw_until, 0, 9007199254740991.)) {
                return fail();
            }
            const auto until = extract_number(*category_mutes->as_object(), category);
            if (until > 0) {
                result.category_mutes[category] = until;
            }
        }
    }
    std::set<std::string> peers;
    for (const auto& row : *raw_exceptions->as_array()) {
        const auto* entry = row.as_object();
        if (!entry) {
            result.error_code = "bad_response";
            return result;
        }
        backend::NotificationException exception;
        exception.conversation_id = extract_string(*entry, "conversation_id");
        exception.category = extract_string(*entry, "category");
        if (exception.conversation_id.empty() || !peers.insert(exception.conversation_id).second ||
            !result.categories.contains(exception.category)) {
            result.error_code = "bad_response";
            return result;
        }
        for (const auto key : {"preview_enabled", "sound_enabled"}) {
            const auto* value = find_member(*entry, key);
            const auto nullable_preview = std::string_view(key) == "preview_enabled" && value &&
                                          std::holds_alternative<std::nullptr_t>(value->storage);
            if (value && !nullable_preview && !std::holds_alternative<bool>(value->storage)) {
                return fail();
            }
        }
        const auto* raw_until = find_member(*entry, "muted_until_ms");
        if (raw_until && !std::holds_alternative<std::nullptr_t>(raw_until->storage) &&
            !integer(raw_until, -1, 9007199254740991.)) {
            return fail();
        }
        if (const auto* value = find_member(*entry, "muted_until_ms");
            value && std::holds_alternative<double>(value->storage)) {
            exception.muted_until_ms = extract_number(*entry, "muted_until_ms");
        }
        if (const auto* value = find_member(*entry, "preview_enabled");
            value && std::holds_alternative<bool>(value->storage)) {
            exception.preview_enabled = std::get<bool>(value->storage);
        }
        exception.sound_enabled = extract_bool(*entry, "sound_enabled", true);
        if (const auto* inherited = find_member(*entry, "inherit_sound")) {
            if (!std::holds_alternative<bool>(inherited->storage)) {
                return fail();
            }
            exception.inherit_sound = std::get<bool>(inherited->storage);
            if (exception.inherit_sound && !category_sounds) {
                return fail();
            }
        }
        if (const auto* selected = find_member(*entry, "tone_id")) {
            if (!selected->is_string() || (!selected->as_string()->empty() && !notification_tone_id(*selected->as_string())) ||
                (exception.inherit_sound && !selected->as_string()->empty())) {
                return fail();
            }
            exception.tone_id = *selected->as_string();
        }
        result.exceptions.push_back(std::move(exception));
    }
    result.ok = true;
    return result;
}

std::optional<backend::NotificationRules>
parse_notification_rules_event(const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    JsonValue value;
    if (session_id.empty() || user_id.empty() || !JsonParser(envelope).parse(value) || !value.is_object()) {
        return std::nullopt;
    }
    const auto& event = *value.as_object();
    if (extract_string(event, "type") != "notification_rules_changed" ||
        extract_string(event, "session_id") != session_id || extract_string(event, "actor_user_id") != user_id) {
        return std::nullopt;
    }
    const auto* payload = find_member(event, "payload");
    if (!payload || !payload->is_object()) {
        return std::nullopt;
    }
    const auto& body = *payload->as_object();
    for (const auto key : {"account_enabled", "account_previews"}) {
        const auto* flag = find_member(body, key);
        if (!flag || !std::holds_alternative<bool>(flag->storage)) {
            return std::nullopt;
        }
    }
    const auto* categories = find_member(body, "categories");
    if (!categories || !categories->is_object()) {
        return std::nullopt;
    }
    for (const auto key : {"private", "groups", "channels"}) {
        const auto* flag = find_member(*categories->as_object(), key);
        if (!flag || !std::holds_alternative<bool>(flag->storage)) {
            return std::nullopt;
        }
    }
    auto rules = read_notification_rules(body);
    return rules.ok ? std::optional(std::move(rules)) : std::nullopt;
}

backend::NotificationActorPolicyResult ControlPlaneClient::notification_actor_policy(const std::string& sender_user_id) {
    backend::NotificationActorPolicyResult result;
    if (sender_user_id.empty()) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto expected_actor = user_id();
    const auto expected_session = session_id();
    const auto response = send_and_wait("notification_actor_policy_request",
        "{\"sender_user_id\":" + quote(sender_user_id) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
            || expected_actor.empty() || expected_session.empty()
            || user_id() != expected_actor || session_id() != expected_session
            || string_or_empty(*root.as_object(), "actor_user_id") != expected_actor
            || string_or_empty(*root.as_object(), "session_id") != expected_session) {
        result.error_code = "bad_response";
        return result;
    }
    const auto& envelope = *root.as_object();
    const auto* value = find_member(envelope, "payload");
    const auto* fields = value ? value->as_object() : nullptr;
    if (fields && string_or_empty(envelope, "type") == "error") {
        fill_ack_error(result, *fields);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto* enabled_value = fields ? find_member(*fields, "enabled") : nullptr;
    const auto* enabled = enabled_value ? std::get_if<bool>(&enabled_value->storage) : nullptr;
    const auto* revision_value = fields ? find_member(*fields, "revision") : nullptr;
    const auto* revision = revision_value ? std::get_if<double>(&revision_value->storage) : nullptr;
    const auto* change_value = fields ? find_member(*fields, "next_change_ms") : nullptr;
    const auto* change = change_value ? std::get_if<double>(&change_value->storage) : nullptr;
    if (string_or_empty(envelope, "type") != "notification_actor_policy_response" || !fields || !enabled
            || string_or_empty(*fields, "sender_user_id") != sender_user_id
            || !revision || !std::isfinite(*revision) || *revision < 0
            || *revision > 2'147'483'647 || std::floor(*revision) != *revision
            || !change || !std::isfinite(*change) || *change < 0
            || *change > 9'007'199'254'740'991.0 || std::floor(*change) != *change) {
        result.error_code = "bad_response";
        return result;
    }
    result.sender_user_id = sender_user_id;
    result.enabled = *enabled;
    result.revision = static_cast<int>(*revision);
    result.next_change_ms = static_cast<long long>(*change);
    result.ok = true;
    return result;
}

backend::NotificationRules
ControlPlaneClient::notification_rules(const std::optional<backend::NotificationRulesUpdate>& update) {
    std::string payload = "{}";
    if (update) {
        const auto boolean = [](const std::optional<bool>& value) {
            return value ? (*value ? "true" : "false") : "null";
        };
        payload = "{\"revision\":" + std::to_string(update->revision) + ",\"category\":" + quote(update->category) +
                  ",\"enabled\":" + boolean(update->enabled);
        if (update->category_muted_until_ms) {
            payload += ",\"category_muted_until_ms\":" + std::to_string(*update->category_muted_until_ms);
        }
        if (update->clear_exceptions) {
            payload += ",\"clear_exceptions\":true";
        }
        if (update->category_sound_enabled) {
            payload += ",\"category_sound_enabled\":";
            payload += boolean(update->category_sound_enabled);
        }
        if (update->category_tone_id) {
            payload += ",\"category_tone_id\":" + quote(*update->category_tone_id);
        }
        payload += ",\"exceptions\":[";
        bool first = true;
        for (const auto& entry : update->exceptions) {
            if (!first) {
                payload += ',';
            }
            first = false;
            payload += "{\"conversation_id\":" + quote(entry.conversation_id) +
                       ",\"remove\":" + (entry.remove ? "true" : "false") + ",\"muted_until_ms\":" +
                       (entry.muted_until_ms ? std::to_string(*entry.muted_until_ms) : "null") +
                       ",\"sound_enabled\":" + (entry.sound_enabled ? "true" : "false") +
                       ",\"inherit_sound\":" + (entry.inherit_sound ? "true" : "false") +
                       ",\"preview_enabled\":" + boolean(entry.preview_enabled);
            if (entry.tone_id) {
                payload += ",\"tone_id\":" + quote(*entry.tone_id);
            }
            payload += '}';
        }
        payload += "]}";
    }
    backend::NotificationRules result;
    const auto response =
        send_and_wait(update ? "notification_rules_update_request" : "notification_rules_get_request", payload);
    const auto body = parse_domain_response(response, "notification_rules_response", result);
    if (!body) {
        return result;
    }
    return read_notification_rules(*body);
}

static bool read_business_week(const JsonObject& body, std::vector<backend::BusinessHoursInterval>& result) {
    const auto* week = find_member(body, "week");
    if (!week || !week->is_array()) return false;
    for (const auto& value : *week->as_array()) {
        const auto* interval = value.as_object();
        if (!interval) return false;
        const auto start = extract_number(*interval, "start"), end = extract_number(*interval, "end");
        if (start < 0 || end <= start || end > 10080) return false;
        result.push_back({int(start), int(end)});
    }
    return true;
}

backend::BusinessHours ControlPlaneClient::business_hours(const std::optional<backend::BusinessHoursUpdate>& update) {
    std::string payload = "{}";
    if (update) {
        payload = std::string("{\"enabled\":") + (update->enabled ? "true" : "false")
            + ",\"timezone\":" + quote(update->timezone) + ",\"revision\":" + std::to_string(update->revision)
            + ",\"week\":[";
        bool first = true;
        for (const auto& interval : update->week) {
            if (!std::exchange(first, false)) payload += ',';
            payload += "{\"start\":" + std::to_string(interval.start) + ",\"end\":" + std::to_string(interval.end) + '}';
        }
        payload += "]}";
    }
    backend::BusinessHours result;
    const auto body = parse_domain_response(send_and_wait(update ? "business_hours_update_request" : "business_hours_get_request", payload),
        "business_hours_response", result);
    if (!body) return result;
    auto& schedule = result.schedule;
    schedule.enabled = extract_bool(*body, "enabled");
    schedule.timezone = extract_string(*body, "timezone");
    schedule.revision = extract_number(*body, "revision");
    result.premium = extract_bool(*body, "premium");
    result.ok = read_business_week(*body, schedule.week);
    return result;
}

backend::BusinessAutomation ControlPlaneClient::business_automation(const std::string& kind,
    const std::optional<backend::BusinessAutomationRule>& update) {
    std::string payload = "{\"kind\":" + quote(kind);
    if (update) {
        const auto& rule = *update;
        payload += ",\"revision\":" + std::to_string(rule.revision)
            + ",\"rule\":{\"enabled\":" + (rule.enabled ? "true" : "false")
            + ",\"template_id\":" + quote(rule.template_id) + ",\"all_except\":" + (rule.all_except ? "true" : "false")
            + ",\"include_types\":" + quote_string_array(rule.include_types) + ",\"include_users\":" + quote_string_array(rule.include_users)
            + ",\"exclude_types\":" + quote_string_array(rule.exclude_types) + ",\"exclude_users\":" + quote_string_array(rule.exclude_users)
            + ",\"days\":" + std::to_string(rule.days) + ",\"schedule\":" + quote(rule.schedule)
            + ",\"from_ms\":" + std::to_string(rule.from_ms) + ",\"until_ms\":" + std::to_string(rule.until_ms)
            + ",\"offline_only\":" + (rule.offline_only ? "true" : "false") + '}';
    }
    payload += '}';
    backend::BusinessAutomation result;
    const auto body = parse_domain_response(send_and_wait(update ? "business_automation_update_request" : "business_automation_get_request",
        payload), "business_automation_response", result);
    if (!body || extract_string(*body, "kind") != kind) return result;
    const auto* ruleEntry = find_member(*body, "rule");
    const auto* source = ruleEntry ? ruleEntry->as_object() : nullptr;
    if (!source) return result;
    auto& rule = result.rule;
    rule.revision = extract_number(*body, "revision");
    rule.enabled = extract_bool(*source, "enabled");
    rule.template_id = extract_string(*source, "template_id");
    rule.all_except = extract_bool(*source, "all_except");
    for (const auto& [name, output] : {std::pair{"include_types", &rule.include_types}, std::pair{"include_users", &rule.include_users},
                                      std::pair{"exclude_types", &rule.exclude_types}, std::pair{"exclude_users", &rule.exclude_users}}) {
        const auto* values = find_member(*source, name);
        if (!values || !values->is_array()) return result;
        for (const auto& item : *values->as_array()) {
            const auto* value = item.as_string();
            if (!value || value->empty()) return result;
            output->push_back(*value);
        }
    }
    if (kind == "greeting") {
        rule.days = int(extract_number(*source, "days"));
    } else {
        rule.schedule = extract_string(*source, "schedule");
        rule.from_ms = extract_number(*source, "from_ms");
        rule.until_ms = extract_number(*source, "until_ms");
        rule.offline_only = extract_bool(*source, "offline_only");
    }
    result.premium = extract_bool(*body, "premium");
    result.template_available = extract_bool(*body, "template_available");
    result.ok = true;
    return result;
}

namespace {

bool read_business_text(const JsonObject& object, const char* key, std::string& result,
    std::size_t maximum, bool required = false) {
    const auto* field = find_member(object, key);
    if (!field) {
        return !required;
    }
    const auto* text = field->as_string();
    if (!text || text->size() > maximum || text->find('\0') != std::string::npos) {
        return false;
    }
    result = *text;
    return !required || !result.empty();
}

bool valid_business_formatting(const JsonObject& object, const backend::TextFormatting& parsed) {
    const auto* value = find_member(object, "formatting");
    if (!value) {
        return true;
    }
    const auto* format = value->as_object();
    if (!format) {
        return false;
    }
    for (const auto* key : {"spans", "blocks"}) {
        if (const auto* field = find_member(*format, key)) {
            const auto* entries = field->as_array();
            const auto count = std::string_view(key) == "spans" ? parsed.spans.size() : parsed.blocks.size();
            if (!entries || entries->size() > 256 || entries->size() != count) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

backend::BusinessLinks ControlPlaneClient::business_links(const std::optional<backend::BusinessLinkMutation>& update) {
    std::string payload = "{}";
    if (update) {
        const auto& link = update->link;
        const auto operation = update->operation == backend::BusinessLinkOperation::Create ? "create"
            : update->operation == backend::BusinessLinkOperation::Update ? "update" : "delete";
        std::ostringstream formatting;
        write_text_formatting(formatting, link.formatting, [](auto& out, const auto& value) { out << quote(value); });
        payload = "{\"operation\":" + quote(operation) + ",\"revision\":" + std::to_string(update->revision)
            + ",\"id\":" + quote(link.id) + ",\"title\":" + quote(link.title) + ",\"text\":" + quote(link.text)
            + ",\"formatting\":" + formatting.str() + '}';
    }
    const auto actor = user_id_;
    const auto session = session_id_;
    const auto rejected = [](const char* code) {
        backend::BusinessLinks result;
        result.error_code = code;
        return result;
    };
    if (actor.empty() || session.empty()) {
        return rejected("invalid_session");
    }
    backend::BusinessLinks result;
    const auto response = send_and_wait(update ? "business_link_mutate_request" : "business_links_get_request", payload);
    const auto body = parse_domain_response(response, "business_links_response", result);
    if (!body) {
        return result;
    }
    if (user_id_ != actor || session_id_ != session) {
        return rejected("invalid_session");
    }
    if (!valid_response_context(*response, actor, session)) {
        return rejected("bad_response");
    }
    const auto* links = find_member(*body, "links");
    const auto* personal = find_member(*body, "personal_links");
    if (!links || !links->is_array() || links->as_array()->size() > 1000
        || !personal || !personal->is_array() || personal->as_array()->size() > 1000) {
        return rejected("bad_response");
    }
    std::set<std::string> ids;
    for (const auto& value : *links->as_array()) {
        const auto* row = value.as_object();
        backend::BusinessLink item;
        if (!row || !read_business_text(*row, "id", item.id, 32, true)
            || !read_business_text(*row, "url", item.url, 128, true)
            || backend::business_chat_link_id(item.url) != item.id || !ids.insert(item.id).second
            || !read_business_text(*row, "title", item.title, 256)
            || !read_business_text(*row, "text", item.text, 16384)) {
            return rejected("bad_response");
        }
        const auto clicks = find_member(*row, "clicks")
            ? read_nonnegative_integer(*row, "clicks", 2147483647LL) : std::optional<long long>(0);
        item.formatting = read_text_formatting(*row);
        if (!clicks || !valid_business_formatting(*row, item.formatting)) {
            return rejected("bad_response");
        }
        item.clicks = static_cast<int>(*clicks);
        result.links.push_back(std::move(item));
    }
    for (const auto& value : *personal->as_array()) {
        const auto* url = value.as_string();
        if (!url || url->empty() || url->size() > 4096 || url->find('\0') != std::string::npos) {
            return rejected("bad_response");
        }
        result.personal_links.push_back(*url);
    }
    const auto revision = find_member(*body, "revision")
        ? read_nonnegative_integer(*body, "revision") : std::optional<long long>(0);
    const auto limit = find_member(*body, "limit")
        ? read_nonnegative_integer(*body, "limit", 1000) : std::optional<long long>(0);
    const auto message_limit = find_member(*body, "message_limit")
        ? read_nonnegative_integer(*body, "message_limit", 65536) : std::optional<long long>(0);
    if (!revision || !limit || !message_limit) {
        return rejected("bad_response");
    }
    if (const auto* premium = find_member(*body, "premium")) {
        const auto* flag = std::get_if<bool>(&premium->storage);
        if (!flag) {
            return rejected("bad_response");
        }
        result.premium = *flag;
    }
    result.revision = *revision;
    result.limit = static_cast<int>(*limit);
    result.message_limit = static_cast<int>(*message_limit);
    result.ok = true;
    return result;
}

backend::BusinessLinkResolution ControlPlaneClient::resolve_business_link(const std::string& id) {
    const auto rejected = [](const char* code) {
        backend::BusinessLinkResolution result;
        result.error_code = code;
        return result;
    };
    const auto actor = user_id_;
    const auto session = session_id_;
    if (actor.empty() || session.empty()) {
        return rejected("invalid_session");
    }
    backend::BusinessLinkResolution result;
    const auto response = send_and_wait("business_link_resolve_request", "{\"id\":" + quote(id) + '}');
    const auto body = parse_domain_response(response, "business_link_resolve_response", result);
    if (!body) {
        return result;
    }
    if (user_id_ != actor || session_id_ != session) {
        return rejected("invalid_session");
    }
    if (!valid_response_context(*response, actor, session)
        || !read_business_text(*body, "target_user_id", result.target_user_id, 128, true)
        || !read_business_text(*body, "text", result.text, 16384)) {
        return rejected("bad_response");
    }
    result.formatting = read_text_formatting(*body);
    if (!valid_business_formatting(*body, result.formatting)) {
        return rejected("bad_response");
    }
    result.ok = true;
    return result;
}

namespace {

bool read_bot_text(const JsonObject& object, const char* key, std::string& result,
    std::size_t maximum, bool empty = false) {
    const auto* entry = find_member(object, key);
    const auto* text = entry ? entry->as_string() : nullptr;
    if (!text || (!empty && text->empty()) || text->size() > maximum
        || std::any_of(text->begin(), text->end(), [](unsigned char byte) { return byte < 32; })) {
        return false;
    }
    result = *text;
    return true;
}

bool read_bot_flag(const JsonObject& object, const char* key, bool& result) {
    const auto* entry = find_member(object, key);
    const auto* value = entry ? std::get_if<bool>(&entry->storage) : nullptr;
    if (!value) {
        return false;
    }
    result = *value;
    return true;
}

bool valid_bot_query(std::string_view text) {
    return text.size() <= 64 && std::all_of(text.begin(), text.end(), [](unsigned char byte) {
        return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')
            || (byte >= '0' && byte <= '9') || byte == '_' || byte == '.';
    });
}

bool read_bot_identity(const JsonObject& object, backend::BusinessBotIdentity& result) {
    return read_bot_text(object, "id", result.id, 1024)
        && read_bot_text(object, "username", result.username, 64)
        && valid_bot_query(result.username)
        && read_bot_text(object, "name", result.name, 256)
        && read_bot_flag(object, "is_bot", result.is_bot) && result.is_bot
        && read_bot_flag(object, "supports_business", result.supports_business)
        && read_bot_flag(object, "own_result", result.own_result);
}

bool read_bot_list(const JsonObject& object, const char* key, std::vector<std::string>& result,
    bool categories, const std::string& actor) {
    const auto* entry = find_member(object, key);
    const auto* values = entry ? entry->as_array() : nullptr;
    if (!values || values->size() > (categories ? 4 : 100)) {
        return false;
    }
    static const std::set<std::string> types = {"new_chats", "existing_chats", "contacts", "non_contacts"};
    std::set<std::string> seen;
    for (const auto& value : *values) {
        const auto* text = value.as_string();
        if (!text || text->empty() || text->size() > 1024
            || std::any_of(text->begin(), text->end(), [](unsigned char byte) { return byte < 32; })
            || (categories ? !types.contains(*text) : *text == actor)
            || !seen.insert(*text).second) {
            return false;
        }
        result.push_back(*text);
    }
    return std::is_sorted(result.begin(), result.end());
}

bool read_bot_configuration(const JsonObject& object, const std::string& actor,
    backend::BusinessBotConfiguration& result) {
    const auto permissions = read_nonnegative_integer(object, "permissions", backend::business_bot_permissions_mask);
    const auto* entry = find_member(object, "recipients");
    const auto* recipients = entry ? entry->as_object() : nullptr;
    if (!read_bot_text(object, "bot_id", result.bot_id, 1024, true) || result.bot_id == actor
        || !permissions || !(*permissions & 1) || !recipients
        || !read_bot_flag(*recipients, "all_except", result.recipients.all_except)
        || !read_bot_list(*recipients, "include_types", result.recipients.include_types, true, actor)
        || !read_bot_list(*recipients, "exclude_types", result.recipients.exclude_types, true, actor)
        || !read_bot_list(*recipients, "include_users", result.recipients.include_users, false, actor)
        || !read_bot_list(*recipients, "exclude_users", result.recipients.exclude_users, false, actor)) {
        return false;
    }
    result.permissions = static_cast<std::uint32_t>(*permissions);
    return !result.bot_id.empty() || result == backend::BusinessBotConfiguration();
}

backend::BusinessBotConfiguration canonical_bot_configuration(backend::BusinessBotConfiguration value) {
    for (auto* values : {&value.recipients.include_types, &value.recipients.exclude_types,
                        &value.recipients.include_users, &value.recipients.exclude_users}) {
        std::sort(values->begin(), values->end());
        values->erase(std::unique(values->begin(), values->end()), values->end());
    }
    return value;
}

bool read_bot_execution(const JsonObject& object, bool available, std::uint32_t& permissions, bool& reconnect,
                        std::uint32_t& pending, std::uint32_t mask = 511) {
    const auto* entry = find_member(object, "execution_permissions");
    const auto parsed = entry ? read_nonnegative_integer(object, "execution_permissions", mask) : std::optional<long long>(0);
    if (!parsed || (*parsed != 0 && !(*parsed & 1)) || available != (*parsed != 0)) {
        return false;
    }
    if (find_member(object, "execution_reconnect_required")
        && !read_bot_flag(object, "execution_reconnect_required", reconnect)) {
        return false;
    }
    const auto waiting = find_member(object, "pending_execution_permissions")
        ? read_nonnegative_integer(object, "pending_execution_permissions", mask & ~3U) : std::optional<long long>(0);
    if (!waiting || (*waiting & ~static_cast<long long>(mask & ~3U)) || (*waiting & *parsed)
        || (*waiting && reconnect)) {
        return false;
    }
    pending = static_cast<std::uint32_t>(*waiting);
    if (reconnect && available) {
        return false;
    }
    permissions = static_cast<std::uint32_t>(*parsed);
    return true;
}

bool read_bot_connection(const JsonObject& object, const std::string& actor, backend::BusinessBotConnection& result) {
    const auto revision = read_nonnegative_integer(object, "configuration_revision");
    const auto paused = read_nonnegative_integer(object, "pause_revision");
    const auto permissions = read_nonnegative_integer(object, "execution_permissions", 511);
    if (!read_bot_text(object, "owner_user_id", result.owner_user_id, 1024) || result.owner_user_id == actor
        || !read_bot_text(object, "owner_name", result.owner_name, 516)
        || !read_bot_text(object, "connection_id", result.connection_id, 512)
        || !valid_business_bot_identifier(result.owner_user_id)
        || !valid_business_bot_identifier(result.owner_name, 516)
        || !valid_business_bot_identifier(result.connection_id, 512)
        || !revision || !*revision || !paused || !permissions || !(*permissions & 1)
        || result.connection_id != "business:" + result.owner_user_id + ':' + std::to_string(*revision)) {
        return false;
    }
    result.configuration_revision = *revision;
    result.pause_revision = *paused;
    result.execution_permissions = static_cast<std::uint32_t>(*permissions);
    return true;
}

bool read_bot_content_access(const JsonObject& object, std::uint32_t permissions,
                             const char* available_key, const char* pending_key, bool& available, bool& pending) {
    available = false;
    pending = false;
    if (!find_member(object, available_key) && !find_member(object, pending_key)) {
        return true;
    }
    return read_bot_flag(object, available_key, available)
        && read_bot_flag(object, pending_key, pending) && !(available && pending)
        && (!(available || pending) || (permissions & 1));
}

std::string bot_configuration_json(const backend::BusinessBotConfiguration& value) {
    const auto& recipients = value.recipients;
    return "{\"bot_id\":" + quote(value.bot_id) + ",\"permissions\":" + std::to_string(value.permissions)
        + ",\"recipients\":{\"all_except\":" + (recipients.all_except ? "true" : "false")
        + ",\"include_types\":" + quote_string_array(recipients.include_types)
        + ",\"include_users\":" + quote_string_array(recipients.include_users)
        + ",\"exclude_types\":" + quote_string_array(recipients.exclude_types)
        + ",\"exclude_users\":" + quote_string_array(recipients.exclude_users) + "}}";
}

} // namespace

std::optional<JsonObject> ControlPlaneClient::request_business_bots(const std::string& operation,
    const std::string& payload, const std::string& response_type, backend::AckResult& result) {
    const auto actor = user_id();
    const auto session = session_id();
    if (actor.empty() || session.empty()) {
        result.error_code = "invalid_session";
        return std::nullopt;
    }
    const auto response = send_and_wait(operation, payload);
    if (!response) {
        result.error_code = "transport_error";
        return std::nullopt;
    }
    result.error_code = "bad_response";
    JsonValue root;
    if (!JsonParser(*response).parse(root) || !root.is_object()
        || user_id() != actor || session_id() != session
        || string_or_empty(*root.as_object(), "actor_user_id") != actor
        || string_or_empty(*root.as_object(), "session_id") != session) {
        return std::nullopt;
    }
    const auto& envelope = *root.as_object();
    const auto* entry = find_member(envelope, "payload");
    const auto* body = entry ? entry->as_object() : nullptr;
    if (!body) {
        return std::nullopt;
    }
    const auto type = string_or_empty(envelope, "type");
    if (type == "error") {
        fill_ack_error(result, *body);
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        } else if (result.error_code == "unknown_message_type" || result.error_code == "invalid_message_type"
            || (result.error_code == "unknown"
                && result.error_message == "'" + operation + "' is not a valid MessageType")) {
            result.error_code = "unsupported_provider";
            result.error_message = "Business bot settings are unavailable on this service.";
        }
        return std::nullopt;
    }
    if (type != response_type) {
        return std::nullopt;
    }
    return *body;
}

backend::BusinessBotUsername ControlPlaneClient::business_bot_set_username(const backend::BusinessBotUsernameRequest& request) {
    backend::BusinessBotUsername failed;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512) || request.username.size() > 32
        || std::any_of(request.username.begin(), request.username.end(), [](unsigned char byte) { return byte > 127; })) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots("business_bot_set_username_request",
        "{\"owner_user_id\":" + quote(request.owner_user_id)
            + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"username\":" + quote(request.username) + '}',
        "business_bot_set_username_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotUsername parsed;
    const auto revision = read_nonnegative_integer(*body, "configuration_revision");
    const auto permissions = read_nonnegative_integer(*body, "execution_permissions", 511);
    if (body->size() != 6 || !revision || !*revision || !permissions || !(*permissions & 1)
        || !(*permissions & 256)
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_text(*body, "owner_user_id", parsed.owner_user_id, 1024)
        || parsed.owner_user_id != request.owner_user_id
        || !read_bot_text(*body, "connection_id", parsed.connection_id, 512)
        || parsed.connection_id != request.connection_id
        || parsed.connection_id != "business:" + parsed.owner_user_id + ':' + std::to_string(*revision)
        || !read_bot_flag(*body, "changed", parsed.changed)
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.configuration_revision = *revision;
    parsed.execution_permissions = static_cast<std::uint32_t>(*permissions);
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotPhoto ControlPlaneClient::business_bot_set_photo(const backend::BusinessBotPhotoRequest& request) {
    backend::BusinessBotPhoto failed;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512)
        || request.png_bytes.size() > 2 * 1048576) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots(request.is_public
        ? "business_bot_set_public_photo_request" : "business_bot_set_photo_request",
        "{\"owner_user_id\":" + quote(request.owner_user_id)
            + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"content_b64\":" + quote(base64_encode(request.png_bytes)) + '}',
        request.is_public ? "business_bot_set_public_photo_response"
                          : "business_bot_set_photo_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotPhoto parsed;
    const auto revision = read_nonnegative_integer(*body, "configuration_revision");
    const auto permissions = read_nonnegative_integer(*body, "execution_permissions", 511);
    if (body->size() != 6 || !revision || !*revision || !permissions || !(*permissions & 1)
        || !(*permissions & 128)
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_text(*body, "owner_user_id", parsed.owner_user_id, 1024)
        || parsed.owner_user_id != request.owner_user_id
        || !read_bot_text(*body, "connection_id", parsed.connection_id, 512)
        || parsed.connection_id != request.connection_id
        || parsed.connection_id != "business:" + parsed.owner_user_id + ':' + std::to_string(*revision)
        || !read_bot_flag(*body, "changed", parsed.changed)
        || (!request.png_bytes.empty() && !parsed.changed)
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.configuration_revision = *revision;
    parsed.execution_permissions = static_cast<std::uint32_t>(*permissions);
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotBio ControlPlaneClient::business_bot_set_bio(const backend::BusinessBotBioRequest& request) {
    backend::BusinessBotBio failed;
    const auto actor = user_id();
    const auto session = session_id();
    const auto bio = normalized_profile_bio(request.bio);
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512) || !bio) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots("business_bot_set_bio_request",
        "{\"owner_user_id\":" + quote(request.owner_user_id)
            + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"bio\":" + quote(request.bio) + '}',
        "business_bot_set_bio_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotBio parsed;
    const auto revision = read_nonnegative_integer(*body, "configuration_revision");
    const auto permissions = read_nonnegative_integer(*body, "execution_permissions", 511);
    const auto limit = read_nonnegative_integer(*body, "bio_limit", 140);
    const auto* value = find_member(*body, "bio");
    const auto* returned = value ? value->as_string() : nullptr;
    if (body->size() != 8 || !revision || !*revision || !permissions || !(*permissions & 1)
        || !(*permissions & 64) || !limit || (*limit != 70 && *limit != 140)
        || !returned || *returned != *bio
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_text(*body, "owner_user_id", parsed.owner_user_id, 1024)
        || parsed.owner_user_id != request.owner_user_id
        || !read_bot_text(*body, "connection_id", parsed.connection_id, 512)
        || parsed.connection_id != request.connection_id
        || parsed.connection_id != "business:" + parsed.owner_user_id + ':' + std::to_string(*revision)
        || !read_bot_flag(*body, "changed", parsed.changed)
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    const auto count = std::count_if(bio->begin(), bio->end(), [](unsigned char byte) {
        return (byte & 0xc0) != 0x80;
    });
    if (count > *limit) {
        return failed;
    }
    parsed.configuration_revision = *revision;
    parsed.execution_permissions = static_cast<std::uint32_t>(*permissions);
    parsed.bio = *bio;
    parsed.bio_limit = static_cast<int>(*limit);
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotName ControlPlaneClient::business_bot_set_name(const backend::BusinessBotNameRequest& request) {
    backend::BusinessBotName failed;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512)
        || !valid_profile_name_part(request.names.first_name, false)
        || !valid_profile_name_part(request.names.last_name, true)) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots("business_bot_set_name_request",
        "{\"owner_user_id\":" + quote(request.owner_user_id)
            + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"first_name\":" + quote(request.names.first_name)
            + ",\"last_name\":" + quote(request.names.last_name) + '}',
        "business_bot_set_name_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotName parsed;
    const auto revision = read_nonnegative_integer(*body, "configuration_revision");
    const auto permissions = read_nonnegative_integer(*body, "execution_permissions", 511);
    const auto full_name = request.names.first_name
        + (request.names.last_name.empty() ? std::string() : " " + request.names.last_name);
    if (body->size() != 9 || !revision || !*revision || !permissions || !(*permissions & 1)
        || !(*permissions & 32)
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_text(*body, "owner_user_id", parsed.owner_user_id, 1024)
        || parsed.owner_user_id != request.owner_user_id
        || !read_bot_text(*body, "connection_id", parsed.connection_id, 512)
        || parsed.connection_id != request.connection_id
        || parsed.connection_id != "business:" + parsed.owner_user_id + ':' + std::to_string(*revision)
        || !read_bot_text(*body, "first_name", parsed.names.first_name, 256)
        || !read_bot_text(*body, "last_name", parsed.names.last_name, 256, true)
        || parsed.names.first_name != request.names.first_name || parsed.names.last_name != request.names.last_name
        || !read_bot_text(*body, "display_name", parsed.display_name, 516) || parsed.display_name != full_name
        || !read_bot_flag(*body, "changed", parsed.changed)
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.configuration_revision = *revision;
    parsed.execution_permissions = static_cast<std::uint32_t>(*permissions);
    parsed.ok = true;
    return parsed;
}

backend::BusinessBots ControlPlaneClient::business_bot_settings(const std::optional<backend::BusinessBotsUpdate>& update) {
    backend::BusinessBots failed;
    const auto actor = user_id();
    const auto session = session_id();
    auto wanted = update ? canonical_bot_configuration(update->configuration) : backend::BusinessBotConfiguration();
    if (update) {
        JsonValue input;
        backend::BusinessBotConfiguration checked;
        if (update->revision < 0 || update->revision > 9007199254740991LL
            || !JsonParser(bot_configuration_json(wanted)).parse(input) || !input.is_object()
            || !read_bot_configuration(*input.as_object(), actor, checked)
            || (!wanted.bot_id.empty() && !wanted.recipients.all_except
                && wanted.recipients.include_types.empty() && wanted.recipients.include_users.empty())) {
            failed.error_code = "invalid_input_payload";
            return failed;
        }
    }
    const auto payload = update ? "{\"revision\":" + std::to_string(update->revision)
        + ",\"configuration\":" + bot_configuration_json(wanted) + '}' : "{}";
    const auto body = request_business_bots(update ? "business_bots_update_request" : "business_bots_get_request",
        payload, "business_bots_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBots parsed;
    const auto revision = read_nonnegative_integer(*body, "revision");
    const auto* configuration_entry = find_member(*body, "configuration");
    const auto* configuration = configuration_entry ? configuration_entry->as_object() : nullptr;
    const auto* bot_entry = find_member(*body, "current_bot");
    if (!read_bot_text(*body, "user_id", parsed.user_id, 1024) || parsed.user_id != actor
        || !revision || !configuration || !bot_entry
        || !read_bot_flag(*body, "premium", parsed.premium)
        || !read_bot_flag(*body, "can_edit", parsed.can_edit) || parsed.can_edit != parsed.premium
        || !read_bot_flag(*body, "can_disconnect", parsed.can_disconnect)
        || !read_bot_flag(*body, "configuration_available", parsed.configuration_available)
        || !parsed.configuration_available
        || !read_bot_flag(*body, "execution_available", parsed.execution_available)
        || !read_bot_execution(*body, parsed.execution_available, parsed.execution_permissions, parsed.execution_reconnect_required, parsed.pending_execution_permissions)
        || !read_bot_content_access(*body, parsed.execution_permissions, "photo_access_available", "photo_access_pending",
                                    parsed.photo_access_available, parsed.photo_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "file_access_available", "file_access_pending",
                                    parsed.file_access_available, parsed.file_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "voice_access_available", "voice_access_pending",
                                    parsed.voice_access_available, parsed.voice_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "music_access_available", "music_access_pending",
                                    parsed.music_access_available, parsed.music_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "video_access_available", "video_access_pending",
                                    parsed.video_access_available, parsed.video_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "video_note_access_available", "video_note_access_pending",
                                    parsed.video_note_access_available, parsed.video_note_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "animation_access_available", "animation_access_pending",
                                    parsed.animation_access_available, parsed.animation_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "sticker_access_available", "sticker_access_pending",
                                    parsed.sticker_access_available, parsed.sticker_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "edit_access_available", "edit_access_pending",
                                    parsed.edit_access_available, parsed.edit_access_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "deletion_events_available", "deletion_events_pending",
                                    parsed.deletion_events_available, parsed.deletion_events_pending)
        || !read_bot_content_access(*body, parsed.execution_permissions, "media_deletion_events_available", "media_deletion_events_pending",
                                    parsed.media_deletion_events_available, parsed.media_deletion_events_pending)
        || !read_bot_configuration(*configuration, actor, parsed.configuration)
        || parsed.can_disconnect != !parsed.configuration.bot_id.empty()) {
        return failed;
    }
    if (const auto* bot = bot_entry->as_object()) {
        backend::BusinessBotIdentity identity;
        if (!read_bot_identity(*bot, identity) || identity.id != parsed.configuration.bot_id) {
            return failed;
        }
        parsed.current_bot = std::move(identity);
    } else if (!std::holds_alternative<std::nullptr_t>(bot_entry->storage)) {
        return failed;
    }
    if ((parsed.pending_execution_permissions && !parsed.execution_available)
        || ((parsed.execution_available || parsed.execution_reconnect_required || parsed.pending_execution_permissions)
        && (!parsed.premium || !parsed.current_bot || !parsed.current_bot->supports_business
            || ((parsed.execution_permissions | parsed.pending_execution_permissions) & ~parsed.configuration.permissions)))) {
        return failed;
    }
    parsed.revision = *revision;
    if ((parsed.configuration.bot_id.empty() && parsed.current_bot)
        || (update && (parsed.configuration != wanted
            || (parsed.revision != update->revision
                && (update->revision == 9007199254740991LL || parsed.revision != update->revision + 1))
            || (!wanted.bot_id.empty() && (!parsed.current_bot || !parsed.current_bot->supports_business))))
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotChat ControlPlaneClient::business_bot_chat(const std::string& conversation_id,
    const std::optional<backend::BusinessBotChatUpdate>& update) {
    backend::BusinessBotChat failed;
    const auto actor = user_id();
    const auto session = session_id();
    std::string action;
    if (update) {
        switch (update->action) {
        case backend::BusinessBotChatAction::Pause: action = "pause"; break;
        case backend::BusinessBotChatAction::Resume: action = "resume"; break;
        case backend::BusinessBotChatAction::Remove: action = "remove"; break;
        default:
            failed.error_code = "invalid_input_payload";
            return failed;
        }
    }
    if (conversation_id.empty() || conversation_id.size() > 256
        || std::any_of(conversation_id.begin(), conversation_id.end(), [](unsigned char value) { return value < 32; })
        || (update && (update->configuration_revision < 0 || update->configuration_revision > 9007199254740991LL
            || update->pause_revision < 0 || update->pause_revision > 9007199254740991LL))) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    auto payload = "{\"conversation_id\":" + quote(conversation_id);
    if (update) {
        payload += ",\"configuration_revision\":" + std::to_string(update->configuration_revision)
            + ",\"pause_revision\":" + std::to_string(update->pause_revision)
            + ",\"action\":" + quote(action);
    }
    payload += '}';
    const auto body = request_business_bots(update ? "business_bot_chat_update_request" : "business_bot_chat_get_request",
        payload, "business_bot_chat_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotChat parsed;
    const auto configuration_revision = read_nonnegative_integer(*body, "configuration_revision");
    const auto pause_revision = read_nonnegative_integer(*body, "pause_revision");
    const auto* identity = find_member(*body, "current_bot");
    if (!read_bot_text(*body, "user_id", parsed.user_id, 1024) || parsed.user_id != actor
        || !read_bot_text(*body, "conversation_id", parsed.conversation_id, 256)
        || parsed.conversation_id != conversation_id
        || !read_bot_text(*body, "peer_user_id", parsed.peer_user_id, 1024) || parsed.peer_user_id == actor
        || !read_bot_text(*body, "bot_id", parsed.bot_id, 1024, true)
        || parsed.bot_id == actor || parsed.bot_id == parsed.peer_user_id
        || !configuration_revision || !pause_revision || !identity
        || !read_bot_flag(*body, "eligible", parsed.eligible)
        || !read_bot_flag(*body, "paused", parsed.paused)
        || !read_bot_flag(*body, "can_pause", parsed.can_pause)
        || !read_bot_flag(*body, "can_remove", parsed.can_remove)
        || !read_bot_flag(*body, "execution_available", parsed.execution_available)
        || !read_bot_execution(*body, parsed.execution_available, parsed.execution_permissions,
            parsed.execution_reconnect_required, parsed.pending_execution_permissions, 31)
        || parsed.can_remove != parsed.eligible
        || (parsed.bot_id.empty() && (parsed.eligible || parsed.paused || parsed.can_pause))
        || (!parsed.eligible && (parsed.paused || parsed.can_pause))
        || (parsed.paused && !parsed.can_pause)) {
        return failed;
    }
    if (const auto* object = identity->as_object()) {
        backend::BusinessBotIdentity bot;
        if (!read_bot_identity(*object, bot) || bot.id != parsed.bot_id) {
            return failed;
        }
        parsed.current_bot = std::move(bot);
    } else if (!std::holds_alternative<std::nullptr_t>(identity->storage)) {
        return failed;
    }
    if ((parsed.execution_available && (!parsed.eligible || parsed.paused))
        || ((parsed.execution_available || parsed.execution_reconnect_required || parsed.pending_execution_permissions)
            && (!parsed.current_bot || !parsed.current_bot->supports_business))
        || ((parsed.execution_permissions & 2) && !parsed.can_pause)) {
        return failed;
    }
    parsed.configuration_revision = *configuration_revision;
    parsed.pause_revision = *pause_revision;
    if (update) {
        const bool removed = update->action == backend::BusinessBotChatAction::Remove;
        if (parsed.configuration_revision < update->configuration_revision
            || parsed.configuration_revision > update->configuration_revision + (removed ? 1 : 0)
            || parsed.pause_revision < update->pause_revision || parsed.pause_revision > update->pause_revision + 1
            || (removed ? parsed.eligible : !parsed.eligible
                || parsed.paused != (update->action == backend::BusinessBotChatAction::Pause))) {
            return failed;
        }
    }
    if (user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotConnections ControlPlaneClient::business_bot_connections(
    const backend::BusinessBotConnectionsQuery& query) {
    backend::BusinessBotConnections failed;
    if (!valid_business_bot_identifier(query.after_owner_user_id, 1024, true)
        || query.limit < 1 || query.limit > 30) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto actor = user_id();
    const auto session = session_id();
    const auto body = request_business_bots("business_bot_connections_request",
        "{\"after_owner_user_id\":" + quote(query.after_owner_user_id) + ",\"limit\":" + std::to_string(query.limit) + '}',
        "business_bot_connections_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotConnections parsed;
    const auto* entry = find_member(*body, "connections");
    const auto* values = entry ? entry->as_array() : nullptr;
    if (!read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_text(*body, "next_owner_user_id", parsed.next_owner_user_id, 1024, true)
        || !read_bot_flag(*body, "has_more", parsed.has_more) || !values || values->size() > query.limit) {
        return failed;
    }
    auto previous = query.after_owner_user_id;
    for (const auto& value : *values) {
        const auto* object = value.as_object();
        backend::BusinessBotConnection connection;
        if (!object || !read_bot_connection(*object, actor, connection) || connection.owner_user_id <= previous) {
            return failed;
        }
        previous = connection.owner_user_id;
        parsed.connections.push_back(std::move(connection));
    }
    if ((parsed.has_more && (parsed.connections.size() != query.limit || parsed.next_owner_user_id != previous))
        || (!parsed.has_more && !parsed.next_owner_user_id.empty())
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Text);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_photo_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Photo);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_file_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::File);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_voice_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Voice);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_music_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Music);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_video_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Video);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_video_note_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::VideoNote);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_animation_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Animation);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_sticker_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Sticker);
}

backend::BusinessBotEvents ControlPlaneClient::business_bot_edit_events(const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_events(query, BusinessBotContent::Edit);
}

backend::BusinessBotEvents ControlPlaneClient::request_business_bot_events(
        const backend::BusinessBotEventsQuery& query, BusinessBotContent kind) {
    backend::BusinessBotEvents failed;
    const bool photos = kind == BusinessBotContent::Photo;
    const bool files = kind == BusinessBotContent::File;
    const bool voices = kind == BusinessBotContent::Voice;
    const bool music = kind == BusinessBotContent::Music;
    const bool video = kind == BusinessBotContent::Video;
    const bool video_note = kind == BusinessBotContent::VideoNote;
    const bool animation = kind == BusinessBotContent::Animation;
    const bool sticker = kind == BusinessBotContent::Sticker;
    const bool edits = kind == BusinessBotContent::Edit;
    const bool attachments = photos || files || voices || music || video || video_note || animation || sticker;
    const bool strict = attachments || edits;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(query.owner_user_id) || query.owner_user_id == actor
        || !valid_business_bot_identifier(query.connection_id, 512)
        || query.after_event_id < 0 || query.after_event_id > 9007199254740991LL
        || query.limit < 1 || query.limit > 30) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots(edits ? "business_bot_edit_events_request"
        : sticker ? "business_bot_sticker_events_request" : animation ? "business_bot_animation_events_request"
        : video_note ? "business_bot_video_note_events_request"
        : video ? "business_bot_video_events_request"
        : music ? "business_bot_music_events_request"
        : voices ? "business_bot_voice_events_request"
        : files ? "business_bot_file_events_request"
        : photos ? "business_bot_photo_events_request" : "business_bot_events_request",
        "{\"owner_user_id\":" + quote(query.owner_user_id) + ",\"connection_id\":" + quote(query.connection_id)
            + ",\"after_event_id\":" + std::to_string(query.after_event_id) + ",\"limit\":" + std::to_string(query.limit) + '}',
        edits ? "business_bot_edit_events_response" : sticker ? "business_bot_sticker_events_response" : animation ? "business_bot_animation_events_response" : video_note ? "business_bot_video_note_events_response" : video ? "business_bot_video_events_response" : music ? "business_bot_music_events_response"
            : voices ? "business_bot_voice_events_response" : files ? "business_bot_file_events_response"
            : photos ? "business_bot_photo_events_response" : "business_bot_events_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotEvents parsed;
    const auto next = read_nonnegative_integer(*body, "next_event_id");
    const auto* entry = find_member(*body, "events");
    const auto* values = entry ? entry->as_array() : nullptr;
    if ((strict && body->size() != 10)
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_connection(*body, actor, parsed.connection)
        || parsed.connection.owner_user_id != query.owner_user_id || parsed.connection.connection_id != query.connection_id
        || !read_bot_flag(*body, "has_more", parsed.has_more) || !next || *next < query.after_event_id
        || !values || values->size() > query.limit || (parsed.has_more && values->size() != query.limit)) {
        return failed;
    }
    auto previous = query.after_event_id;
    for (const auto& value : *values) {
        const auto* object = value.as_object();
        backend::BusinessBotEvent event;
        const auto identifier = object ? read_nonnegative_integer(*object, "event_id") : std::nullopt;
        const auto* message_entry = object ? find_member(*object, "message") : nullptr;
        const auto* message = message_entry ? message_entry->as_object() : nullptr;
        if (!object || (strict && object->size() != 4) || !identifier || *identifier <= previous || *identifier > *next
            || !read_bot_text(*object, "conversation_id", event.conversation_id, 512)
            || !read_bot_text(*object, "peer_user_id", event.peer_user_id, 1024)
            || event.peer_user_id == actor || event.peer_user_id == query.owner_user_id
            || !valid_business_bot_identifier(event.conversation_id, 512)
            || !valid_business_bot_identifier(event.peer_user_id)
            || !message || !(sticker ? read_business_sticker_message(*message, event.message)
                                   : animation ? read_business_animation_message(*message, event.message)
                                   : video_note ? read_business_video_note_message(*message, event.message)
                                   : video ? read_business_video_message(*message, event.message)
                                   : music ? read_business_music_message(*message, event.message)
                                   : voices ? read_business_voice_message(*message, event.message)
                                   : files ? read_business_file_message(*message, event.message)
                                  : photos ? read_business_photo_message(*message, event.message)
                                           : read_business_text_message(*message, event.message))
            || (event.message.sender_user_id != query.owner_user_id && event.message.sender_user_id != event.peer_user_id)
            || (event.message.business_bot && (event.message.business_bot->id == query.owner_user_id
                || event.message.business_bot->id == event.peer_user_id))) {
            return failed;
        }
        event.event_id = *identifier;
        event.message.conversation_id = event.conversation_id;
        previous = *identifier;
        parsed.events.push_back(std::move(event));
    }
    if ((parsed.has_more && *next <= query.after_event_id) || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.next_event_id = *next;
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotDeletionEvents ControlPlaneClient::business_bot_deletion_events(
        const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_deletion_events(
        query, "business_bot_deletion_events_request", "business_bot_deletion_events_response");
}

backend::BusinessBotDeletionEvents ControlPlaneClient::business_bot_media_deletion_events(
        const backend::BusinessBotEventsQuery& query) {
    return request_business_bot_deletion_events(
        query, "business_bot_media_deletion_events_request", "business_bot_media_deletion_events_response");
}

backend::BusinessBotDeletionEvents ControlPlaneClient::request_business_bot_deletion_events(
        const backend::BusinessBotEventsQuery& query, const std::string& operation, const std::string& response_type) {
    backend::BusinessBotDeletionEvents failed;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(query.owner_user_id) || query.owner_user_id == actor
        || !valid_business_bot_identifier(query.connection_id, 512)
        || query.after_event_id < 0 || query.after_event_id > 9007199254740991LL
        || query.limit < 1 || query.limit > 30) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots(operation,
        "{\"owner_user_id\":" + quote(query.owner_user_id) + ",\"connection_id\":" + quote(query.connection_id)
            + ",\"after_event_id\":" + std::to_string(query.after_event_id)
            + ",\"limit\":" + std::to_string(query.limit) + '}',
        response_type, failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotDeletionEvents parsed;
    const auto next = read_nonnegative_integer(*body, "next_event_id");
    const auto* entry = find_member(*body, "events");
    const auto* values = entry ? entry->as_array() : nullptr;
    if (body->size() != 10
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_connection(*body, actor, parsed.connection)
        || parsed.connection.owner_user_id != query.owner_user_id || parsed.connection.connection_id != query.connection_id
        || !read_bot_flag(*body, "has_more", parsed.has_more) || !next || *next < query.after_event_id
        || !values || values->size() > query.limit || (parsed.has_more && values->size() != query.limit)) {
        return failed;
    }
    auto previous = query.after_event_id;
    for (const auto& value : *values) {
        const auto* object = value.as_object();
        backend::BusinessBotDeletionEvent event;
        const auto identifier = object ? read_nonnegative_integer(*object, "event_id") : std::nullopt;
        if (!object || object->size() != 4 || !identifier || *identifier <= previous || *identifier > *next
            || !read_bot_text(*object, "conversation_id", event.conversation_id, 128)
            || !valid_business_bot_identifier(event.conversation_id, 128)
            || !read_bot_text(*object, "peer_user_id", event.peer_user_id, 1024)
            || !valid_business_bot_identifier(event.peer_user_id)
            || event.peer_user_id == actor || event.peer_user_id == query.owner_user_id
            || !read_bot_text(*object, "message_id", event.message_id, 256)
            || !valid_business_bot_identifier(event.message_id, 256)) {
            return failed;
        }
        event.event_id = *identifier;
        previous = *identifier;
        parsed.events.push_back(std::move(event));
    }
    if ((parsed.has_more && *next <= query.after_event_id) || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.next_event_id = *next;
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotPhotoChunk ControlPlaneClient::business_bot_photo_chunk(
        const backend::BusinessBotPhotoChunkRequest& request) {
    auto chunk = request_business_bot_attachment_chunk(request, BusinessBotContent::Photo);
    backend::BusinessBotPhotoChunk result;
    static_cast<backend::AckResult&>(result) = std::move(static_cast<backend::AckResult&>(chunk));
    if (!result.ok) {
        return result;
    }
    result.bot_user_id = std::move(chunk.bot_user_id);
    result.connection = std::move(chunk.connection);
    result.conversation_id = std::move(chunk.conversation_id);
    result.peer_user_id = std::move(chunk.peer_user_id);
    result.message_id = std::move(chunk.message_id);
    result.attachment_id = std::move(chunk.attachment_id);
    result.filename = std::move(chunk.filename);
    result.mime_type = std::move(chunk.mime_type);
    result.size_bytes = chunk.size_bytes;
    result.offset_bytes = chunk.offset_bytes;
    result.complete = chunk.complete;
    result.content = std::move(chunk.content);
    return result;
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_file_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::File);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_voice_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::Voice);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_music_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::Music);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_video_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::Video);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_video_note_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::VideoNote);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_animation_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::Animation);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::business_bot_sticker_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request) {
    return request_business_bot_attachment_chunk(request, BusinessBotContent::Sticker);
}

backend::BusinessBotAttachmentChunk ControlPlaneClient::request_business_bot_attachment_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request, BusinessBotContent kind) {
    backend::BusinessBotAttachmentChunk failed;
    const bool files = kind == BusinessBotContent::File;
    const bool voices = kind == BusinessBotContent::Voice;
    const bool music = kind == BusinessBotContent::Music;
    const bool video = kind == BusinessBotContent::Video;
    const bool video_note = kind == BusinessBotContent::VideoNote;
    const bool animation = kind == BusinessBotContent::Animation;
    const bool sticker = kind == BusinessBotContent::Sticker;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512)
        || !valid_business_bot_identifier(request.conversation_id, 512)
        || !valid_business_bot_identifier(request.message_id) || !valid_business_bot_identifier(request.attachment_id)
        || request.pause_revision < 0 || request.pause_revision > 9007199254740991LL
        || request.offset_bytes < 0 || request.offset_bytes > 9007199254740991LL
        || request.limit_bytes == 0 || request.limit_bytes > backend::attachment_chunk_max_bytes) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots(sticker ? "business_bot_sticker_chunk_request" : animation ? "business_bot_animation_chunk_request"
        : video_note ? "business_bot_video_note_chunk_request"
        : video ? "business_bot_video_chunk_request"
        : music ? "business_bot_music_chunk_request"
        : voices ? "business_bot_voice_chunk_request"
        : files ? "business_bot_file_chunk_request" : "business_bot_photo_chunk_request",
        "{\"owner_user_id\":" + quote(request.owner_user_id) + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"conversation_id\":" + quote(request.conversation_id) + ",\"message_id\":" + quote(request.message_id)
            + ",\"attachment_id\":" + quote(request.attachment_id) + ",\"pause_revision\":" + std::to_string(request.pause_revision)
            + ",\"offset_bytes\":" + std::to_string(request.offset_bytes) + ",\"limit_bytes\":" + std::to_string(request.limit_bytes) + '}',
        sticker ? "business_bot_sticker_chunk_response" : animation ? "business_bot_animation_chunk_response" : video_note ? "business_bot_video_note_chunk_response" : video ? "business_bot_video_chunk_response"
            : music ? "business_bot_music_chunk_response" : voices ? "business_bot_voice_chunk_response"
            : files ? "business_bot_file_chunk_response" : "business_bot_photo_chunk_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotAttachmentChunk parsed;
    backend::MessageResult metadata;
    const auto* entry = find_member(*body, sticker ? "sticker" : animation ? "animation" : video_note ? "video_note" : video ? "video" : music ? "music" : voices ? "voice" : files ? "file" : "photo");
    const auto* attachment = entry ? entry->as_object() : nullptr;
    const auto offset = attachment ? read_nonnegative_integer(*attachment, "offset_bytes") : std::nullopt;
    const auto* content_entry = attachment ? find_member(*attachment, "content_b64") : nullptr;
    const auto* encoded = content_entry ? content_entry->as_string() : nullptr;
    if (body->size() != 11 || !attachment || attachment->size() != (files || voices || music || video || video_note || animation || sticker ? 8 : 7)
        || !read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_connection(*body, actor, parsed.connection)
        || parsed.connection.owner_user_id != request.owner_user_id || parsed.connection.connection_id != request.connection_id
        || parsed.connection.pause_revision != request.pause_revision
        || !read_bot_text(*body, "conversation_id", parsed.conversation_id, 512)
        || parsed.conversation_id != request.conversation_id
        || !read_bot_text(*body, "peer_user_id", parsed.peer_user_id, 1024)
        || !valid_business_bot_identifier(parsed.peer_user_id)
        || parsed.peer_user_id == actor || parsed.peer_user_id == request.owner_user_id
        || !read_bot_text(*body, "message_id", parsed.message_id, 1024) || parsed.message_id != request.message_id
        || !(sticker ? read_business_sticker_metadata(*attachment, metadata)
                       : animation ? read_business_animation_metadata(*attachment, metadata)
                    : video_note ? read_business_video_note_metadata(*attachment, metadata)
                    : video ? read_business_video_metadata(*attachment, metadata)
                    : music ? read_business_music_metadata(*attachment, metadata)
                    : voices ? read_business_voice_metadata(*attachment, metadata)
                    : files ? read_business_file_metadata(*attachment, metadata)
                  : read_business_photo_metadata(*attachment, metadata))
        || metadata.attachment_id != request.attachment_id
        || !offset || *offset != request.offset_bytes || *offset > metadata.size_bytes
        || !read_bot_flag(*attachment, "complete", parsed.complete) || !encoded) {
        return failed;
    }
    const auto expected = std::min<long long>(request.limit_bytes, metadata.size_bytes - *offset);
    if (encoded->size() != (static_cast<std::size_t>(expected) + 2) / 3 * 4
        || parsed.complete != (*offset + expected == metadata.size_bytes)) {
        return failed;
    }
    auto content = base64_decode(*encoded);
    if (content.size() != static_cast<std::size_t>(expected) || base64_encode(content) != *encoded
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.attachment_id = std::move(metadata.attachment_id);
    parsed.filename = std::move(metadata.filename);
    parsed.mime_type = std::move(metadata.mime_type);
    parsed.size_bytes = metadata.size_bytes;
    parsed.document_media = std::move(metadata.document_media);
    parsed.offset_bytes = *offset;
    parsed.content = std::move(content);
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotDeletion ControlPlaneClient::business_bot_delete_messages(
        const backend::BusinessBotDeleteRequest& request) {
    return request_business_bot_deletion(request, 8,
        "business_bot_delete_messages_request", "business_bot_delete_messages_response");
}

backend::BusinessBotDeletion ControlPlaneClient::business_bot_delete_received_messages(
        const backend::BusinessBotDeleteRequest& request) {
    return request_business_bot_deletion(request, 16,
        "business_bot_delete_received_messages_request", "business_bot_delete_received_messages_response");
}

backend::BusinessBotDeletion ControlPlaneClient::request_business_bot_deletion(
        const backend::BusinessBotDeleteRequest& request, std::uint32_t permission,
        const std::string& operation, const std::string& response_type) {
    backend::BusinessBotDeletion failed;
    const auto actor = user_id();
    const auto session = session_id();
    const bool valid_key = request.request_id.size() == 32
        && std::all_of(request.request_id.begin(), request.request_id.end(), [](const char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
    const std::set<std::string> expected(request.message_ids.begin(), request.message_ids.end());
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512)
        || !valid_business_bot_identifier(request.conversation_id, 128) || !valid_key
        || request.message_ids.empty() || request.message_ids.size() > 100
        || expected.size() != request.message_ids.size()
        || !std::all_of(request.message_ids.begin(), request.message_ids.end(), [](const std::string& value) {
            return valid_business_bot_identifier(value, 256);
        }) || request.pause_revision < 0 || request.pause_revision > 9007199254740991LL) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots(operation,
        "{\"owner_user_id\":" + quote(request.owner_user_id) + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"conversation_id\":" + quote(request.conversation_id) + ",\"request_id\":" + quote(request.request_id)
            + ",\"message_ids\":" + quote_string_array(request.message_ids)
            + ",\"pause_revision\":" + std::to_string(request.pause_revision) + '}',
        response_type, failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotDeletion parsed;
    const auto* entry = find_member(*body, "deleted_message_ids");
    const auto* values = entry ? entry->as_array() : nullptr;
    if (!read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_connection(*body, actor, parsed.connection)
        || parsed.connection.owner_user_id != request.owner_user_id
        || parsed.connection.connection_id != request.connection_id
        || parsed.connection.pause_revision != request.pause_revision || !(parsed.connection.execution_permissions & permission)
        || !read_bot_text(*body, "conversation_id", parsed.conversation_id, 128)
        || parsed.conversation_id != request.conversation_id
        || !read_bot_text(*body, "request_id", parsed.request_id, 32) || parsed.request_id != request.request_id
        || !read_bot_text(*body, "peer_user_id", parsed.peer_user_id, 1024)
        || !valid_business_bot_identifier(parsed.peer_user_id)
        || parsed.peer_user_id == actor || parsed.peer_user_id == request.owner_user_id
        || !read_bot_flag(*body, "for_everyone", parsed.for_everyone) || !parsed.for_everyone
        || !read_bot_flag(*body, "replayed", parsed.replayed)
        || !values || values->size() != expected.size()) {
        return failed;
    }
    std::set<std::string> actual;
    for (const auto& value : *values) {
        const auto* identifier = value.as_string();
        if (!identifier || !valid_business_bot_identifier(*identifier, 256)
            || !actual.insert(*identifier).second) {
            return failed;
        }
        parsed.deleted_message_ids.push_back(*identifier);
    }
    if (actual != expected || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotRead ControlPlaneClient::business_bot_mark_read(const backend::BusinessBotReadRequest& request) {
    backend::BusinessBotRead failed;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(request.owner_user_id) || request.owner_user_id == actor
        || !valid_business_bot_identifier(request.connection_id, 512)
        || !valid_business_bot_identifier(request.conversation_id, 128)
        || !valid_business_bot_identifier(request.message_id, 256)
        || request.pause_revision < 0 || request.pause_revision > 9007199254740991LL) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots("business_bot_mark_read_request",
        "{\"owner_user_id\":" + quote(request.owner_user_id) + ",\"connection_id\":" + quote(request.connection_id)
            + ",\"conversation_id\":" + quote(request.conversation_id) + ",\"message_id\":" + quote(request.message_id)
            + ",\"pause_revision\":" + std::to_string(request.pause_revision) + '}',
        "business_bot_mark_read_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotRead parsed;
    if (!read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_connection(*body, actor, parsed.connection)
        || parsed.connection.owner_user_id != request.owner_user_id
        || parsed.connection.connection_id != request.connection_id
        || parsed.connection.pause_revision != request.pause_revision || !(parsed.connection.execution_permissions & 4)
        || !read_bot_text(*body, "conversation_id", parsed.conversation_id, 128)
        || parsed.conversation_id != request.conversation_id
        || !read_bot_text(*body, "message_id", parsed.message_id, 256) || parsed.message_id != request.message_id
        || !read_bot_text(*body, "last_read_message_id", parsed.last_read_message_id, 256)
        || !valid_business_bot_identifier(parsed.last_read_message_id, 256)
        || !read_bot_text(*body, "peer_user_id", parsed.peer_user_id, 1024)
        || !valid_business_bot_identifier(parsed.peer_user_id)
        || parsed.peer_user_id == actor || parsed.peer_user_id == request.owner_user_id
        || !read_bot_flag(*body, "changed", parsed.changed)
        || user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotReply ControlPlaneClient::business_bot_reply(const backend::BusinessBotTextReply& reply) {
    backend::BusinessBotReply failed;
    const auto actor = user_id();
    const auto session = session_id();
    if (!valid_business_bot_identifier(reply.owner_user_id) || reply.owner_user_id == actor
        || !valid_business_bot_identifier(reply.connection_id, 512)
        || !valid_business_bot_identifier(reply.conversation_id, 256)
        || !valid_business_bot_identifier(reply.reply_to_message_id, 1024, true)
        || !backend::valid_send_request_id(reply.request_id) || !valid_business_bot_text(reply.text)
        || reply.pause_revision < 0 || reply.pause_revision > 9007199254740991LL) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto body = request_business_bots("business_bot_reply_request",
        "{\"owner_user_id\":" + quote(reply.owner_user_id) + ",\"connection_id\":" + quote(reply.connection_id)
            + ",\"conversation_id\":" + quote(reply.conversation_id) + ",\"request_id\":" + quote(reply.request_id)
            + ",\"pause_revision\":" + std::to_string(reply.pause_revision) + ",\"text\":" + quote(reply.text)
            + ",\"reply_to_message_id\":" + quote(reply.reply_to_message_id) + '}', "business_bot_reply_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotReply parsed;
    const auto* entry = find_member(*body, "message");
    if (!read_bot_text(*body, "bot_user_id", parsed.bot_user_id, 1024) || parsed.bot_user_id != actor
        || !read_bot_connection(*body, actor, parsed.connection)
        || parsed.connection.owner_user_id != reply.owner_user_id || parsed.connection.connection_id != reply.connection_id
        || parsed.connection.pause_revision != reply.pause_revision || !(parsed.connection.execution_permissions & 2)
        || !read_bot_text(*body, "conversation_id", parsed.conversation_id, 256) || parsed.conversation_id != reply.conversation_id
        || !read_bot_text(*body, "request_id", parsed.request_id, 128) || parsed.request_id != reply.request_id
        || !read_bot_text(*body, "message_id", parsed.message_id, 1024)
        || !read_bot_text(*body, "peer_user_id", parsed.peer_user_id, 1024)
        || parsed.peer_user_id == actor || parsed.peer_user_id == reply.owner_user_id
        || !read_bot_flag(*body, "replayed", parsed.replayed) || !entry) {
        return failed;
    }
    if (const auto* object = entry->as_object()) {
        backend::MessageResult message;
        if (parsed.replayed || !read_business_text_message(*object, message)
            || message.sender_user_id != reply.owner_user_id || message.message_id != parsed.message_id
            || message.text != reply.text || message.reply_to_message_id != reply.reply_to_message_id
            || !message.business_bot || message.business_bot->id != actor) {
            return failed;
        }
        message.conversation_id = reply.conversation_id;
        parsed.message = std::move(message);
    } else if (!std::holds_alternative<std::nullptr_t>(entry->storage) || !parsed.replayed) {
        return failed;
    }
    if (user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

backend::BusinessBotLookup ControlPlaneClient::lookup_business_bots(const std::string& query) {
    backend::BusinessBotLookup failed;
    if (!valid_bot_query(query)) {
        failed.error_code = "invalid_input_payload";
        return failed;
    }
    const auto actor = user_id();
    const auto session = session_id();
    const auto body = request_business_bots("business_bots_lookup_request", "{\"query\":" + quote(query) + '}',
        "business_bots_lookup_response", failed);
    if (!body) {
        return failed;
    }
    backend::BusinessBotLookup parsed;
    const auto state = string_or_empty(*body, "state");
    const auto* entry = find_member(*body, "bots");
    const auto* bots = entry ? entry->as_array() : nullptr;
    if (!read_bot_text(*body, "user_id", parsed.user_id, 1024) || parsed.user_id != actor
        || !read_bot_text(*body, "query", parsed.query, 64, true) || parsed.query != query
        || !bots || bots->size() > 3 || (query.empty() ? state != "empty" : state != "ready" && state != "unsupported")
        || (state != "ready" && !bots->empty())) {
        return failed;
    }
    parsed.state = state == "empty" ? backend::BusinessBotLookupState::Empty
        : state == "unsupported" ? backend::BusinessBotLookupState::Unsupported : backend::BusinessBotLookupState::Ready;
    std::set<std::string> seen;
    for (const auto& value : *bots) {
        const auto* object = value.as_object();
        backend::BusinessBotIdentity identity;
        if (!object || !read_bot_identity(*object, identity) || !identity.supports_business
            || identity.id == actor || !seen.insert(identity.id).second) {
            return failed;
        }
        parsed.bots.push_back(std::move(identity));
    }
    if (user_id() != actor || session_id() != session) {
        return failed;
    }
    parsed.ok = true;
    return parsed;
}

static backend::BusinessIntroFields read_business_intro(const JsonObject& body) {
    return {extract_string(body, "title"), extract_string(body, "description"), extract_string(body, "greeting_icon")};
}

backend::BusinessIntro ControlPlaneClient::business_intro(const std::optional<backend::BusinessIntroUpdate>& update) {
    const auto payload = update ? "{\"revision\":" + std::to_string(update->revision)
        + ",\"title\":" + quote(update->title) + ",\"description\":" + quote(update->description)
        + ",\"greeting_icon\":" + quote(update->greeting_icon) + '}' : "{}";
    backend::BusinessIntro result;
    const auto body = parse_domain_response(send_and_wait(update ? "business_intro_update_request" : "business_intro_get_request",
        payload), "business_intro_response", result);
    if (!body) return result;
    static_cast<backend::BusinessIntroFields&>(result.page) = read_business_intro(*body);
    result.page.revision = extract_number(*body, "revision");
    result.premium = extract_bool(*body, "premium");
    const auto* icons = find_member(*body, "greeting_icons");
    if (!icons || !icons->is_array()) return result;
    for (const auto& value : *icons->as_array()) {
        if (const auto* icon = value.as_string()) result.greeting_icons.push_back(*icon);
    }
    result.ok = true;
    return result;
}

static backend::BusinessLocationFields read_business_location(const JsonObject& body) {
    backend::BusinessLocationFields location;
    location.address = extract_string(body, "address");
    const auto* latitude = find_member(body, "latitude_e6");
    const auto* longitude = find_member(body, "longitude_e6");
    const auto* lat = latitude ? std::get_if<double>(&latitude->storage) : nullptr;
    const auto* lon = longitude ? std::get_if<double>(&longitude->storage) : nullptr;
    if (lat && lon && *lat >= -90'000'000 && *lat <= 90'000'000 && *lon >= -180'000'000 && *lon <= 180'000'000
        && int(*lat) == *lat && int(*lon) == *lon) {
        location.latitude_e6 = int(*lat);
        location.longitude_e6 = int(*lon);
    }
    return location;
}

backend::BusinessLocation ControlPlaneClient::business_location(const std::optional<backend::BusinessLocationUpdate>& update) {
    const auto payload = update ? "{\"revision\":" + std::to_string(update->revision)
        + ",\"address\":" + quote(update->address)
        + ",\"latitude_e6\":" + (update->latitude_e6 ? std::to_string(*update->latitude_e6) : "null")
        + ",\"longitude_e6\":" + (update->longitude_e6 ? std::to_string(*update->longitude_e6) : "null") + '}' : "{}";
    backend::BusinessLocation result;
    const auto body = parse_domain_response(send_and_wait(update ? "business_location_update_request" : "business_location_get_request",
        payload), "business_location_response", result);
    if (!body) return result;
    static_cast<backend::BusinessLocationFields&>(result.location) = read_business_location(*body);
    result.location.revision = extract_number(*body, "revision");
    result.premium = extract_bool(*body, "premium");
    result.ok = true;
    return result;
}

static std::optional<backend::BirthdayDate> read_birthday(const JsonObject& body, std::string_view field) {
    const auto* value = find_member(body, field);
    if (!value || !value->is_object()) return std::nullopt;
    const auto& date = *value->as_object();
    const auto day = extract_number(date, "day"), month = extract_number(date, "month"), year = extract_number(date, "year");
    if (day < 1 || day > 31 || month < 1 || month > 12 || year < 0 || year > 9999) return std::nullopt;
    return backend::BirthdayDate{int(day), int(month), int(year)};
}

backend::BirthdaySettings ControlPlaneClient::birthday(const std::optional<backend::BirthdayUpdate>& update) {
    std::string payload = "{";
    if (update) {
        payload += "\"revision\":" + std::to_string(update->revision);
        if (update->date) {
            const auto& date = *update->date;
            payload += ",\"date\":{";
            if (date.day || date.month || date.year) payload += "\"day\":" + std::to_string(date.day)
                + ",\"month\":" + std::to_string(date.month) + ",\"year\":" + std::to_string(date.year);
            payload += '}';
        }
        if (update->privacy) {
            const auto& rule = *update->privacy;
            payload += ",\"privacy\":{\"audience\":" + quote(rule.audience)
                + ",\"always\":" + quote_string_array(rule.exceptions.always_allow_user_ids)
                + ",\"never\":" + quote_string_array(rule.exceptions.never_allow_user_ids) + '}';
        }
    }
    backend::BirthdaySettings result;
    const auto body = parse_domain_response(send_and_wait(update ? "birthday_update_request" : "birthday_get_request",
        payload + '}'), "birthday_response", result);
    if (!body) return result;
    result.revision = extract_number(*body, "revision");
    result.date = read_birthday(*body, "date");
    result.privacy.audience = extract_string(*body, "audience");
    if (result.privacy.audience != "contacts" && result.privacy.audience != "everybody" && result.privacy.audience != "nobody")
        return result;
    auto& exceptions = result.privacy.exceptions;
    for (const auto& [key, output] : {std::pair{"always", &exceptions.always_allow_user_ids},
                                     std::pair{"never", &exceptions.never_allow_user_ids}}) {
        const auto* users = find_member(*body, key);
        if (!users || !users->is_array()) return result;
        for (const auto& entry : *users->as_array()) {
            const auto* user = entry.as_string();
            if (!user || user->empty()) return result;
            output->push_back(*user);
        }
    }
    result.ok = true;
    return result;
}

backend::BusinessTimezones ControlPlaneClient::business_timezones() {
    backend::BusinessTimezones result;
    const auto body = parse_domain_response(send_and_wait("business_timezones_request", "{}"), "business_timezones_response", result);
    if (!body) return result;
    const auto* timezones = find_member(*body, "timezones");
    if (!timezones || !timezones->is_array()) return result;
    for (const auto& value : *timezones->as_array()) {
        const auto* item = value.as_object();
        if (!item) return result;
        auto id = extract_string(*item, "id"), name = extract_string(*item, "name");
        const auto offset = extract_number(*item, "utc_offset");
        if (id.empty() || name.empty() || offset < -50400 || offset > 50400) return result;
        result.timezones.push_back({std::move(id), std::move(name), int(offset)});
    }
    result.ok = !result.timezones.empty();
    return result;
}

static void read_peer_business_hours(const JsonObject& body, backend::PeerBusinessHours& result) {
    result.available = extract_bool(body, "available");
    if (result.available) {
        result.open_now = extract_bool(body, "open_now");
        result.timezone = extract_string(body, "timezone");
        if (result.timezone.empty() || !read_business_week(body, result.week)) return;
    }
    result.ok = true;
}

backend::PeerBusinessHours ControlPlaneClient::peer_business_hours(const std::string& conversation_id) {
    backend::PeerBusinessHours result;
    const auto body = parse_domain_response(
        send_and_wait("peer_business_hours_request", "{\"conversation_id\":" + quote(conversation_id) + '}'),
        "peer_business_hours_response", result);
    if (body) read_peer_business_hours(*body, result);
    return result;
}

static std::optional<backend::PersonalChannel> read_personal_channel(const JsonObject& body);
static bool domain_nonnegative_integer(const JsonObject& body, std::string_view key, long long& result);
static bool read_status_document(const JsonObject& body, std::optional<media::StickerItem>& document,
    std::optional<media::OwnedEmojiStatusCollectible>* collectible = nullptr);

backend::PeerProfileDetails ControlPlaneClient::peer_profile_details(const std::string& conversation_id) {
    backend::PeerProfileDetails result;
    const auto body = parse_domain_response(
        send_and_wait("peer_profile_details_request", "{\"conversation_id\":" + quote(conversation_id) + '}'),
        "peer_profile_details_response", result);
    if (!body) return result;
    const auto* hours = find_member(*body, "business_hours");
    const auto* emoji = find_member(*body, "emoji_status");
    if (!hours || !hours->is_object() || !emoji || !emoji->is_object()) return result;
    if (const auto* username = find_member(*body, "username")) {
        const auto* value = username->as_string();
        if (!value || value->size() > 32 || std::any_of(value->begin(), value->end(), [](unsigned char byte) {
                return !((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')
                    || (byte >= '0' && byte <= '9') || byte == '_' || byte == '.' || byte == '-');
            })) {
            result.ok = false;
            result.error_code = "bad_response";
            return result;
        }
        result.username = *value;
    }
    read_peer_business_hours(*hours->as_object(), result.business_hours);
    result.emoji_status = extract_string(*emoji->as_object(), "text");
    result.emoji_expires_at_ms = extract_number(*emoji->as_object(), "expires_at_ms");
    if (!read_status_document(*emoji->as_object(), result.emoji_document, &result.emoji_collectible)) {
        result.ok = false;
        result.error_code = "bad_response";
        result.error_message = "The emoji status could not be read.";
        return result;
    }
    if (const auto* entry = find_member(*body, "business_intro"); entry && entry->is_object())
        result.business_intro = read_business_intro(*entry->as_object());
    if (const auto* entry = find_member(*body, "business_location"); entry && entry->is_object())
        result.business_location = read_business_location(*entry->as_object());
    result.birthday = read_birthday(*body, "birthday");
    result.avatar_attachment_id = extract_string(*body, "avatar_attachment_id");
    result.bio = extract_string(*body, "bio");
    if (const auto* entry = find_member(*body, "personal_channel")) {
        if (const auto* channel = entry->as_object()) {
            result.personal_channel = read_personal_channel(*channel);
            if (!result.personal_channel) {
                result.error_code = "bad_response";
                return result;
            }
        } else if (!std::holds_alternative<std::nullptr_t>(entry->storage)) {
            result.error_code = "bad_response";
            return result;
        }
    }
    result.ok = result.business_hours.ok;
    return result;
}

backend::QuickReplies ControlPlaneClient::list_quick_replies() {
    backend::QuickReplies result;
    const auto body = parse_domain_response(send_and_wait("quick_replies_list_request", "{}"), "quick_replies_list_response", result);
    if (!body) return result;
    const auto* shortcuts = find_member(*body, "shortcuts");
    if (!shortcuts || !shortcuts->is_array()) return result;
    for (const auto& value : *shortcuts->as_array()) {
        const auto* shortcut = value.as_object();
        if (!shortcut) return result;
        auto id = extract_string(*shortcut, "id");
        auto name = extract_string(*shortcut, "name");
        const auto count = extract_number(*shortcut, "count");
        if (id.empty() || name.empty() || count < 1 || count > 20) return result;
        result.shortcuts.push_back({std::move(id), std::move(name), int(count)});
    }
    result.premium = extract_bool(*body, "premium");
    result.ok = true;
    return result;
}

static std::optional<media::StickerItem> read_sticker_item(const JsonObject& body);
static std::optional<media::GifItem> read_gif_item(const JsonObject& body);

static std::optional<media::AttachmentItem> read_attachment_item(const JsonObject& body) {
    const auto size = read_nonnegative_integer(body, "size_bytes");
    if (!size) {
        return {};
    }
    media::AttachmentItem item;
    item.id = extract_string(body, "id");
    item.attachment_id = extract_string(body, "attachment_id");
    item.filename = extract_string(body, "filename");
    item.mime_type = extract_string(body, "mime_type");
    item.sha256 = extract_string(body, "sha256");
    item.size_bytes = *size;
    return media::valid_attachment_item(item, backend::attachment_upload_max_bytes) ? std::optional(item) : std::nullopt;
}

static std::optional<media::PhotoItem> read_photo_item(const JsonObject& body) {
    const auto metadata = read_attachment_item(body);
    const auto width = read_nonnegative_integer(body, "width");
    const auto height = read_nonnegative_integer(body, "height");
    if (!metadata || !width || !height || *width > media::photo_max_side || *height > media::photo_max_side) {
        return {};
    }
    media::PhotoItem item;
    item.id = metadata->id;
    item.attachment_id = metadata->attachment_id;
    item.filename = metadata->filename;
    item.mime_type = metadata->mime_type;
    item.sha256 = metadata->sha256;
    item.size_bytes = metadata->size_bytes;
    item.width = static_cast<int>(*width);
    item.height = static_cast<int>(*height);
    return media::valid_photo_item(item) ? std::optional(item) : std::nullopt;
}

static std::string quick_reply_fields(const std::string& id, const backend::QuickReplyUpdate* update) {
    std::string payload = "\"id\":" + quote(id);
    if (update) {
        const char* operation = "";
        switch (update->operation) {
        case backend::QuickReplyOperation::Create: operation = "create"; break;
        case backend::QuickReplyOperation::Append: operation = "append"; break;
        case backend::QuickReplyOperation::Edit: operation = "edit"; break;
        case backend::QuickReplyOperation::Remove: operation = "remove"; break;
        case backend::QuickReplyOperation::RemoveMany: operation = "remove_many"; break;
        case backend::QuickReplyOperation::Rename: operation = "rename"; break;
        case backend::QuickReplyOperation::Delete: operation = "delete"; break;
        }
        std::ostringstream formatting;
        write_text_formatting(formatting, update->formatting, [](auto& out, const auto& value) { out << quote(value); });
        payload += ",\"operation\":" + quote(operation) + ",\"revision\":" + std::to_string(update->revision)
            + ",\"name\":" + quote(update->name) + ",\"message_id\":" + quote(update->message_id)
            + ",\"message_ids\":" + quote_string_array(update->message_ids) + ",\"text\":" + quote(update->text)
            + ",\"formatting\":" + formatting.str() + ",\"sticker_id\":" + quote(update->sticker_id)
            + ",\"gif_id\":" + quote(update->gif_id) + ",\"photo_id\":" + quote(update->photo_id)
            + ",\"file_id\":" + quote(update->file_id) + ",\"voice_id\":" + quote(update->voice_id)
            + ",\"video_note_id\":" + quote(update->video_note_id);
    }
    return payload;
}

static backend::QuickReply read_quick_reply(const JsonObject& body, const std::string& id) {
    backend::QuickReply result;
    result.error_code = "bad_response";
    result.error_message = "Invalid shortcut response.";
    result.id = extract_string(body, "id");
    result.name = extract_string(body, "name");
    const auto revision = read_nonnegative_integer(body, "revision");
    result.revision = revision.value_or(0);
    result.premium = extract_bool(body, "premium");
    result.deleted = extract_bool(body, "deleted");
    const auto* messages = find_member(body, "messages");
    if (result.id != id || result.name.empty() || result.revision < 2 || !messages || !messages->is_array()
        || messages->as_array()->size() > 20) return result;
    for (const auto& value : *messages->as_array()) {
        const auto* item = value.as_object();
        if (!item) return result;
        auto message_id = extract_string(*item, "id");
        auto message_text = extract_string(*item, "text");
        const auto* text_value = find_member(*item, "text");
        if (!text_value || !std::holds_alternative<std::string>(text_value->storage)) {
            return result;
        }
        std::optional<media::StickerItem> sticker;
        if (const auto* sticker_value = find_member(*item, "sticker")) {
            const auto* descriptor = sticker_value->as_object();
            if (!descriptor || !(sticker = read_sticker_item(*descriptor)) || !message_text.empty()) {
                return result;
            }
        }
        std::optional<media::GifItem> gif;
        if (const auto* gif_value = find_member(*item, "gif")) {
            const auto* descriptor = gif_value->as_object();
            if (!descriptor || !(gif = read_gif_item(*descriptor)) || sticker
                || !text_value || !std::holds_alternative<std::string>(text_value->storage)) {
                return result;
            }
        }
        std::optional<media::PhotoItem> photo;
        if (const auto* photo_value = find_member(*item, "photo")) {
            const auto* descriptor = photo_value->as_object();
            if (!descriptor || !(photo = read_photo_item(*descriptor)) || sticker || gif) {
                return result;
            }
        }
        std::optional<media::AttachmentItem> file;
        if (const auto* file_value = find_member(*item, "file")) {
            const auto* descriptor = file_value->as_object();
            const auto document = descriptor ? read_document_media(*descriptor) : std::nullopt;
            if (!descriptor || !(file = read_attachment_item(*descriptor)) || sticker || gif || photo
                || !document || document->kind != media::DocumentMediaKind::File
                || !media::valid_document_media_for_mime(*document, file->mime_type)) {
                return result;
            }
        }
        std::optional<media::VoiceItem> voice;
        if (const auto* voice_value = find_member(*item, "voice")) {
            const auto* descriptor = voice_value->as_object();
            const auto metadata = descriptor ? read_attachment_item(*descriptor) : std::nullopt;
            const auto document = descriptor ? read_document_media(*descriptor) : std::nullopt;
            const auto* format_value = find_member(*item, "formatting");
            const auto* format = format_value ? format_value->as_object() : nullptr;
            const auto* spans = format ? find_member(*format, "spans") : nullptr;
            const auto* blocks = format ? find_member(*format, "blocks") : nullptr;
            if (!metadata || !document || document->kind != media::DocumentMediaKind::Voice
                || !media::valid_document_media_for_mime(*document, metadata->mime_type)
                || sticker || gif || photo || file || !message_text.empty()
                || !spans || !spans->is_array() || !spans->as_array()->empty()
                || !blocks || !blocks->is_array() || !blocks->as_array()->empty()) {
                return result;
            }
            voice = media::VoiceItem{*metadata, document->duration_ms};
            if (!media::valid_voice_item(*voice, backend::attachment_upload_max_bytes)) {
                return result;
            }
        }
        std::optional<media::VideoNoteItem> video_note;
        if (const auto* video_value = find_member(*item, "video_note")) {
            const auto* descriptor = video_value->as_object();
            const auto metadata = descriptor ? read_attachment_item(*descriptor) : std::nullopt;
            const auto document = descriptor ? read_document_media(*descriptor) : std::nullopt;
            const auto* format_value = find_member(*item, "formatting");
            const auto* format = format_value ? format_value->as_object() : nullptr;
            const auto* spans = format ? find_member(*format, "spans") : nullptr;
            const auto* blocks = format ? find_member(*format, "blocks") : nullptr;
            if (!metadata || !document || document->kind != media::DocumentMediaKind::VideoNote
                || !media::valid_document_media_for_mime(*document, metadata->mime_type)
                || sticker || gif || photo || file || voice || !message_text.empty()
                || !spans || !spans->is_array() || !spans->as_array()->empty()
                || !blocks || !blocks->is_array() || !blocks->as_array()->empty()) {
                return result;
            }
            video_note = media::VideoNoteItem{*metadata, document->width, document->height, document->duration_ms};
            if (!media::valid_video_note_item(*video_note, media::video_note_max_bytes)) {
                return result;
            }
        }
        if (message_id.empty() || (message_text.empty() && !sticker && !gif && !photo && !file && !voice && !video_note)
            || std::any_of(result.messages.begin(), result.messages.end(),
                [&](const auto& previous) { return previous.id == message_id; })) {
            return result;
        }
        std::string grouped_id;
        if (!read_grouped_id(*item, grouped_id) || (!grouped_id.empty() && !photo)) {
            return result;
        }
        result.messages.push_back({std::move(message_id), std::move(message_text), read_text_formatting(*item),
            std::move(sticker), std::move(gif), std::move(photo), std::move(file), std::move(voice), std::move(video_note), std::move(grouped_id)});
    }
    if (!media::valid_media_groups(result.messages, [](const auto& message) {
            return message.photo.has_value();
        })) {
        return result;
    }
    result.ok = true;
    result.error_code.clear();
    result.error_message.clear();
    return result;
}

backend::QuickReply ControlPlaneClient::quick_reply(
    const std::string& id, const std::optional<backend::QuickReplyUpdate>& update) {
    const auto frozen_id = id;
    const auto actor = user_id_;
    const auto session = session_id_;
    const bool append = update && (update->operation == backend::QuickReplyOperation::Create
        || update->operation == backend::QuickReplyOperation::Append);
    const auto current_account = [&] {
        return !actor.empty() && !session.empty() && user_id_ == actor && session_id_ == session;
    };
    const auto parse_reply = [&](const std::optional<std::string>& response) {
        backend::QuickReply result;
        const auto body = parse_domain_response(response, "quick_reply_response", result);
        return body ? read_quick_reply(*body, frozen_id) : result;
    };
    const auto payload = "{" + quick_reply_fields(frozen_id, update ? &*update : nullptr) + '}';
    std::string correlation;
    const auto response = send_and_wait(
        update ? "quick_reply_update_request" : "quick_reply_get_request", payload, &correlation);
    if (!response && append && current_account()) {
        // The ordered read gives the original response a chance to arrive. Only
        // that response proves this append committed; current contents do not.
        const auto current = quick_reply(frozen_id);
        const auto original = tcp_.wait_for(net::TcpLineClient::match_correlation_id(correlation), 0);
        if (current_account() && original) {
            const auto committed = parse_reply(original);
            if (!committed.ok) {
                return committed;
            }
            if (current.ok && !current.deleted && current.revision >= committed.revision) {
                return current;
            }
        }
    }
    return parse_reply(response);
}

backend::QuickReplyPhotoUploadResult ControlPlaneClient::upload_quick_reply_photo(
    const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
    const std::string& content, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    auto uploaded = upload_quick_reply_media("photo", id, update, filename, "image/png", content,
                                             request_id, std::move(progress), chunk_size);
    backend::QuickReplyPhotoUploadResult result;
    static_cast<backend::QuickReply&>(result) = std::move(static_cast<backend::QuickReply&>(uploaded));
    result.upload_request_id = std::move(uploaded.upload_request_id);
    result.uploaded_photo_id = std::move(uploaded.uploaded_media_id);
    result.replayed = uploaded.replayed;
    return result;
}

backend::QuickReplyPhotoBatchUploadResult ControlPlaneClient::upload_quick_reply_photos(
    const std::string& id, const backend::QuickReplyUpdate& update,
    const std::vector<backend::QuickReplyPhotoUploadPart>& photos, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return upload_quick_reply_photo_batch(false, id, update, photos, request_id,
        std::move(progress), chunk_size);
}

backend::QuickReplyPhotoBatchUploadResult ControlPlaneClient::upload_quick_reply_photo_album(
    const std::string& id, const backend::QuickReplyUpdate& update,
    const std::vector<backend::QuickReplyPhotoUploadPart>& photos, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return upload_quick_reply_photo_batch(true, id, update, photos, request_id,
        std::move(progress), chunk_size);
}

backend::QuickReplyPhotoBatchUploadResult ControlPlaneClient::upload_quick_reply_photo_batch(
    bool grouped, const std::string& id, const backend::QuickReplyUpdate& update,
    const std::vector<backend::QuickReplyPhotoUploadPart>& photos, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    backend::QuickReplyPhotoBatchUploadResult result;
    if (photos.size() < 2 || photos.size() > 20 || id.empty() || id.size() > 64
        || id.find('\0') != std::string::npos || !backend::valid_send_request_id(request_id)
        || update.revision < 1 || update.revision > 9007199254740991LL
        || (update.operation != backend::QuickReplyOperation::Create
            && update.operation != backend::QuickReplyOperation::Append)
        || !update.message_id.empty() || !update.message_ids.empty() || !update.text.empty()
        || !update.formatting.empty() || !update.sticker_id.empty() || !update.gif_id.empty()
        || !update.photo_id.empty() || !update.file_id.empty() || !update.voice_id.empty()
        || !update.video_note_id.empty()) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    std::size_t total = 0;
    for (const auto& photo : photos) {
        if (photo.content.empty() || photo.content.size() > static_cast<std::size_t>(media::photo_max_bytes)
            || photo.content.size() > backend::attachment_upload_max_bytes - total
            || photo.filename.empty() || photo.filename.find('\0') != std::string::npos
            || photo.filename.find_first_of("/\\") != std::string::npos) {
            result.error_code = "invalid_input_payload";
            return result;
        }
        total += photo.content.size();
    }
    const auto frozen_id = id;
    const auto frozen_key = request_id;
    const auto frozen_revision = update.revision;
    const bool creating = update.operation == backend::QuickReplyOperation::Create;
    struct ExpectedPhoto {
        std::string filename;
        std::size_t size_bytes;
        std::string text;
        std::string formatting;
    };
    const auto formatting_json = [](const backend::TextFormatting& formatting) {
        std::ostringstream stream;
        write_text_formatting(stream, formatting,
            [](auto& out, const auto& value) { out << quote(value); });
        return stream.str();
    };
    std::vector<ExpectedPhoto> expected;
    std::string content;
    content.reserve(total);
    std::string manifest = "[";
    for (const auto& photo : photos) {
        if (!expected.empty()) {
            manifest += ',';
        }
        auto formatting = formatting_json(photo.formatting);
        manifest += "{\"filename\":" + quote(photo.filename) + ",\"mime_type\":\"image/png\""
            + ",\"size_bytes\":" + std::to_string(photo.content.size())
            + ",\"text\":" + quote(photo.text) + ",\"formatting\":" + formatting + '}';
        expected.push_back({photo.filename, photo.content.size(), photo.text, std::move(formatting)});
        content += photo.content;
    }
    manifest += ']';
    // All payload bytes and acknowledgement expectations precede progress callbacks.
    ChunkedUploadRequest request;
    request.init_type = grouped ? "quick_reply_photo_album_upload_init_request"
        : "quick_reply_photo_batch_upload_init_request";
    request.init_payload = "{" + quick_reply_fields(frozen_id, &update)
        + ",\"files\":" + manifest + ",\"request_id\":" + quote(frozen_key) + '}';
    request.complete_type = grouped ? "quick_reply_photo_album_upload_complete_request"
        : "quick_reply_photo_batch_upload_complete_request";
    request.request_id = frozen_key;
    request.expected_actor = user_id_;
    request.expected_session = session_id_;
    request.require_binding = true;
    const auto response = upload_content(request, content, std::move(progress), chunk_size, result);
    if (!response) {
        if (grouped && result.error_code == "unknown"
                && result.error_message == "'quick_reply_photo_album_upload_init_request' is not a valid MessageType") {
            result.error_code = "unsupported_provider";
            result.error_message = "Saving template photo albums is unavailable for this account service.";
        }
        return result;
    }
    const auto body = parse_domain_response(response, "quick_reply_response", result);
    if (!body) {
        return result;
    }
    static_cast<backend::QuickReply&>(result) = read_quick_reply(*body, frozen_id);
    if (!result.ok) {
        result.messages.clear();
        return result;
    }
    const auto invalid = [&] {
        result.ok = false;
        result.error_code = "bad_response";
        result.error_message = "The photo acknowledgement does not match the original save.";
        result.messages.clear();
        result.upload_request_id.clear();
        result.uploaded_photo_ids.clear();
        result.uploaded_group_ids.clear();
        result.replayed = false;
        return result;
    };
    const auto* raw_messages = find_member(*body, "messages");
    for (std::size_t index = 0; index < result.messages.size(); ++index) {
        const auto* message = (*raw_messages->as_array())[index].as_object();
        const auto* value = find_member(*message, "formatting");
        const auto* formatting = value ? value->as_object() : nullptr;
        const auto* spans = formatting ? find_member(*formatting, "spans") : nullptr;
        const auto* blocks = formatting ? find_member(*formatting, "blocks") : nullptr;
        if (!spans || !spans->is_array() || !blocks || !blocks->is_array()
            || spans->as_array()->size() != result.messages[index].formatting.spans.size()
            || blocks->as_array()->size() != result.messages[index].formatting.blocks.size()) {
            return invalid();
        }
    }
    const auto* replayed = find_member(*body, "replayed");
    const auto* premium = find_member(*body, "premium");
    const auto* deleted = find_member(*body, "deleted");
    const auto* ids = find_member(*body, "uploaded_photo_ids");
    result.upload_request_id = extract_string(*body, "upload_request_id");
    if (result.upload_request_id != frozen_key || !replayed
        || !std::holds_alternative<bool>(replayed->storage) || !premium
        || !std::holds_alternative<bool>(premium->storage) || !deleted
        || !std::holds_alternative<bool>(deleted->storage) || result.deleted || result.messages.empty()
        || !ids || !ids->is_array() || ids->as_array()->size() != expected.size()
        || find_member(*body, "uploaded_photo_id") || find_member(*body, "uploaded_file_id")
        || find_member(*body, "uploaded_voice_id") || find_member(*body, "uploaded_video_note_id")) {
        return invalid();
    }
    result.replayed = extract_bool(*body, "replayed");
    for (const auto& value : *ids->as_array()) {
        const auto* identifier = std::get_if<std::string>(&value.storage);
        constexpr std::string_view prefix = "quick_reply_media_";
        if (!identifier || !identifier->starts_with(prefix) || identifier->size() != prefix.size() + 32
            || !std::all_of(identifier->begin() + prefix.size(), identifier->end(), [](char byte) {
                return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f');
            }) || std::find(result.uploaded_photo_ids.begin(), result.uploaded_photo_ids.end(), *identifier)
                != result.uploaded_photo_ids.end()) {
            return invalid();
        }
        result.uploaded_photo_ids.push_back(*identifier);
    }
    if (grouped) {
        const auto* groups = find_member(*body, "uploaded_group_ids");
        const auto expected_groups = expected.size() / media::media_group_max_items
            + (expected.size() % media::media_group_max_items >= 2 ? 1 : 0);
        if (!groups || !groups->is_array() || groups->as_array()->size() != expected_groups) {
            return invalid();
        }
        for (const auto& value : *groups->as_array()) {
            const auto* identifier = value.as_string();
            if (!identifier || identifier->empty() || !media::valid_media_group_id(*identifier)
                || std::find(result.uploaded_group_ids.begin(), result.uploaded_group_ids.end(), *identifier)
                    != result.uploaded_group_ids.end()) {
                return invalid();
            }
            result.uploaded_group_ids.push_back(*identifier);
        }
    } else if (find_member(*body, "uploaded_group_ids")) {
        return invalid();
    }
    if (!result.replayed) {
        if (!result.premium || result.revision != frozen_revision + 1
            || result.messages.size() < expected.size()
            || (creating && result.messages.size() != expected.size())) {
            return invalid();
        }
        const auto offset = result.messages.size() - expected.size();
        for (std::size_t index = 0; index < expected.size(); ++index) {
            const auto& message = result.messages[offset + index];
            const auto& photo = expected[index];
            const bool single_tail = expected.size() % media::media_group_max_items == 1
                && index + 1 == expected.size();
            const auto expected_group = grouped && !single_tail
                ? result.uploaded_group_ids[index / media::media_group_max_items] : std::string{};
            if (message.grouped_id != expected_group
                || (!expected_group.empty() && std::any_of(result.messages.begin(),
                    result.messages.begin() + offset, [&](const auto& previous) {
                        return previous.grouped_id == expected_group;
                    }))) {
                return invalid();
            }
            if (!message.photo || message.photo->id != result.uploaded_photo_ids[index]
                || message.photo->attachment_id != result.uploaded_photo_ids[index]
                || message.photo->filename != photo.filename || message.photo->mime_type != "image/png"
                || message.photo->size_bytes != static_cast<long long>(photo.size_bytes)
                || message.text != photo.text || formatting_json(message.formatting) != photo.formatting
                || std::count_if(result.messages.begin(), result.messages.end(), [&](const auto& item) {
                    return item.photo && item.photo->id == message.photo->id;
                }) != 1) {
                return invalid();
            }
        }
    }
    return result;
}

backend::QuickReplyMediaUploadResult ControlPlaneClient::upload_quick_reply_file(
    const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
    const std::string& mime_type, const std::string& content, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return upload_quick_reply_media("file", id, update, filename, mime_type, content,
                                    request_id, std::move(progress), chunk_size);
}

backend::QuickReplyMediaUploadResult ControlPlaneClient::upload_quick_reply_voice(
    const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
    const std::string& content, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return upload_quick_reply_media("voice", id, update, filename, "audio/wav", content,
        request_id, std::move(progress), chunk_size);
}

backend::QuickReplyMediaUploadResult ControlPlaneClient::upload_quick_reply_video_note(
    const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
    const std::string& content, const std::string& request_id,
    ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return upload_quick_reply_media("video_note", id, update, filename, "video/mp4", content,
        request_id, std::move(progress), chunk_size);
}

backend::QuickReplyMediaUploadResult ControlPlaneClient::upload_quick_reply_media(
    const std::string& kind, const std::string& id, const backend::QuickReplyUpdate& update,
    const std::string& filename, const std::string& mime_type, const std::string& content,
    const std::string& request_id, ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    backend::QuickReplyMediaUploadResult result;
    const auto maximum_size = kind == "photo" ? static_cast<std::size_t>(media::photo_max_bytes)
        : kind == "video_note" ? static_cast<std::size_t>(media::video_note_max_bytes)
        : backend::attachment_upload_max_bytes;
    if ((kind != "photo" && kind != "file" && kind != "voice" && kind != "video_note")
        || request_id.empty() || !backend::valid_send_request_id(request_id)
        || update.revision < 1 || update.revision > 9007199254740991LL
        || content.empty() || content.size() > maximum_size
        || filename.empty() || filename.find('\0') != std::string::npos
        || filename.find_first_of("/\\") != std::string::npos
        || (update.operation != backend::QuickReplyOperation::Create
            && update.operation != backend::QuickReplyOperation::Append)
        || mime_type.empty() || mime_type.size() > 255 || mime_type.find('\0') != std::string::npos
        || !update.sticker_id.empty() || !update.gif_id.empty() || !update.photo_id.empty()
        || !update.file_id.empty() || !update.voice_id.empty() || !update.video_note_id.empty()
        || ((kind == "voice" || kind == "video_note") && (!update.text.empty() || !update.formatting.spans.empty()
            || !update.formatting.blocks.empty()))) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    // Progress callbacks may edit the caller's state. Freeze the operation before invoking any callback.
    const auto frozen_content = content;
    const auto frozen_id = id;
    const auto frozen_filename = filename;
    const auto frozen_mime = mime_type;
    const auto frozen_revision = update.revision;
    const auto frozen_caption = update.text;
    ChunkedUploadRequest request;
    request.init_type = "quick_reply_" + kind + "_upload_init_request";
    request.init_payload = "{" + quick_reply_fields(frozen_id, &update)
        + ",\"filename\":" + quote(frozen_filename) + ",\"mime_type\":" + quote(frozen_mime)
        + ",\"total_size_bytes\":" + std::to_string(frozen_content.size())
        + ",\"request_id\":" + quote(request_id) + '}';
    request.complete_type = "quick_reply_" + kind + "_upload_complete_request";
    request.request_id = request_id;
    request.expected_actor = user_id_;
    request.expected_session = session_id_;
    request.require_binding = true;
    const auto response = upload_content(request, frozen_content, std::move(progress), chunk_size, result);
    if (!response) {
        return result;
    }
    const auto body = parse_domain_response(response, "quick_reply_response", result);
    if (!body) {
        return result;
    }
    static_cast<backend::QuickReply&>(result) = read_quick_reply(*body, frozen_id);
    if (!result.ok) {
        return result;
    }
    result.upload_request_id = extract_string(*body, "upload_request_id");
    result.uploaded_media_id = extract_string(*body, "uploaded_" + kind + "_id");
    const auto* replayed = find_member(*body, "replayed");
    const auto uploaded = std::find_if(result.messages.begin(), result.messages.end(), [&](const auto& message) {
        return kind == "photo" ? message.photo && message.photo->id == result.uploaded_media_id
            : kind == "voice" ? message.voice && message.voice->attachment.id == result.uploaded_media_id
            : kind == "video_note" ? message.video_note && message.video_note->attachment.id == result.uploaded_media_id
            : message.file && message.file->id == result.uploaded_media_id;
    });
    const bool invalid_receipt = result.upload_request_id != request.request_id || result.uploaded_media_id.empty()
        || !replayed || !std::holds_alternative<bool>(replayed->storage);
    result.replayed = replayed && extract_bool(*body, "replayed");
    media::AttachmentItem metadata;
    if (uploaded != result.messages.end()) {
        if (uploaded->voice) {
            metadata = uploaded->voice->attachment;
        } else if (uploaded->video_note) {
            metadata = uploaded->video_note->attachment;
        } else if (uploaded->file) {
            metadata = *uploaded->file;
        } else if (uploaded->photo) {
            metadata = media::photo_attachment_item(*uploaded->photo);
        }
    }
    const bool invalid_commit = !result.replayed
        && (result.revision <= frozen_revision || result.revision - frozen_revision != 1
            || uploaded == result.messages.end() || metadata.filename != frozen_filename || metadata.mime_type != frozen_mime
            || uploaded != std::prev(result.messages.end()) || uploaded->text != frozen_caption
            || metadata.size_bytes != static_cast<long long>(frozen_content.size()) || result.deleted);
    if (invalid_receipt || invalid_commit) {
        result.ok = false;
        result.error_code = "bad_response";
        result.error_message = "The media acknowledgement does not match the original upload.";
    }
    return result;
}

backend::QuickReplySendResult ControlPlaneClient::send_quick_reply(const std::string& conversation, const std::string& id,
                                                                  long long revision, const std::string& send_key) {
    const auto payload = "{\"conversation_id\":" + quote(conversation) + ",\"id\":" + quote(id)
        + ",\"revision\":" + std::to_string(revision) + ",\"send_key\":" + quote(send_key) + '}';
    backend::QuickReplySendResult result;
    const auto body = parse_domain_response(send_and_wait("quick_reply_send_request", payload), "quick_reply_send_response", result);
    if (!body) return result;
    const auto* messages = find_member(*body, "messages");
    if (!messages || !messages->is_array()) return result;
    for (const auto& value : *messages->as_array()) {
        const auto* item = value.as_object();
        if (!item || extract_string(*item, "conversation_id") != conversation) return result;
        backend::MessageResult message;
        fill_message_result(message, *item);
        if (message.message_id.empty()) return result;
        message.ok = true;
        result.messages.push_back(std::move(message));
    }
    result.replayed = extract_bool(*body, "replayed");
    result.ok = result.replayed || !result.messages.empty();
    return result;
}

backend::EmojiStatus ControlPlaneClient::emoji_status(const std::optional<backend::EmojiStatusUpdate>& update) {
    auto payload = update ? "{\"text\":" + quote(update->text) + ",\"duration_seconds\":" + std::to_string(update->duration_seconds)
        + ",\"revision\":" + std::to_string(update->revision) : "{";
    if (update && !update->document_id.empty()) {
        payload += ",\"document_id\":" + quote(update->document_id);
    }
    if (update && !update->collectible_id.empty()) {
        payload += ",\"collectible_id\":" + quote(update->collectible_id);
    }
    payload += '}';
    backend::EmojiStatus status;
    const auto request_type = !update ? "emoji_status_get_request"
        : !update->collectible_id.empty() ? "emoji_status_collectible_set_request"
        : update->document_id.empty() ? "emoji_status_set_request" : "emoji_status_document_set_request";
    const auto response = send_and_wait(request_type, payload);
    const auto body = parse_domain_response(response, "emoji_status_response", status);
    if (!body) return status;
    status.text = extract_string(*body, "text");
    status.revision = int(std::clamp(extract_number(*body, "revision"), 0LL, 2147483647LL));
    status.expires_at_ms = extract_number(*body, "expires_at_ms");
    status.premium = extract_bool(*body, "premium");
    if (find_member(*body, "collectible")) {
        long long revision = 0, expiry = 0;
        const auto* premium = find_member(*body, "premium");
        const auto* text = find_member(*body, "text");
        if (!domain_nonnegative_integer(*body, "revision", revision) || revision > 2147483647LL
                || !domain_nonnegative_integer(*body, "expires_at_ms", expiry)
                || !premium || !std::holds_alternative<bool>(premium->storage)
                || !text || !text->as_string() || !text->as_string()->empty()) {
            status.ok = false;
            status.error_code = "bad_response";
            status.error_message = "The collectible status could not be read.";
            return status;
        }
    }
    if (!read_status_document(*body, status.document, &status.collectible)) {
        status.ok = false;
        status.error_code = "bad_response";
        status.error_message = "The emoji status could not be read.";
        return status;
    }
    if (update && !update->document_id.empty()
            && (!status.document || status.document->id != update->document_id || !status.premium
                || status.revision < update->revision
                || status.revision > static_cast<long long>(update->revision) + 1
                || (update->duration_seconds == 0 ? status.expires_at_ms != 0 : status.expires_at_ms <= 0))) {
        status.ok = false;
        status.error_code = "bad_response";
        status.error_message = "The service did not confirm the selected emoji.";
        return status;
    }
    if (update && !update->collectible_id.empty()
            && (!status.collectible || status.collectible->id != update->collectible_id
                || !status.premium || status.revision < update->revision
                || status.revision > static_cast<long long>(update->revision) + 1
                || (update->duration_seconds == 0 ? status.expires_at_ms != 0 : status.expires_at_ms <= 0))) {
        status.ok = false;
        status.error_code = "bad_response";
        status.error_message = "The service did not confirm the selected collectible.";
        return status;
    }
    status.ok = true;
    if (update) {
        ++emoji_status_change_sequence_;
    }
    return status;
}

static std::string people_privacy_payload(const std::optional<backend::PeoplePrivacyRule>& update) {
    if (!update) return "{}";
    auto payload = "{\"revision\":" + std::to_string(update->revision) + ",\"audience\":" + quote(update->audience)
        + ",\"always\":" + quote_string_array(update->exceptions.always_allow_user_ids)
        + ",\"never\":" + quote_string_array(update->exceptions.never_allow_user_ids);
    if (update->hide_read_time) payload += *update->hide_read_time ? ",\"hide_read_time\":true" : ",\"hide_read_time\":false";
    if (update->public_photo_png)
        payload += ",\"public_photo_content_b64\":" + quote(base64_encode(*update->public_photo_png));
    if (update->supports_group_exceptions) {
        payload += ",\"always_group_ids\":" + quote_string_array(update->exceptions.always_allow_group_ids);
        payload += ",\"never_group_ids\":" + quote_string_array(update->exceptions.never_allow_group_ids);
    }
    return payload + '}';
}

static bool read_people_privacy(const JsonObject& body, backend::PeoplePrivacyRule& rule) {
    rule.revision = int(std::clamp(extract_number(body, "revision"), 0LL, 2147483647LL));
    rule.audience = extract_string(body, "audience");
    if (rule.audience != "everybody" && rule.audience != "contacts" && rule.audience != "nobody") return false;
    const auto read = [&body](const char* name, std::vector<std::string>& output) {
        const auto* values = find_member(body, name);
        if (!values || !values->is_array()) return false;
        for (const auto& entry : *values->as_array()) {
            const auto* id = entry.as_string();
            if (!id || id->empty()) return false;
            output.push_back(*id);
        }
        return true;
    };
    if (!read("always", rule.exceptions.always_allow_user_ids) || !read("never", rule.exceptions.never_allow_user_ids))
        return false;
    rule.supports_group_exceptions = find_member(body, "always_group_ids") || find_member(body, "never_group_ids");
    return !rule.supports_group_exceptions || (read("always_group_ids", rule.exceptions.always_allow_group_ids)
        && read("never_group_ids", rule.exceptions.never_allow_group_ids));
}

backend::VoicePrivacy ControlPlaneClient::voice_privacy(const std::optional<backend::VoicePrivacyUpdate>& update) {
    backend::VoicePrivacy result;
    const auto body = parse_domain_response(send_and_wait(update ? "voice_privacy_set_request" : "voice_privacy_get_request",
        people_privacy_payload(update)), "voice_privacy_response", result);
    if (!body) return result;
    result.premium = extract_bool(*body, "premium");
    result.ok = read_people_privacy(*body, result.rule);
    return result;
}

backend::PresencePrivacy ControlPlaneClient::presence_privacy(const std::optional<backend::PeoplePrivacyRule>& update) {
    backend::PresencePrivacy result;
    const auto body = parse_domain_response(send_and_wait(update ? "presence_privacy_update_request" : "presence_privacy_get_request",
        people_privacy_payload(update)), "presence_privacy_response", result);
    result.ok = body && read_people_privacy(*body, result.rule);
    if (result.ok && find_member(*body, "hide_read_time")) result.rule.hide_read_time = extract_bool(*body, "hide_read_time");
    return result;
}

backend::PrivateReadTime ControlPlaneClient::private_read_time(const std::string& conversation, const std::string& message) {
    backend::PrivateReadTime result;
    const auto body = parse_domain_response(send_and_wait("private_read_time_request",
        "{\"conversation_id\":" + quote(conversation) + ",\"message_id\":" + quote(message) + '}'),
        "private_read_time_response", result);
    if (!body) return result;
    const auto state = extract_string(*body, "state");
    if (state == "available") {
        const auto read_at = extract_number(*body, "read_at_ms");
        if (read_at <= 0) return result;
        result.state = backend::PrivateReadTimeState::Available;
        result.read_at_ms = read_at;
    } else if (state == "hidden") {
        result.state = backend::PrivateReadTimeState::Hidden;
    } else if (state != "unavailable") {
        return result;
    }
    result.ok = true;
    return result;
}

backend::PeoplePrivacy ControlPlaneClient::call_privacy(const std::optional<backend::PeoplePrivacyRule>& update) {
    backend::PeoplePrivacy result;
    const auto body = parse_domain_response(send_and_wait(update ? "call_privacy_update_request" : "call_privacy_get_request",
        people_privacy_payload(update)), "call_privacy_response", result);
    result.ok = body && read_people_privacy(*body, result.rule);
    return result;
}

backend::PeoplePrivacy ControlPlaneClient::forward_privacy(const std::optional<backend::PeoplePrivacyRule>& update) {
    backend::PeoplePrivacy result;
    const auto body = parse_domain_response(send_and_wait(update ? "forward_privacy_update_request" : "forward_privacy_get_request",
        people_privacy_payload(update)), "forward_privacy_response", result);
    result.ok = body && read_people_privacy(*body, result.rule);
    return result;
}

backend::PeoplePrivacy ControlPlaneClient::profile_photo_privacy(const std::optional<backend::PeoplePrivacyRule>& update) {
    backend::PeoplePrivacy result;
    const auto body = parse_domain_response(send_and_wait(update ? "profile_photo_privacy_update_request" : "profile_photo_privacy_get_request",
        people_privacy_payload(update)), "profile_photo_privacy_response", result);
    result.ok = body && read_people_privacy(*body, result.rule);
    if (result.ok) result.public_avatar_attachment_id = extract_string(*body, "public_avatar_attachment_id");
    return result;
}

backend::PeoplePrivacy ControlPlaneClient::profile_bio_privacy(const std::optional<backend::PeoplePrivacyRule>& update) {
    backend::PeoplePrivacy result;
    const auto body = parse_domain_response(send_and_wait(update ? "profile_bio_privacy_update_request" : "profile_bio_privacy_get_request",
        people_privacy_payload(update)), "profile_bio_privacy_response", result);
    result.ok = body && read_people_privacy(*body, result.rule);
    return result;
}

backend::MessagePrivacy ControlPlaneClient::message_privacy(const std::optional<backend::MessagePrivacyUpdate>& update) {
    backend::MessagePrivacy result;
    const auto payload = update
        ? "{\"revision\":" + std::to_string(update->revision) + ",\"audience\":" + quote(update->audience) + '}'
        : "{}";
    const auto body = parse_domain_response(send_and_wait(update ? "message_privacy_update_request" : "message_privacy_get_request",
        payload), "message_privacy_response", result);
    if (!body) return result;
    const auto audience = extract_string(*body, "audience");
    if (audience != "everybody" && audience != "contacts_or_premium") return result;
    result.rule = {int(std::clamp(extract_number(*body, "revision"), 0LL, 2147483647LL)), audience};
    result.premium = extract_bool(*body, "premium");
    result.ok = true;
    return result;
}

privacy::AccountInactivityResult ControlPlaneClient::request_account_inactivity(const std::string& payload) {
    const auto actor = user_id_;
    if (actor.empty() || !is_connected()) {
        return privacy::account_inactivity_unavailable();
    }
    AckResult status;
    const auto body = parse_domain_response(
        send_and_wait("account_inactivity_request", payload), "account_inactivity_response", status);
    if (!body) {
        const auto error_code = status.error_code.empty() ? "bad_response" : std::move(status.error_code);
        return {false, {}, error_code, std::move(status.error_message)};
    }
    const auto positive_integer = [&](std::string_view key, std::uint64_t maximum) -> std::uint64_t {
        const auto* field = find_member(*body, key);
        const auto* value = field ? std::get_if<double>(&field->storage) : nullptr;
        if (!value || !std::isfinite(*value) || *value < 1 || *value > double(maximum)
            || std::floor(*value) != *value) {
            return 0;
        }
        return static_cast<std::uint64_t>(*value);
    };
    privacy::AccountInactivitySnapshot snapshot{
        extract_string(*body, "user_id"),
        extract_string(*body, "account_scope"),
        positive_integer("revision", privacy::maximum_account_inactivity_revision),
        static_cast<int>(positive_integer("days", (std::numeric_limits<int>::max)())),
        extract_bool(*body, "configured"),
        extract_bool(*body, "expiration_enforced"),
    };
    if (snapshot.actor != actor || user_id_ != actor || snapshot.account_scope.size() != 64
        || !privacy::valid_account_inactivity_snapshot(snapshot)
        || (snapshot.expiration_enforced && !snapshot.configured)) {
        return {false, {}, "bad_response", "Invalid account inactivity settings returned by the service."};
    }
    return {true, std::move(snapshot), {}, {}};
}

privacy::AccountInactivityResult ControlPlaneClient::account_inactivity_get() {
    return request_account_inactivity("{}");
}

privacy::AccountInactivityResult ControlPlaneClient::account_inactivity_update(
    const privacy::AccountInactivitySnapshot& expected, int days) {
    if (!privacy::valid_account_inactivity_snapshot(expected) || expected.actor != user_id_
        || expected.account_scope.size() != 64 || expected.revision >= privacy::maximum_account_inactivity_revision
        || !privacy::valid_account_inactivity_days(days)) {
        return {false, {}, "invalid_input_payload", "Reload your account inactivity settings before saving."};
    }
    const auto payload = "{\"days\":" + std::to_string(days)
        + ",\"revision\":" + std::to_string(expected.revision) + ",\"scope\":" + quote(expected.account_scope) + "}";
    return request_account_inactivity(payload);
}

AckResult ControlPlaneClient::account_delete(const std::string& password,
                                             const std::string& two_fa_code) {
    const std::string payload = "{\"password\":" + quote(password)
        + ",\"two_fa_code\":" + quote(two_fa_code) + "}";
    return parse_ack_response(send_and_wait("account_delete_request", payload),
                              "account_delete_response");
}

backend::BlockedUsersResult ControlPlaneClient::list_blocked_users() {
    const auto response = send_and_wait("blocked_users_list_request", "{}");
    if (!response) return {false, {}, "transport_error", {}};
    const auto payload = parse_payload(*response);
    if (!payload) return {false, {}, "bad_response", {}};
    if (extract_type(*response) != "blocked_users_list_response") {
        return {false, {}, extract_string(*payload, "code"), extract_string(*payload, "message")};
    }

    backend::BlockedUsersResult result;
    const auto* users = find_member(*payload, "blocked");
    if (!users || !users->is_array()) return {false, {}, "bad_response", {}};
    for (const auto& value : *users->as_array()) {
        const auto* object = value.as_object();
        if (!object) return {false, {}, "bad_response", {}};
        auto id = extract_string(*object, "user_id");
        if (id.empty()) return {false, {}, "bad_response", {}};
        result.users.push_back({std::move(id), extract_string(*object, "display_name"),
                                extract_number(*object, "blocked_at_ms")});
    }
    result.ok = true;
    return result;
}

AckResult ControlPlaneClient::block_user(const std::string& target_user_id) {
    return parse_ack_response(
        send_and_wait("block_user_request", "{\"target_user_id\":" + quote(target_user_id) + "}"),
        "block_user_ack");
}

AckResult ControlPlaneClient::unblock_user(const std::string& target_user_id) {
    return parse_ack_response(
        send_and_wait("unblock_user_request", "{\"target_user_id\":" + quote(target_user_id) + "}"),
        "block_user_ack");
}

AckResult ControlPlaneClient::set_conversation_mute(const std::string& conversation_id,
                                                    long long muted_until_ms) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"muted_until_ms\":" + std::to_string(muted_until_ms) + "}";
    const auto actor = user_id();
    return parse_conversation_preferences_ack(send_and_wait("conversation_mute_update_request", payload),
        "conversation_mute_update_response", conversation_id, actor);
}

backend::DraftListResult ControlPlaneClient::list_drafts() {
    const auto response = send_and_wait("draft_list_request", "{}");
    if (!response) return {false, {}, "transport_error"};
    const auto payload = parse_payload(*response);
    if (!payload) return {false, {}, "bad_response"};
    if (extract_type(*response) != "draft_list_response")
        return {false, {}, extract_string(*payload, "code")};
    const auto* drafts = find_member(*payload, "drafts");
    if (!drafts || !drafts->is_array()) return {false, {}, "bad_response"};

    backend::DraftListResult result;
    for (const auto& value : *drafts->as_array()) {
        const auto* object = value.as_object();
        if (!object) return {false, {}, "bad_response"};
        auto id = extract_string(*object, "conversation_id");
        if (id.empty()) return {false, {}, "bad_response"};
        result.drafts.push_back({std::move(id), extract_string(*object, "text"),
                                extract_string(*object, "reply_to_message_id"),
                                extract_number(*object, "updated_at_ms"),read_text_formatting(*object)});
    }
    result.ok = true;
    return result;
}

AckResult ControlPlaneClient::save_draft(const std::string& conversation_id,
                                         const std::string& text,
                                         const std::string& reply_to_message_id) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"text\":" + quote(text)
        + ",\"reply_to_message_id\":" + quote(reply_to_message_id) + "}";
    return parse_ack_response(send_and_wait("draft_save_request", payload),
                              "draft_save_response");
}

AckResult ControlPlaneClient::clear_draft(const std::string& conversation_id) {
    return parse_ack_response(
        send_and_wait("draft_clear_request", "{\"conversation_id\":" + quote(conversation_id) + "}"),
        "draft_clear_response");
}

AckResult ControlPlaneClient::save_formatted_draft(const backend::ConversationDraft& draft) {
    std::ostringstream formatting;
    write_text_formatting(formatting,draft.formatting,[](auto& out,const auto& string) { out << quote(string); });
    const std::string payload="{\"conversation_id\":" + quote(draft.conversation_id)
        + ",\"text\":" + quote(draft.text)
        + ",\"reply_to_message_id\":" + quote(draft.reply_to_message_id)
        + ",\"formatting\":" + formatting.str() + "}";
    return parse_ack_response(send_and_wait("formatted_draft_save_request",payload),"draft_save_response");
}

AckResult ControlPlaneClient::set_conversation_pinned(const std::string& conversation_id,
                                                      bool pinned) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"pinned\":" + (pinned ? "true" : "false") + "}";
    const auto actor = user_id();
    return parse_conversation_preferences_ack(send_and_wait("conversation_pin_toggle_request", payload),
        "conversation_pin_toggle_response", conversation_id, actor);
}

AckResult ControlPlaneClient::set_conversation_archived(const std::string& conversation_id,
                                                        bool archived) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"archived\":" + (archived ? "true" : "false") + "}";
    const auto actor = user_id();
    return parse_conversation_preferences_ack(send_and_wait("conversation_archive_toggle_request", payload),
        "conversation_archive_toggle_response", conversation_id, actor);
}

AckResult ControlPlaneClient::set_conversation_unread_mark(const std::string& conversation_id,
                                                      bool unread_mark) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"unread_mark\":" + (unread_mark ? "true" : "false") + "}";
    const auto actor = user_id();
    auto result = parse_conversation_preferences_ack(send_and_wait("conversation_unread_mark_update_request", payload),
        "conversation_unread_mark_update_response", conversation_id, actor);
    if (result.ok && (!result.preferences_state || !result.preferences_state->unread_mark.has_value())) {
        result.ok = false;
        result.preferences_state.reset();
        result.error_code = "bad_response";
    }
    return result;
}

AckResult ControlPlaneClient::update_profile_avatar(const std::string& attachment_id) {
    return parse_ack_response(
        send_and_wait("profile_avatar_update_request",
                      "{\"avatar_attachment_id\":" + quote(attachment_id) + "}"),
        "profile_avatar_update_response");
}

static bool domain_nonnegative_integer(const JsonObject& body, std::string_view key, long long& result) {
    const auto* raw = find_member(body, key);
    if (!raw || !std::holds_alternative<double>(raw->storage)) {
        return false;
    }
    const auto value = std::get<double>(raw->storage);
    if (!(value >= 0 && value <= 9007199254740991.0) || value != std::floor(value)) {
        return false;
    }
    result = static_cast<long long>(value);
    return true;
}

static std::optional<backend::PersonalChannel> read_personal_channel(const JsonObject& body) {
    backend::PersonalChannel channel;
    channel.conversation_id = extract_string(body, "conversation_id");
    channel.title = extract_string(body, "title");
    channel.username = extract_string(body, "username");
    channel.latest_message_id = extract_string(body, "latest_message_id");
    channel.latest_message_text = extract_string(body, "latest_message_text");
    channel.avatar_attachment_id = extract_string(body, "avatar_attachment_id");
    long long subscribers = 0;
    if (channel.conversation_id.empty() || channel.title.empty() || channel.username.empty()
        || !domain_nonnegative_integer(body, "subscriber_count", subscribers) || subscribers > 2147483647
        || !domain_nonnegative_integer(body, "latest_message_at_ms", channel.latest_message_at_ms)) {
        return {};
    }
    channel.subscriber_count = static_cast<int>(subscribers);
    return channel;
}

static backend::PersonalChannelResult parse_personal_channel(const std::optional<std::string>& response) {
    backend::PersonalChannelResult result;
    const auto body = parse_domain_response(response, "personal_channel_response", result);
    if (!body) {
        return result;
    }
    result.user_id = extract_string(*body, "user_id");
    const auto* choices = find_member(*body, "choices");
    const auto* channel = find_member(*body, "channel");
    if (result.user_id.empty() || !domain_nonnegative_integer(*body, "revision", result.revision)
        || !choices || !choices->is_array() || !channel) {
        result.error_code = "bad_response";
        return result;
    }
    for (const auto& choice : *choices->as_array()) {
        const auto* row = choice.as_object();
        const auto parsed = row ? read_personal_channel(*row) : std::nullopt;
        if (!parsed || std::any_of(result.choices.begin(), result.choices.end(), [&](const auto& other) {
                return other.conversation_id == parsed->conversation_id;
            })) {
            result.error_code = "bad_response";
            return result;
        }
        result.choices.push_back(*parsed);
    }
    if (const auto* row = channel->as_object()) {
        result.channel = read_personal_channel(*row);
        if (!result.channel || !std::any_of(result.choices.begin(), result.choices.end(), [&](const auto& choice) {
                return choice.conversation_id == result.channel->conversation_id;
            })) {
            result.error_code = "bad_response";
            return result;
        }
    } else if (!std::holds_alternative<std::nullptr_t>(channel->storage)) {
        result.error_code = "bad_response";
        return result;
    }
    result.ok = true;
    return result;
}

backend::PersonalChannelResult ControlPlaneClient::personal_channel() {
    return parse_personal_channel(send_and_wait("personal_channel_get_request", "{}"));
}

backend::PersonalChannelResult ControlPlaneClient::update_personal_channel(const std::string& conversation_id,
    long long revision) {
    const auto actor = user_id_;
    const auto session = session_id_;
    const auto payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"revision\":" + std::to_string(revision) + "}";
    const auto response = send_and_wait("personal_channel_update_request", payload);
    if (!response && conversation_id.empty() && revision >= 0 && !actor.empty() && !session.empty()
        && user_id_ == actor && session_id_ == session) {
        // Confirm current desired state; never replay an uncertain mutation.
        const auto current = personal_channel();
        if (current.ok && current.user_id == actor && !current.channel && current.revision > revision
            && user_id_ == actor && session_id_ == session) {
            return current;
        }
    }
    return parse_personal_channel(response);
}

static backend::ProfilePhotosResult parse_profile_photos(const std::optional<std::string>& response) {
    backend::ProfilePhotosResult result;
    const auto body = parse_domain_response(response, "profile_photos_response", result);
    if (!body) {
        return result;
    }
    result.user_id = extract_string(*body, "user_id");
    result.current_photo_id = extract_string(*body, "current_photo_id");
    const auto* revision = find_member(*body, "revision");
    const auto* photos = find_member(*body, "photo_ids");
    if (result.user_id.empty() || !revision || !std::holds_alternative<double>(revision->storage)
        || !photos || !photos->is_array()) {
        result.error_code = "bad_response";
        return result;
    }
    const auto value = std::get<double>(revision->storage);
    if (!(value >= 0 && value <= 9007199254740991.0) || value != std::floor(value)) {
        result.error_code = "bad_response";
        return result;
    }
    result.revision = static_cast<long long>(value);
    for (const auto& photo : *photos->as_array()) {
        const auto* id = std::get_if<std::string>(&photo.storage);
        if (!id || id->empty() || std::find(result.photo_ids.begin(), result.photo_ids.end(), *id) != result.photo_ids.end()) {
            result.error_code = "bad_response";
            return result;
        }
        result.photo_ids.push_back(*id);
    }
    if (result.current_photo_id.empty() != result.photo_ids.empty()
        || (!result.photo_ids.empty() && result.photo_ids.front() != result.current_photo_id)) {
        result.error_code = "bad_response";
        return result;
    }
    result.ok = true;
    return result;
}

backend::ProfilePhotosResult ControlPlaneClient::profile_photos() {
    return parse_profile_photos(send_and_wait("profile_photos_get_request", "{}"));
}

backend::ProfilePhotosResult ControlPlaneClient::delete_profile_photo(const std::string& photo_id, long long revision) {
    const auto payload = "{\"photo_id\":" + quote(photo_id) + ",\"revision\":" + std::to_string(revision) + "}";
    return parse_profile_photos(send_and_wait("profile_photo_delete_request", payload));
}

AckResult ControlPlaneClient::update_conversation_avatar(const std::string& conversation_id,
                                                         const std::string& attachment_id) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"avatar_attachment_id\":" + quote(attachment_id) + "}";
    return parse_ack_response(send_and_wait("conversation_avatar_update_request", payload),
                              "conversation_avatar_update_response");
}

backend::AvatarUploadResult ControlPlaneClient::upload_avatar(const std::string& conversation_id, const std::string& png_bytes) {
    backend::AvatarUploadResult result;
    const auto response = send_and_wait("avatar_upload_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"content_b64\":" + quote(base64_encode(png_bytes)) + "}");
    const auto payload = invitation_payload(result, response, "avatar_upload_response");
    if (!payload) return result;
    result.attachment_id = extract_string(*payload, "avatar_attachment_id");
    if (extract_string(*payload, "conversation_id") != conversation_id || png_bytes.empty() != result.attachment_id.empty()) {
        result.ok = false;
        result.error_code = "bad_response";
    }
    return result;
}

static PollActionResult parse_poll_action(const std::optional<std::string>& response) {
    PollActionResult result;
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    if (!payload_obj) { result.error_code = "bad_response"; return result; }
    if (extract_type(*response) != "poll_updated") {
        result.error_code = extract_string(*payload_obj, "code");
        result.error_message = extract_string(*payload_obj, "message");
        return result;
    }
    result.conversation_id = extract_string(*payload_obj, "conversation_id");
    result.message_id = extract_string(*payload_obj, "message_id");
    result.sender_user_id = extract_string(*payload_obj, "sender_user_id");
    result.question = extract_string(*payload_obj, "question");
    result.created_at_ms = extract_number(*payload_obj, "created_at_ms");
    result.created = extract_bool(*payload_obj, "created");
    result.poll = read_poll(*payload_obj);
    result.attachment_id = extract_string(*payload_obj, "attachment_id");
    result.filename = extract_string(*payload_obj, "filename");
    result.mime_type = extract_string(*payload_obj, "mime_type");
    result.size_bytes = extract_number(*payload_obj, "size_bytes");
    result.ok = result.poll.has_value() && !result.conversation_id.empty() && !result.message_id.empty();
    if (result.poll) result.closed = result.poll->closed;
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

PollActionResult ControlPlaneClient::create_poll(const std::string& conversation_id,
                                                 const std::string& question,
                                                 const std::vector<std::string>& options,
                                                 bool multiple_choice) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"question\":" + quote(question)
        + ",\"options\":" + quote_string_array(options)
        + ",\"multiple_choice\":" + (multiple_choice ? "true" : "false") + "}";
    return parse_poll_action(send_and_wait("poll_create_request", payload));
}

PollActionResult ControlPlaneClient::get_poll(const std::string& conversation_id, const std::string& message_id) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id) + "}";
    return parse_poll_action(send_and_wait("poll_get_request", payload));
}

PollActionResult ControlPlaneClient::create_configured_poll(const std::string& conversation_id, const std::string& question,
    const std::vector<std::string>& options, bool multiple_choice, const backend::PollSettings& settings) {
    const auto payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"question\":" + quote(question) + ",\"options\":" + quote_string_array(options)
        + ",\"multiple_choice\":" + (multiple_choice ? "true" : "false")
        + (settings.photo_b64.empty() ? "" : ",\"photo_b64\":" + quote(settings.photo_b64))
        + ",\"settings\":{\"description\":" + quote(settings.description)
        + (settings.option_photos_b64.empty() ? "" : ",\"option_photos_b64\":" + quote_string_array(settings.option_photos_b64))
        + (settings.explanation_photo_b64.empty() ? "" : ",\"explanation_photo_b64\":" + quote(settings.explanation_photo_b64))
        + ",\"revoting\":" + (settings.revoting ? "true" : "false")
        + ",\"close_at_ms\":" + std::to_string(settings.close_at_ms)
        + ",\"hide_results\":" + (settings.hide_results ? "true" : "false")
        + ",\"correct_options\":" + int_array(settings.correct_options)
        + ",\"explanation\":" + quote(settings.explanation)
        + (settings.public_votes ? ",\"public_votes\":true" : "")
        + (settings.open_answers ? ",\"open_answers\":true" : "")
        + (settings.shuffle_options ? ",\"shuffle_options\":true" : "") + "}}";
    return parse_poll_action(send_and_wait("poll_create_configured_request", payload));
}

PollActionResult ControlPlaneClient::add_poll_option(const std::string& conversation_id, const std::string& message_id,
                                                    const std::string& text) {
    const auto payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id)
        + ",\"text\":" + quote(text) + '}';
    return parse_poll_action(send_and_wait("poll_add_option_request", payload));
}

backend::PollVotersResult ControlPlaneClient::poll_voters(const std::string& conversation_id, const std::string& message_id,
                                                         int option, int offset, int revision) {
    const auto payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id)
        + ",\"option\":" + std::to_string(option) + ",\"offset\":" + std::to_string(offset)
        + ",\"revision\":" + std::to_string(revision) + '}';
    backend::PollVotersResult result;
    const auto body = parse_domain_response(send_and_wait("poll_voters_request", payload), "poll_voters_response", result);
    if (!body) return result;
    const auto* rows = find_member(*body, "voters");
    result.option = static_cast<int>(extract_number(*body, "option"));
    result.revision = static_cast<int>(extract_number(*body, "revision"));
    result.total = static_cast<int>(extract_number(*body, "total"));
    result.next_offset = static_cast<int>(extract_number(*body, "next_offset"));
    if (!rows || !rows->is_array() || result.option != option || result.revision <= 0
        || result.total < 0 || (result.next_offset && result.next_offset <= offset)) return result;
    for (const auto& value : *rows->as_array()) {
        const auto* voter = value.as_object();
        if (!voter) return result;
        result.voters.push_back({extract_string(*voter, "user_id"), extract_string(*voter, "display_name")});
    }
    result.ok = true;
    return result;
}

static MessageResult parse_checklist_result(const std::optional<std::string>& response,
    const std::string& conversation, const std::string& message = {}) {
    MessageResult result;
    if (!response) { result.error_code = "transport_error"; return result; }
    const auto body = parse_payload(*response);
    if (!body) { result.error_code = "bad_response"; return result; }
    if (extract_type(*response) != "checklist_updated") {
        result.error_code = extract_string(*body, "code");
        result.error_message = extract_string(*body, "message");
        return result;
    }
    fill_message_result(result, *body);
    result.ok = result.checklist.has_value() && !result.message_id.empty()
        && extract_string(*body, "conversation_id") == conversation
        && (message.empty() || result.message_id == message);
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

MessageResult ControlPlaneClient::create_checklist(const std::string& conversation_id, const std::string& title,
    const std::vector<std::string>& tasks, bool allow_add, bool allow_mark, bool silent, long long scheduled_at_ms) {
    const auto payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"title\":" + quote(title)
        + ",\"tasks\":" + quote_string_array(tasks)
        + ",\"allow_add\":" + (allow_add ? "true" : "false")
        + ",\"allow_mark\":" + (allow_mark ? "true" : "false")
        + ",\"silent\":" + (silent ? "true" : "false")
        + ",\"scheduled_at_ms\":" + std::to_string(scheduled_at_ms) + '}';
    return parse_checklist_result(send_and_wait("checklist_create_request", payload), conversation_id);
}

MessageResult ControlPlaneClient::checklist(const std::string& conversation_id, const std::string& message_id,
    const std::optional<backend::ChecklistUpdate>& update) {
    auto payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id);
    if (update) {
        payload += ",\"revision\":" + std::to_string(update->revision) + ",\"task_id\":" + std::to_string(update->task_id)
            + ",\"new_task\":" + quote(update->new_task) + ",\"done\":"
            + (update->done ? (*update->done ? "true" : "false") : "null");
    }
    payload += '}';
    return parse_checklist_result(send_and_wait(update ? "checklist_update_request" : "checklist_get_request", payload),
        conversation_id, message_id);
}

PollActionResult ControlPlaneClient::vote_poll(const std::string& conversation_id,
                                               const std::string& message_id,
                                               const std::vector<int>& option_indices) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_id\":" + quote(message_id)
        + ",\"option_indices\":" + int_array(option_indices) + "}";
    return parse_poll_action(send_and_wait("poll_vote_request", payload));
}

PollActionResult ControlPlaneClient::close_poll(const std::string& conversation_id,
                                                const std::string& message_id) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"message_id\":" + quote(message_id) + "}";
    return parse_poll_action(send_and_wait("poll_close_request", payload));
}

namespace {

bool is_owner_invalidation_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id,
    const std::string& expected_type) {
    if (session_id.empty() || !backend::valid_contact_user_id(user_id)) {
        return false;
    }
    JsonValue value;
    JsonParser parser(envelope);
    if (!parser.parse(value) || !value.is_object()) {
        return false;
    }
    const auto& root = *value.as_object();
    const auto* payload = find_member(root, "payload");
    return extract_string(root, "type") == expected_type &&
           extract_string(root, "session_id") == session_id &&
           extract_string(root, "actor_user_id") == user_id &&
           extract_string(root, "correlation_id").starts_with("push_") && payload && payload->is_object() &&
           extract_string(*payload->as_object(), "user_id") == user_id;
}

}  // namespace

bool is_contacts_changed_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    return is_owner_invalidation_event(envelope, session_id, user_id, "contacts_changed");
}

bool is_story_feed_changed_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    return is_owner_invalidation_event(envelope, session_id, user_id, "story_feed_changed");
}

bool is_conversation_calls_changed_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id) {
    return is_owner_invalidation_event(envelope, session_id, user_id, "conversation_calls_changed");
}

void ControlPlaneClient::dispatcher_loop() {
    auto push_predicate = [](const std::string& line) { return is_push_line(line); };
    while (running_.load()) {
        auto frame = tcp_.wait_for(push_predicate, 500);
        if (!frame) continue;
        const std::string type = extract_type(*frame);
        if ((type == "message_deliver" || type == "scheduled_messages_response" || type == "conversation_updated") &&
            !parse_payload(*frame)) {
            continue;
        }
        if (type == "contacts_changed") {
            std::lock_guard lock(conference_membership_mutex_);
            if (!is_contacts_changed_event(*frame, session_id_, user_id_)) {
                continue;
            }
            ++contacts_change_sequence_;
        }
        if (type == "story_feed_changed") {
            std::lock_guard lock(conference_membership_mutex_);
            if (!is_story_feed_changed_event(*frame, session_id_, user_id_)) {
                continue;
            }
            ++story_feed_change_sequence_;
        }
        if (type == "conversation_calls_changed") {
            std::lock_guard lock(conference_membership_mutex_);
            if (!is_conversation_calls_changed_event(*frame, session_id_, user_id_)) {
                continue;
            }
            ++conversation_calls_change_sequence_;
        }
        if (type == "gif_library_changed") {
            ++gif_catalog_change_sequence_;
        }
        if (type == "sticker_library_changed" || type == "sticker_catalog_changed") {
            ++sticker_catalog_change_sequence_;
        }
        if (type == "emoji_status_changed") {
            ++emoji_status_change_sequence_;
        }
        PushHandler handler_copy;
        {
            std::lock_guard lock(handler_mutex_);
            handler_copy = push_handler_;
        }
        if (handler_copy) {
            handler_copy(type, *frame);
        }
        push_subscriptions_.dispatch(type, *frame);
    }
}

void ControlPlaneClient::heartbeat_loop() {
    while (running_.load()) {
        const unsigned interval = heartbeat_interval_ms_.load();
        if (interval == 0) break;
        std::unique_lock lock(heartbeat_mutex_);
        if (heartbeat_wakeup_.wait_for(lock, std::chrono::milliseconds(interval), [this, interval] {
                return !running_.load() || heartbeat_interval_ms_.load() != interval;
            })) {
            continue;
        }
        lock.unlock();
        if (!running_.load() || heartbeat_interval_ms_.load() == 0) break;
        (void)heartbeat_ping();
    }
}

// ---- Remote-control RPCs ----

namespace {

template <typename Result>
void capture_error(Result& result, const JsonObject* payload_obj, const std::string& fallback) {
    if (payload_obj == nullptr) {
        result.error_code = fallback;
        return;
    }
    result.error_code = extract_string(*payload_obj, "code");
    result.error_message = extract_string(*payload_obj, "message");
}

}  // namespace

RemoteSessionStateResult ControlPlaneClient::remote_invite(
    const std::string& requester_device_id,
    const std::string& target_device_id) {
    RemoteSessionStateResult result;
    const std::string payload =
        "{\"requester_device_id\":" + quote(requester_device_id)
        + ",\"target_device_id\":" + quote(target_device_id) + "}";
    auto response = send_and_wait("remote_invite", payload);
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    const std::string type = extract_type(*response);
    if (type != "remote_session_state" || !payload_obj) {
        capture_error(result, payload_obj ? &*payload_obj : nullptr, "bad_response");
        return result;
    }
    result.ok = true;
    result.remote_session_id = extract_string(*payload_obj, "remote_session_id");
    result.state = extract_string(*payload_obj, "state");
    result.target_user_id = extract_string(*payload_obj, "target_user_id");
    result.target_device_id = extract_string(*payload_obj, "target_device_id");
    return result;
}

RemoteRelayAssignmentResult ControlPlaneClient::remote_approve(
    const std::string& remote_session_id) {
    RemoteRelayAssignmentResult result;
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id) + "}";
    auto response = send_and_wait("remote_approve", payload);
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    const std::string type = extract_type(*response);
    if (type != "remote_relay_assignment" || !payload_obj) {
        capture_error(result, payload_obj ? &*payload_obj : nullptr, "bad_response");
        return result;
    }
    result.ok = true;
    result.remote_session_id = extract_string(*payload_obj, "remote_session_id");
    result.state = extract_string(*payload_obj, "state");
    result.relay_region = extract_string(*payload_obj, "relay_region");
    result.relay_endpoint = extract_string(*payload_obj, "relay_endpoint");
    return result;
}

namespace {
RemoteSessionTerminatedResult parse_terminated(const std::string& response) {
    RemoteSessionTerminatedResult result;
    auto payload_obj = parse_payload(response);
    const std::string type = extract_type(response);
    if (type != "remote_session_terminated" || !payload_obj) {
        capture_error(result, payload_obj ? &*payload_obj : nullptr, "bad_response");
        return result;
    }
    result.ok = true;
    result.remote_session_id = extract_string(*payload_obj, "remote_session_id");
    result.state = extract_string(*payload_obj, "state");
    result.detail = extract_string(*payload_obj, "detail");
    return result;
}
}  // namespace

RemoteSessionTerminatedResult ControlPlaneClient::remote_reject(
    const std::string& remote_session_id) {
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id) + "}";
    auto response = send_and_wait("remote_reject", payload);
    if (!response) { RemoteSessionTerminatedResult r; r.error_code = "transport_error"; return r; }
    return parse_terminated(*response);
}

RemoteSessionTerminatedResult ControlPlaneClient::remote_cancel(
    const std::string& remote_session_id) {
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id) + "}";
    auto response = send_and_wait("remote_cancel", payload);
    if (!response) { RemoteSessionTerminatedResult r; r.error_code = "transport_error"; return r; }
    return parse_terminated(*response);
}

RemoteSessionTerminatedResult ControlPlaneClient::remote_terminate(
    const std::string& remote_session_id) {
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id) + "}";
    auto response = send_and_wait("remote_terminate", payload);
    if (!response) { RemoteSessionTerminatedResult r; r.error_code = "transport_error"; return r; }
    return parse_terminated(*response);
}

RemoteSessionTerminatedResult ControlPlaneClient::remote_disconnect(
    const std::string& remote_session_id,
    const std::string& reason) {
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id)
        + ",\"reason\":" + quote(reason) + "}";
    auto response = send_and_wait("remote_disconnect", payload);
    if (!response) { RemoteSessionTerminatedResult r; r.error_code = "transport_error"; return r; }
    return parse_terminated(*response);
}

RemoteRendezvousResult ControlPlaneClient::remote_rendezvous_request(
    const std::string& remote_session_id) {
    RemoteRendezvousResult result;
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id) + "}";
    auto response = send_and_wait("remote_rendezvous_request", payload);
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    const std::string type = extract_type(*response);
    if (type != "remote_rendezvous_info" || !payload_obj) {
        capture_error(result, payload_obj ? &*payload_obj : nullptr, "bad_response");
        return result;
    }
    result.ok = true;
    result.remote_session_id = extract_string(*payload_obj, "remote_session_id");
    result.state = extract_string(*payload_obj, "state");
    result.relay_region = extract_string(*payload_obj, "relay_region");
    result.relay_endpoint = extract_string(*payload_obj, "relay_endpoint");
    result.relay_key_b64 = extract_string(*payload_obj, "relay_key_b64");
    const auto* candidates = find_member(*payload_obj, "candidates");
    if (candidates && candidates->is_array()) {
        for (const auto& cand_val : *candidates->as_array()) {
            if (!cand_val.is_object()) continue;
            const auto* cand = cand_val.as_object();
            RemoteRendezvousCandidate c;
            c.kind = extract_string(*cand, "kind");
            c.address = extract_string(*cand, "address");
            c.port = static_cast<int>(extract_number(*cand, "port"));
            c.priority = static_cast<int>(extract_number(*cand, "priority"));
            result.candidates.push_back(std::move(c));
        }
    }
    return result;
}

namespace {

CallStateResult parse_call_state_payload(const JsonObject& body) {
    CallStateResult result;
    const auto* payload_obj = &body;
    result.ok = true;
    result.call_id = extract_string(*payload_obj, "call_id");
    result.state = extract_string(*payload_obj, "state");
    result.kind = extract_string(*payload_obj, "kind");
    result.detail = extract_string(*payload_obj, "detail");
    result.caller_user_id = extract_string(*payload_obj, "caller_user_id");
    result.caller_device_id = extract_string(*payload_obj, "caller_device_id");
    result.callee_user_id = extract_string(*payload_obj, "callee_user_id");
    result.callee_device_id = extract_string(*payload_obj, "callee_device_id");
    if (const auto* lease = find_member(*payload_obj, "lease_timeout_ms")) {
        const auto* number = std::get_if<double>(&lease->storage);
        if (!number || !std::isfinite(*number) || *number < 0 || *number > 300000
                || std::floor(*number) != *number) {
            result.ok = false;
            result.error_code = "bad_response";
            return result;
        }
        result.lease_timeout_ms = static_cast<int>(*number);
    }
    if (const auto* participant = find_member(body, "owned_here")) {
        const auto* value = std::get_if<bool>(&participant->storage);
        if (!value) {
            result.ok = false;
            result.error_code = "bad_response";
            return result;
        }
        result.session_ownership_known = true;
        result.owned_here = *value;
    }
    for (const auto* name : {"caller_display_name", "callee_display_name"}) {
        if (const auto* value = find_member(body, name)) {
            if (!value->is_string() || value->as_string()->size() > 1024) {
                result.ok = false;
                result.error_code = "bad_response";
                return result;
            }
        }
    }
    result.caller_display_name = extract_string(body, "caller_display_name");
    result.callee_display_name = extract_string(body, "callee_display_name");
    if (const auto* request = find_member(body, "request_id")) {
        if (!request->is_string() || request->as_string()->size() > 128) {
            result.ok = false;
            result.error_code = "bad_response";
            return result;
        }
        result.request_id = *request->as_string();
    }
    return result;
}

} // namespace

CallStateResult parse_call_state_event(const std::string& response) {
    const auto payload = parse_payload(response);
    if (extract_type(response) != "call_state" || !payload) {
        CallStateResult result;
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    return parse_call_state_payload(*payload);
}

CallStateResult ControlPlaneClient::get_call(const std::string& id) {
    const auto response = send_and_wait("call_get_request", "{\"call_id\":" + quote(id) + "}");
    if (!response) {
        CallStateResult result;
        result.error_code = "transport_error";
        return result;
    }
    auto result = parse_call_state_event(*response);
    if (result.ok && result.call_id != id) {
        result.ok = false;
        result.error_code = "bad_response";
    }
    return result;
}

backend::PendingCallsResult ControlPlaneClient::pending_calls() {
    backend::PendingCallsResult result;
    const auto body = parse_domain_response(send_and_wait("call_pending_request", "{}"), "call_pending", result);
    if (!body) {
        return result;
    }
    result.error_code = "bad_response";
    const auto* calls = find_member(*body, "calls");
    const auto* more = find_member(*body, "has_more");
    const auto* has_more = more ? std::get_if<bool>(&more->storage) : nullptr;
    if (!calls || !calls->is_array() || calls->as_array()->size() > 32 || !has_more) {
        return result;
    }
    std::set<std::string> ids;
    for (const auto& value : *calls->as_array()) {
        const auto* row = value.as_object();
        if (!row) {
            return result;
        }
        auto call = parse_call_state_payload(*row);
        if (!call.ok || call.call_id.empty() || call.caller_user_id.empty()
                || call.callee_user_id != user_id_ || call.state != "ringing"
                || (call.kind != "audio" && call.kind != "video") || !ids.insert(call.call_id).second) {
            return result;
        }
        result.calls.push_back(std::move(call));
    }
    result.has_more = *has_more;
    result.error_code.clear();
    result.ok = true;
    return result;
}

CallStateResult ControlPlaneClient::get_call_request(const std::string& request_id) {
    const auto response = send_and_wait("call_request_get_request", "{\"request_id\":" + quote(request_id) + "}");
    if (!response) {
        CallStateResult result;
        result.error_code = "transport_error";
        return result;
    }
    auto result = parse_call_state_event(*response);
    if (result.ok && (result.request_id != request_id || result.caller_user_id != user_id_
            || (result.session_ownership_known && !result.owned_here))) {
        result.ok = false;
        result.error_code = "bad_response";
    }
    return result;
}

CallStateResult ControlPlaneClient::call_invite(
    const std::string& callee_user_id,
    const std::string& callee_device_id,
    const std::string& kind) {
    return call_invite_with_options(callee_user_id, callee_device_id, kind, {});
}

CallStateResult ControlPlaneClient::call_invite_with_options(
        const std::string& callee_user_id, const std::string& callee_device_id,
        const std::string& kind, const backend::CallOptions& options) {
    const std::string payload =
        "{\"callee_user_id\":" + quote(callee_user_id)
        + ",\"callee_device_id\":" + quote(callee_device_id)
        + ",\"kind\":" + quote(kind)
        + ",\"lease_supported\":" + (options.membership_lease ? "true" : "false")
        + ",\"request_id\":" + quote(options.request_id) + "}";
    auto response = send_and_wait("call_invite_request", payload);
    if (!response) { CallStateResult r; r.error_code = "transport_error"; return r; }
    return parse_call_state_event(*response);
}

CallStateResult ControlPlaneClient::call_accept(const std::string& call_id) {
    return call_accept_with_options(call_id, {});
}

CallStateResult ControlPlaneClient::call_accept_with_options(
        const std::string& call_id, const backend::CallOptions& options) {
    const std::string payload = "{\"call_id\":" + quote(call_id)
        + ",\"lease_supported\":" + (options.membership_lease ? "true}" : "false}");
    auto response = send_and_wait("call_accept_request", payload);
    if (!response) { CallStateResult r; r.error_code = "transport_error"; return r; }
    return parse_call_state_event(*response);
}

CallStateResult ControlPlaneClient::call_heartbeat(const std::string& call_id) {
    const auto response = send_and_wait("call_heartbeat_request", "{\"call_id\":" + quote(call_id) + "}");
    if (!response) {
        CallStateResult result;
        result.error_code = "transport_error";
        return result;
    }
    return parse_call_state_event(*response);
}

CallStateResult ControlPlaneClient::call_decline(const std::string& call_id) {
    return call_decline_with_reason(call_id, "declined");
}

CallStateResult ControlPlaneClient::call_decline_with_reason(const std::string& call_id, const std::string& reason) {
    const std::string payload = "{\"call_id\":" + quote(call_id) + ",\"reason\":" + quote(reason) + "}";
    auto response = send_and_wait("call_decline_request", payload);
    if (!response) { CallStateResult r; r.error_code = "transport_error"; return r; }
    return parse_call_state_event(*response);
}

CallStateResult ControlPlaneClient::call_end(const std::string& call_id) {
    const std::string payload = "{\"call_id\":" + quote(call_id) + "}";
    auto response = send_and_wait("call_end_request", payload);
    if (!response) { CallStateResult r; r.error_code = "transport_error"; return r; }
    return parse_call_state_event(*response);
}

backend::CallRendezvousResult ControlPlaneClient::call_media_rendezvous(const std::string& call_id) {
    backend::CallRendezvousResult result;
    const auto response = send_and_wait("call_rendezvous_request", "{\"call_id\":" + quote(call_id) + "}");
    if (!response) { result.error_code = "transport_error"; return result; }
    const auto payload = parse_payload(*response);
    if (!payload || extract_type(*response) != "call_rendezvous_info") {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    result.call_id = extract_string(*payload, "call_id");
    result.endpoint = extract_string(*payload, "relay_endpoint");
    result.sender_id = extract_string(*payload, "relay_sender_id");
    result.recipient_id = extract_string(*payload, "relay_recipient_id");
    result.registration = extract_string(*payload, "relay_registration");
    result.key_b64 = extract_string(*payload, "relay_key_b64");
    result.ok = result.call_id == call_id && extract_string(*payload, "state") == "accepted"
        && !result.endpoint.empty() && !result.sender_id.empty() && !result.recipient_id.empty()
        && result.sender_id != result.recipient_id && !result.registration.empty() && !result.key_b64.empty();
    if (!result.ok) result.error_code = "invalid_relay_assignment";
    return result;
}

namespace {

backend::ConferenceResult parse_conference_payload(const JsonObject* payload) {
    backend::ConferenceResult result;
    const auto valid_string = [](const JsonObject& object, std::string_view key) {
        const auto* value = find_member(object, key);
        return value && value->is_string();
    };
    const auto valid_integer = [](const JsonObject& object, std::string_view key, double minimum) {
        const auto* value = find_member(object, key);
        const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
        return number && std::isfinite(*number) && *number >= minimum
            && *number <= 9007199254740991.0 && std::floor(*number) == *number;
    };
    const auto* invited = find_member(*payload, "invited_user_ids");
    const auto* participants = find_member(*payload, "participants");
    bool valid = valid_string(*payload, "conference_id") && valid_string(*payload, "owner_user_id")
        && valid_string(*payload, "title") && valid_integer(*payload, "created_at_ms", 0)
        && valid_integer(*payload, "revision", 1) && invited && invited->is_array()
        && participants && participants->is_array();
    for (const auto key : {"ended", "link_available", "media_available"}) {
        const auto* value = find_member(*payload, key);
        valid = valid && value && std::holds_alternative<bool>(value->storage);
    }
    if (!valid || invited->as_array()->size() > 15 || participants->as_array()->size() > 16) {
        result.error_code = "bad_response";
        return result;
    }
    if (const auto* binding = find_member(*payload, "conversation_id")) {
        if (!binding->is_string()) {
            result.error_code = "bad_response";
            return result;
        }
        result.conversation_id = *binding->as_string();
    }
    result.conference_id = extract_string(*payload, "conference_id");
    result.owner_user_id = extract_string(*payload, "owner_user_id");
    result.title = extract_string(*payload, "title");
    result.created_at_ms = extract_number(*payload, "created_at_ms");
    result.revision = extract_number(*payload, "revision");
    result.ended = extract_bool(*payload, "ended");
    result.link_available = extract_bool(*payload, "link_available");
    result.media_available = extract_bool(*payload, "media_available");
    if (const auto* membership = find_member(*payload, "member_here")) {
        const auto* value = std::get_if<bool>(&membership->storage);
        if (!value) {
            result.error_code = "bad_response";
            return result;
        }
        result.membership_known = true;
        result.member_here = *value;
    }
    if (const auto* capability = find_member(*payload, "media_state_supported")) {
        const auto* supported = std::get_if<bool>(&capability->storage);
        if (!supported) {
            result.error_code = "bad_response";
            return result;
        }
        result.media_state_supported = *supported;
    }
    std::set<std::string> invited_users;
    std::set<std::string> joined_users;
    for (const auto& value : *invited->as_array()) {
        if (!value.is_string() || value.as_string()->empty()
                || *value.as_string() == result.owner_user_id
                || !invited_users.insert(*value.as_string()).second) {
            result.error_code = "bad_response";
            return result;
        }
        result.invited_user_ids.push_back(*value.as_string());
    }
    result.pending_invited_user_ids = result.invited_user_ids;
    if (const auto* pending = find_member(*payload, "pending_invited_user_ids")) {
        if (!pending->is_array() || pending->as_array()->size() > 15) {
            result.error_code = "bad_response";
            return result;
        }
        result.pending_invited_user_ids.clear();
        std::set<std::string> pending_users;
        for (const auto& user : *pending->as_array()) {
            if (!user.is_string() || !invited_users.count(*user.as_string())
                    || !pending_users.insert(*user.as_string()).second) {
                result.error_code = "bad_response";
                return result;
            }
            result.pending_invited_user_ids.push_back(*user.as_string());
        }
    }
    for (const auto& value : *participants->as_array()) {
        const auto* row = value.as_object();
        if (!row || !valid_string(*row, "user_id") || !valid_string(*row, "device_id")
                || !valid_integer(*row, "joined_at_ms", 0)) {
            result.error_code = "bad_response";
            return result;
        }
        backend::ConferenceParticipant member{
            extract_string(*row, "user_id"), extract_string(*row, "device_id"),
            extract_number(*row, "joined_at_ms"),
        };
        if (result.media_state_supported) {
            const auto* known = find_member(*row, "media_state_known");
            const auto* muted = find_member(*row, "muted");
            const auto* camera = find_member(*row, "camera_enabled");
            if (!known || !std::holds_alternative<bool>(known->storage)
                || !muted || !std::holds_alternative<bool>(muted->storage)
                || !camera || !std::holds_alternative<bool>(camera->storage)
                || !valid_integer(*row, "media_sequence", 0)) {
                result.error_code = "bad_response";
                return result;
            }
            member.media_state_known = extract_bool(*row, "media_state_known");
            member.media_sequence = extract_number(*row, "media_sequence");
            member.muted = extract_bool(*row, "muted");
            member.camera_enabled = extract_bool(*row, "camera_enabled");
            if (member.media_state_known != (member.media_sequence > 0)) {
                result.error_code = "bad_response";
                return result;
            }
        }
        if (member.user_id.empty() || member.device_id.empty() || !joined_users.insert(member.user_id).second) {
            result.error_code = "bad_response";
            return result;
        }
        result.participants.push_back(std::move(member));
    }
    if (const auto* token = find_member(*payload, "link_token")) {
        if (!token->is_string() || token->as_string()->size() != 43) {
            result.error_code = "bad_response";
            return result;
        }
        result.link_token = *token->as_string();
    }
    result.ok = !result.conference_id.empty() && !result.owner_user_id.empty()
        && (!result.ended || (result.participants.empty() && !result.link_available));
    if (!result.ok) {
        result.error_code = "bad_response";
    }
    return result;
}

backend::ConferenceResult parse_conference_response(const std::optional<std::string>& response) {
    backend::ConferenceResult result;
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto payload = parse_payload(*response);
    if (!payload || extract_type(*response) != "conference_state") {
        if (payload && extract_type(*response) == "error") {
            result.error_code = extract_string(*payload, "code");
            result.error_message = extract_string(*payload, "message");
        } else {
            result.error_code = "bad_response";
        }
        return result;
    }
    return parse_conference_payload(&*payload);
}

} // namespace

backend::ConferenceResult parse_conference_state_event(const std::string& envelope) {
    return parse_conference_response(envelope);
}

namespace {

backend::ConferenceCallInvitation parse_conference_invitation(const JsonObject& body) {
    backend::ConferenceCallInvitation result;
    result.error_code = "bad_response";
    for (const auto* name : {"invitation_id", "conference_id", "caller_user_id", "caller_name",
            "callee_user_id", "state", "detail"}) {
        const auto* value = find_member(body, name);
        if (!value || !value->is_string() || value->as_string()->size() > 1024) {
            return result;
        }
    }
    for (const auto* name : {"created_at_ms", "expires_at_ms"}) {
        const auto* value = find_member(body, name);
        const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
        if (!number || !std::isfinite(*number) || *number < 0 || *number > 9007199254740991.0
                || std::floor(*number) != *number) {
            return result;
        }
    }
    for (const auto* name : {"video", "accepted_here"}) {
        const auto* value = find_member(body, name);
        if (!value || !std::holds_alternative<bool>(value->storage)) {
            return result;
        }
    }
    result.invitation_id = extract_string(body, "invitation_id");
    result.conference_id = extract_string(body, "conference_id");
    result.caller_user_id = extract_string(body, "caller_user_id");
    result.caller_name = extract_string(body, "caller_name");
    result.callee_user_id = extract_string(body, "callee_user_id");
    result.state = extract_string(body, "state");
    result.detail = extract_string(body, "detail");
    result.created_at_ms = extract_number(body, "created_at_ms");
    result.expires_at_ms = extract_number(body, "expires_at_ms");
    result.video = extract_bool(body, "video");
    result.accepted_here = extract_bool(body, "accepted_here");
    if (const auto* participants = find_member(body, "other_participants")) {
        const auto* list = participants->as_array();
        if (!list || list->size() > 16) {
            return result;
        }
        std::set<std::string> ids;
        for (const auto& participant : *list) {
            const auto* object = participant.as_object();
            if (!object) {
                return result;
            }
            const auto* user = find_member(*object, "user_id");
            const auto* name = find_member(*object, "display_name");
            if (!user || !user->is_string() || user->as_string()->empty() || user->as_string()->size() > 128
                    || !name || !name->is_string() || name->as_string()->size() > 1024
                    || *user->as_string() == result.callee_user_id || !ids.insert(*user->as_string()).second) {
                return result;
            }
            result.other_participants.push_back({*user->as_string(), *name->as_string()});
        }
        if (!ids.empty() && !ids.count(result.caller_user_id)) {
            return result;
        }
    }
    const std::set<std::string> states{"ringing", "accepted", "declined", "missed", "canceled"};
    if (result.invitation_id.empty() || result.conference_id.empty() || result.caller_user_id.empty()
            || result.callee_user_id.empty() || result.caller_user_id == result.callee_user_id
            || result.expires_at_ms <= result.created_at_ms || !states.count(result.state)
            || (result.accepted_here && result.state != "accepted")) {
        return result;
    }
    result.ok = true;
    result.error_code.clear();
    return result;
}

backend::ConferenceCallInvitation parse_conference_invitation_response(
        const std::optional<std::string>& response) {
    backend::ConferenceCallInvitation result;
    const auto body = parse_domain_response(response, "conference_invitation", result);
    return body ? parse_conference_invitation(*body) : result;
}

} // namespace

backend::ConferenceCallInvitation parse_conference_invitation_event(const std::string& envelope) {
    return parse_conference_invitation_response(envelope);
}

backend::ConferenceInvitationsResult ControlPlaneClient::pending_conference_invitations() {
    backend::ConferenceInvitationsResult result;
    const auto body = parse_domain_response(send_and_wait("conference_invitations_request", "{}"),
        "conference_invitations", result);
    if (!body) {
        return result;
    }
    result.ok = false;
    result.error_code = "bad_response";
    const auto* rows = find_member(*body, "invitations");
    if (!rows || !rows->is_array()) {
        return result;
    }
    std::set<std::string> ids;
    for (const auto& row : *rows->as_array()) {
        const auto* object = row.as_object();
        if (!object) {
            return result;
        }
        auto invitation = parse_conference_invitation(*object);
        if (!invitation.ok || invitation.state != "ringing" || invitation.callee_user_id != user_id_
                || !ids.insert(invitation.invitation_id).second) {
            return result;
        }
        result.invitations.push_back(std::move(invitation));
    }
    result.error_code.clear();
    result.ok = true;
    return result;
}

backend::ConferenceCallInvitation ControlPlaneClient::get_conference_invitation(const std::string& id) {
    return parse_conference_invitation_response(send_and_wait("conference_invitation_get_request",
        "{\"invitation_id\":" + quote(id) + "}"));
}

backend::ConferenceCallInvitation ControlPlaneClient::decline_conference_invitation(
        const std::string& id, const std::string& reason) {
    return parse_conference_invitation_response(send_and_wait("conference_invitation_decline_request",
        "{\"invitation_id\":" + quote(id) + ",\"reason\":" + quote(reason) + "}"));
}

backend::ConferenceResult ControlPlaneClient::accept_conference_invitation(const std::string& id) {
    std::lock_guard lock(conference_membership_mutex_);
    auto result = parse_conference_response(send_and_wait("conference_invitation_accept_request",
        "{\"invitation_id\":" + quote(id) + "}"));
    claim_conference_membership(result);
    return result;
}

namespace {
bool valid_conversation_conference_id(const std::string& id) {
    return id.size() == 43 && id.starts_with("conference_") &&
        std::all_of(id.begin() + 11, id.end(), [](unsigned char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
}

const bool* conversation_call_flag(const JsonObject& body, std::string_view name) {
    const auto* value = find_member(body, name);
    return value ? std::get_if<bool>(&value->storage) : nullptr;
}
}  // namespace

backend::ConversationCallsResult ControlPlaneClient::list_conversation_calls(const std::string& before) {
    backend::ConversationCallsResult result;
    const auto payload = parse_domain_response(send_and_wait("conversation_calls_request",
        "{\"before\":" + quote(before) + '}'), "conversation_calls_response", result);
    if (!payload) {
        return result;
    }
    const auto bad = [] {
        backend::ConversationCallsResult failure;
        failure.error_code = "bad_response";
        return failure;
    };
    const auto* calls = find_member(*payload, "calls");
    const auto* next = find_member(*payload, "next_before");
    if (!calls || !calls->is_array() || calls->as_array()->size() > 50 || !next ||
        !next->is_string() || next->as_string()->size() > 1024 ||
        (calls->as_array()->empty() && !next->as_string()->empty())) {
        return bad();
    }
    std::set<std::string> conversations, conferences;
    for (const auto& value : *calls->as_array()) {
        const auto* row = value.as_object();
        if (!row) {
            return bad();
        }
        backend::ConversationCallSummary item;
        for (const auto* key : {"conversation_id", "conference_id", "title", "peer_kind"}) {
            const auto* field = find_member(*row, key);
            if (!field || !field->is_string()) {
                return bad();
            }
        }
        item.conversation_id = extract_string(*row, "conversation_id");
        item.conference_id = extract_string(*row, "conference_id");
        item.title = extract_string(*row, "title");
        item.peer_kind = extract_string(*row, "peer_kind");
        const auto* manage = conversation_call_flag(*row, "can_manage");
        const auto* revision = find_member(*row, "revision");
        const auto* count = find_member(*row, "participant_count");
        const auto* version = revision ? std::get_if<double>(&revision->storage) : nullptr;
        const auto* participants = count ? std::get_if<double>(&count->storage) : nullptr;
        if (!manage || !version || !participants || !std::isfinite(*version) || *version < 1 ||
            *version > 9007199254740991. || std::floor(*version) != *version ||
            !std::isfinite(*participants) || *participants < 0 || *participants > 16 ||
            std::floor(*participants) != *participants || item.conversation_id.empty() ||
            item.conversation_id.size() > 256 || !valid_conversation_conference_id(item.conference_id) ||
            (item.peer_kind != "group" && item.peer_kind != "channel") ||
            !conversations.insert(item.conversation_id).second || !conferences.insert(item.conference_id).second) {
            return bad();
        }
        item.revision = static_cast<long long>(*version);
        item.participant_count = static_cast<int>(*participants);
        item.can_manage = *manage;
        result.calls.push_back(std::move(item));
    }
    result.next_before = *next->as_string();
    result.ok = true;
    return result;
}

backend::ConversationCallResult ControlPlaneClient::operate_conversation_call(
    const std::string& conversation_id, const std::string& operation,
    const std::string& conference_id, long long revision, const std::string& send_key) {
    std::lock_guard lock(conference_membership_mutex_);
    backend::ConversationCallResult result;
    const auto payload = parse_domain_response(send_and_wait("conversation_call_request",
        "{\"conversation_id\":" + quote(conversation_id) + ",\"operation\":" + quote(operation) +
        ",\"conference_id\":" + quote(conference_id) + ",\"revision\":" + std::to_string(revision) +
        ",\"send_key\":" + quote(send_key) + '}'), "conversation_call_state", result);
    if (!payload) {
        return result;
    }
    const auto bad = [] {
        backend::ConversationCallResult failure;
        failure.error_code = "bad_response";
        return failure;
    };
    const auto* id = find_member(*payload, "conversation_id");
    const auto* start = conversation_call_flag(*payload, "can_start");
    const auto* manage = conversation_call_flag(*payload, "can_manage");
    const auto* call = find_member(*payload, "call");
    if (!id || !id->is_string() || *id->as_string() != conversation_id || !start || !manage || !call) {
        return bad();
    }
    if (const auto* body = call->as_object()) {
        auto parsed = parse_conference_payload(body);
        if (!parsed.ok || parsed.conversation_id != conversation_id ||
            !valid_conversation_conference_id(parsed.conference_id) || parsed.link_available ||
            !parsed.link_token.empty() || (!conference_id.empty() && parsed.conference_id != conference_id) ||
            ((operation == "get" || operation == "join") && parsed.ended) ||
            (operation == "end" && !parsed.ended)) {
            return bad();
        }
        if ((operation == "start" || operation == "join") && !parsed.ended) {
            if (!parsed.membership_known || !parsed.member_here) {
                return bad();
            }
            claim_conference_membership(parsed);
            if (!parsed.ok) {
                return bad();
            }
        }
        if (parsed.ended) {
            conference_memberships_.erase(parsed.conference_id);
        }
        result.call = std::move(parsed);
    } else if (operation != "get" || !std::holds_alternative<std::nullptr_t>(call->storage)) {
        return bad();
    }
    result.conversation_id = conversation_id;
    result.can_start = *start;
    result.can_manage = *manage;
    result.ok = true;
    return result;
}

backend::ConversationCallResult ControlPlaneClient::get_conversation_call(const std::string& id) {
    return operate_conversation_call(id, "get");
}

backend::ConversationCallResult ControlPlaneClient::start_conversation_call(
    const std::string& id, const std::string& send_key) {
    return operate_conversation_call(id, "start", {}, 0, send_key);
}

backend::ConversationCallResult ControlPlaneClient::join_conversation_call(
    const std::string& id, const std::string& conference_id) {
    return operate_conversation_call(id, "join", conference_id);
}

backend::ConversationCallResult ControlPlaneClient::end_conversation_call(
    const std::string& id, const std::string& conference_id, long long revision) {
    return operate_conversation_call(id, "end", conference_id, revision);
}

backend::ConferenceResult ControlPlaneClient::create_conference(
        const std::string& title, const std::vector<std::string>& invited_user_ids) {
    return create_conference_with_options(title, invited_user_ids, {});
}

backend::ConferenceResult ControlPlaneClient::create_conference_with_options(
        const std::string& title, const std::vector<std::string>& invited_user_ids,
        const std::vector<std::string>& video_users) {
    std::lock_guard lock(conference_membership_mutex_);
    auto result = parse_conference_response(send_and_wait("conference_create_request",
        "{\"title\":" + quote(title) + ",\"invited_user_ids\":" + quote_string_array(invited_user_ids)
        + ",\"video_user_ids\":" + quote_string_array(video_users) + "}"));
    claim_conference_membership(result);
    return result;
}

backend::ConferencePreview ControlPlaneClient::preview_conference(
        const std::string& conference_id, const std::string& link_token) {
    backend::ConferencePreview result;
    const auto body = parse_domain_response(send_and_wait("conference_preview_request",
        "{\"conference_id\":" + quote(conference_id) + ",\"link_token\":" + quote(link_token) + "}"),
        "conference_preview", result);
    if (!body) {
        return result;
    }
    result.error_code = "bad_response";
    for (const auto* name : {"conference_id", "owner_user_id", "owner_display_name", "title"}) {
        const auto* value = find_member(*body, name);
        if (!value || !value->is_string()) {
            return result;
        }
    }
    const auto* count = find_member(*body, "participant_count");
    const auto* number = count ? std::get_if<double>(&count->storage) : nullptr;
    const auto* available = find_member(*body, "media_available");
    const auto* participants = find_member(*body, "participants");
    if (!number || !std::isfinite(*number) || *number < 0 || *number > 16
            || std::floor(*number) != *number || !available
            || !std::holds_alternative<bool>(available->storage)
            || !participants || !participants->is_array()
            || participants->as_array()->size() != (std::min)(static_cast<std::size_t>(*number), std::size_t(3))) {
        return result;
    }
    result.conference_id = extract_string(*body, "conference_id");
    result.owner_user_id = extract_string(*body, "owner_user_id");
    result.owner_display_name = extract_string(*body, "owner_display_name");
    result.title = extract_string(*body, "title");
    if (result.conference_id != conference_id || result.owner_user_id.empty()
            || result.owner_display_name.size() > 1024 || result.title.size() > 512) {
        return result;
    }
    result.participant_count = static_cast<int>(*number);
    std::set<std::string> users;
    for (const auto& value : *participants->as_array()) {
        const auto* participant = value.as_object();
        if (!participant) {
            return result;
        }
        const auto* user_id = find_member(*participant, "user_id");
        const auto* display_name = find_member(*participant, "display_name");
        if (!user_id || !user_id->is_string() || user_id->as_string()->empty()
                || !display_name || !display_name->is_string() || display_name->as_string()->size() > 1024
                || !users.insert(*user_id->as_string()).second) {
            return result;
        }
        result.participants.push_back({*user_id->as_string(), *display_name->as_string()});
    }
    result.media_available = extract_bool(*body, "media_available");
    result.error_code.clear();
    result.ok = true;
    return result;
}

backend::ConferenceResult ControlPlaneClient::join_conference(
        const std::string& conference_id, const std::string& link_token) {
    std::lock_guard lock(conference_membership_mutex_);
    auto result = parse_conference_response(send_and_wait("conference_join_request",
        "{\"conference_id\":" + quote(conference_id) + ",\"link_token\":" + quote(link_token) + "}"));
    claim_conference_membership(result);
    return result;
}

void ControlPlaneClient::bind_authenticated_session(const std::string& session_id, const std::string& user_id) {
    std::lock_guard lock(conference_membership_mutex_);
    if (session_id != session_id_ || user_id != user_id_) {
        push_subscriptions_.clear();
        conference_memberships_.clear();
        ++contacts_change_sequence_;
        ++story_feed_change_sequence_;
        ++conversation_calls_change_sequence_;
    }
    session_id_ = session_id;
    user_id_ = user_id;
    push_session_bound_ = !session_id.empty() && !user_id.empty();
}

void ControlPlaneClient::claim_conference_membership(backend::ConferenceResult& result) {
    if (!result.ok || result.ended) {
        return;
    }
    if (std::none_of(result.participants.begin(), result.participants.end(),
            [this](const auto& member) { return member.user_id == user_id_; })) {
        result.ok = false;
        result.error_code = "bad_response";
        return;
    }
    auto& membership = conference_memberships_[result.conference_id];
    if (membership.session_id != session_id_) {
        membership = {session_id_, {}};
    }
    ++next_conference_membership_id_;
    if (!next_conference_membership_id_) {
        ++next_conference_membership_id_;
    }
    result.local_membership_id = next_conference_membership_id_;
    membership.claims.insert(result.local_membership_id);
}

backend::ConferenceResult ControlPlaneClient::create_conference_link(const std::string& title) {
    return parse_conference_response(send_and_wait("conference_create_request",
        "{\"title\":" + quote(title) + ",\"join_creator\":false}"));
}

backend::ConferenceResult ControlPlaneClient::rotate_conference_link(
        const std::string& conference_id, long long revision) {
    return parse_conference_response(send_and_wait("conference_rotate_link_request",
        "{\"conference_id\":" + quote(conference_id) + ",\"revision\":" + std::to_string(revision) + "}"));
}

backend::ConferenceMembershipResult ControlPlaneClient::get_conference_membership(const std::string& conference_id) {
    backend::ConferenceMembershipResult result;
    const auto response = send_and_wait("conference_membership_request",
        "{\"conference_id\":" + quote(conference_id) + "}");
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto payload = parse_payload(*response);
    if (!payload || extract_type(*response) != "conference_membership") {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    const auto* membership = find_member(*payload, "member_here");
    const auto* value = membership ? std::get_if<bool>(&membership->storage) : nullptr;
    result.conference_id = extract_string(*payload, "conference_id");
    if (!value || result.conference_id != conference_id) {
        result.error_code = "bad_response";
        return result;
    }
    result.member_here = *value;
    result.ok = true;
    return result;
}

backend::ConferenceResult ControlPlaneClient::get_conference(const std::string& conference_id) {
    std::lock_guard lock(conference_membership_mutex_);
    auto result = parse_conference_response(send_and_wait("conference_get_request",
        "{\"conference_id\":" + quote(conference_id) + "}"));
    if ((result.ok && result.ended) || result.error_code == "unknown_call"
            || result.error_code == "invalid_session") {
        conference_memberships_.erase(conference_id);
    }
    return result;
}

backend::ConferenceResult ControlPlaneClient::leave_conference(const std::string& conference_id) {
    std::lock_guard lock(conference_membership_mutex_);
    conference_memberships_.erase(conference_id);
    return parse_conference_response(send_and_wait("conference_leave_request",
        "{\"conference_id\":" + quote(conference_id) + "}"));
}

backend::AckResult ControlPlaneClient::release_conference_membership(
        const std::string& conference_id, std::uint64_t local_membership_id) {
    std::lock_guard lock(conference_membership_mutex_);
    const auto found = conference_memberships_.find(conference_id);
    if (found == conference_memberships_.end() || found->second.session_id != session_id_
            || !found->second.claims.erase(local_membership_id)) {
        return {true, {}, {}};
    }
    if (!found->second.claims.empty()) {
        return {true, {}, {}};
    }
    conference_memberships_.erase(found);
    const auto result = parse_conference_response(send_and_wait("conference_leave_request",
        "{\"conference_id\":" + quote(conference_id) + "}"));
    return {result.ok, result.error_code, result.error_message};
}

backend::ConferenceResult ControlPlaneClient::update_conference_media_state(const std::string& conference_id,
                                                                            long long media_sequence, bool muted,
                                                                            bool camera_enabled) {
    std::lock_guard lock(conference_membership_mutex_);
    auto result = parse_conference_response(send_and_wait(
        "conference_media_state_request", "{\"conference_id\":" + quote(conference_id) +
                                              ",\"media_sequence\":" + std::to_string(media_sequence) +
                                              ",\"muted\":" + (muted ? "true" : "false") +
                                              ",\"camera_enabled\":" + (camera_enabled ? "true" : "false") + "}"));
    if (result.ok) {
        const auto member =
            std::find_if(result.participants.begin(), result.participants.end(), [this](const auto& participant) {
                return participant.user_id == user_id_;
            });
        if (result.conference_id != conference_id || !result.media_state_supported || !result.membership_known ||
            !result.member_here || member == result.participants.end() || !member->media_state_known ||
            member->media_sequence != media_sequence || member->muted != muted ||
            member->camera_enabled != camera_enabled) {
            result.ok = false;
            result.error_code = "bad_response";
        }
    }
    return result;
}

backend::ConferenceMediaResult ControlPlaneClient::conference_media_rendezvous(
        const std::string& conference_id, bool restart_media) {
    backend::ConferenceMediaResult result;
    const auto response = send_and_wait("conference_rendezvous_request",
        "{\"conference_id\":" + quote(conference_id)
        + ",\"restart_media\":" + (restart_media ? "true}" : "false}"));
    if (!response) {
        result.error_code = "transport_error";
        return result;
    }
    const auto payload = parse_payload(*response);
    if (!payload || extract_type(*response) != "conference_rendezvous_info") {
        if (payload && extract_type(*response) == "error") {
            result.error_code = extract_string(*payload, "code");
            result.error_message = extract_string(*payload, "message");
        } else {
            result.error_code = "bad_response";
        }
        return result;
    }
    result.conference_id = extract_string(*payload, "conference_id");
    const auto* peers = find_member(*payload, "peers");
    if (result.conference_id != conference_id || !peers || !peers->is_array()
            || peers->as_array()->size() > 15) {
        result.error_code = "bad_response";
        return result;
    }
    std::set<std::string> users;
    std::set<std::string> routes;
    for (const auto& value : *peers->as_array()) {
        const auto* row = value.as_object();
        if (!row) {
            result.error_code = "bad_response";
            return result;
        }
        backend::ConferenceMediaPeer peer;
        peer.peer_user_id = extract_string(*row, "peer_user_id");
        auto& route = peer.route;
        route.call_id = extract_string(*row, "route_id");
        route.endpoint = extract_string(*row, "relay_endpoint");
        route.key_b64 = extract_string(*row, "relay_key_b64");
        route.sender_id = extract_string(*row, "relay_sender_id");
        route.recipient_id = extract_string(*row, "relay_recipient_id");
        route.registration = extract_string(*row, "relay_registration");
        const auto prefix = "call-media-" + route.call_id;
        const bool matched = (route.sender_id == prefix + "-a" && route.recipient_id == prefix + "-b")
            || (route.sender_id == prefix + "-b" && route.recipient_id == prefix + "-a");
        if (peer.peer_user_id.empty() || peer.peer_user_id == user_id_ || route.call_id.empty()
                || route.endpoint.empty() || route.key_b64.size() != 44 || route.registration.size() != 32
                || !matched || !users.insert(peer.peer_user_id).second || !routes.insert(route.call_id).second) {
            result.error_code = "bad_response";
            return result;
        }
        route.ok = true;
        result.peers.push_back(std::move(peer));
    }
    result.ok = true;
    return result;
}

backend::ConferenceResult ControlPlaneClient::end_conference(const std::string& conference_id, long long revision) {
    std::lock_guard lock(conference_membership_mutex_);
    auto result = parse_conference_response(send_and_wait("conference_end_request",
        "{\"conference_id\":" + quote(conference_id) + ",\"revision\":" + std::to_string(revision) + "}"));
    if (result.ok || result.error_code == "call_already_terminal" || result.error_code == "unknown_call") {
        conference_memberships_.erase(conference_id);
    }
    return result;
}

backend::ConferenceResult ControlPlaneClient::revoke_conference_link(
        const std::string& conference_id, long long revision) {
    return parse_conference_response(send_and_wait("conference_revoke_link_request",
        "{\"conference_id\":" + quote(conference_id) + ",\"revision\":" + std::to_string(revision) + "}"));
}

backend::CallHistoryResult ControlPlaneClient::list_call_history(const std::string& before, int limit) {
    backend::CallHistoryResult result;
    const auto response = send_and_wait("call_history_list_request",
        "{\"before\":" + quote(before) + ",\"limit\":" + std::to_string(limit) + "}");
    if (!response) { result.error_code = "transport_error"; return result; }
    const auto payload = parse_payload(*response);
    if (extract_type(*response) != "call_history_response" || !payload) {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    const auto* entries = find_member(*payload, "entries");
    if (!entries || !entries->is_array()) { result.error_code = "bad_response"; return result; }
    for (const auto& value : *entries->as_array()) {
        const auto* row = value.as_object();
        if (!row) continue;
        backend::CallHistoryEntry entry;
        entry.call_id = extract_string(*row, "call_id");
        entry.peer_user_id = extract_string(*row, "peer_user_id");
        entry.peer_display_name = extract_string(*row, "peer_display_name");
        entry.outgoing = extract_bool(*row, "outgoing");
        entry.kind = extract_string(*row, "kind");
        entry.outcome = extract_string(*row, "outcome");
        entry.started_at_ms = extract_number(*row, "started_at_ms");
        entry.duration_ms = extract_number(*row, "duration_ms");
        const auto conversation = extract_string(*row, "conversation_id");
        const auto message = extract_string(*row, "message_id");
        if (!conversation.empty() && !message.empty() && conversation.size() <= 256 && message.size() <= 256
            && conversation.find('\0') == std::string::npos && message.find('\0') == std::string::npos) {
            entry.conversation_id = conversation;
            entry.message_id = message;
        }
        entry.ended_at_ms = extract_number(*row, "ended_at_ms");
        entry.message_version = extract_number(*row, "message_version");
        if (!entry.call_id.empty() && !entry.peer_user_id.empty()) result.entries.push_back(std::move(entry));
    }
    result.next_before = extract_string(*payload, "next_before");
    result.ok = true;
    return result;
}

AckResult ControlPlaneClient::delete_call_history(const std::string& call_id, bool delete_all, bool for_everyone) {
    const std::string payload = "{\"call_id\":" + quote(call_id) + ",\"delete_all\":"
        + (delete_all ? "true" : "false") + ",\"for_everyone\":" + (for_everyone ? "true}" : "false}");
    return parse_ack_response(send_and_wait("call_history_delete_request", payload), "call_history_changed");
}

AckResult ControlPlaneClient::delete_call_history_entries(const std::vector<std::string>& call_ids,
                                                          bool for_everyone) {
    if (call_ids.empty() || call_ids.size() > 10'000
        || std::any_of(call_ids.begin(), call_ids.end(), [](const auto& id) {
               return id.empty() || id.size() > 128;
           })) {
        return {false, "invalid_registration_payload", "Choose valid call history entries."};
    }
    const std::set<std::string> expected(call_ids.begin(), call_ids.end());
    if (expected.size() != call_ids.size()) {
        return {false, "invalid_registration_payload", "Choose unique call history entries."};
    }
    const std::vector<std::string> canonical(expected.begin(), expected.end());
    const auto key = quote(user_id_) + ":call_history_delete:" + quote_string_array(canonical)
        + (for_everyone ? ":everyone" : ":account");
    const auto request_id = mutation_requests_->acquire(key);
    if (!request_id) {
        return {false, "rate_limited", "Could not start another pending deletion. Try again later."};
    }
    const auto response = send_and_wait("call_history_delete_request",
        "{\"call_ids\":" + quote_string_array(call_ids) + ",\"request_id\":" + quote(*request_id)
        + ",\"for_everyone\":" + (for_everyone ? "true}" : "false}"));
    auto result = parse_ack_response(response, "call_history_changed");
    if (!result.ok) {
        if (result.error_code == "unknown_call" || result.error_code == "invalid_input_payload"
            || result.error_code == "invalid_registration_payload" || result.error_code == "conversation_permission_denied") {
            mutation_requests_->complete(key, *request_id);
        }
        return result;
    }
    const auto body = response ? parse_payload(*response) : std::nullopt;
    const auto* removed = body ? find_member(*body, "removed_call_ids") : nullptr;
    if (!removed || !removed->is_array()) {
        return {false, "bad_response", "The server did not confirm the selected calls."};
    }
    std::set<std::string> actual;
    for (const auto& value : *removed->as_array()) {
        if (!value.is_string() || !actual.insert(*value.as_string()).second) {
            return {false, "bad_response", "The server returned invalid call identifiers."};
        }
    }
    if (actual != expected) {
        return {false, "bad_response", "The server did not confirm the complete selection."};
    }
    const auto* echoed = find_member(*body, "request_id");
    if (echoed && (!echoed->is_string() || *echoed->as_string() != *request_id)) {
        return {false, "bad_response", "The server confirmed a different deletion request."};
    }
    mutation_requests_->complete(key, *request_id);
    return result;
}

backend::ChatFoldersResult parse_chat_folders_event(const std::string& response) {
    backend::ChatFoldersResult result;
    const auto payload = parse_payload(response);
    if (extract_type(response) != "chat_folders_response" || !payload) {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    const auto* rows = find_member(*payload, "folders");
    if (!rows || !rows->is_array()) { result.error_code = "bad_response"; return result; }
    const auto strings = [](const JsonObject& object, const char* name) {
        std::vector<std::string> result;
        if (const auto* field = find_member(object, name); field && field->is_array()) {
            for (const auto& entry : *field->as_array()) if (entry.is_string()) result.push_back(*entry.as_string());
        }
        return result;
    };
    for (const auto& row : *rows->as_array()) {
        const auto* object = row.as_object();
        if (!object) continue;
        backend::ChatFolder folder;
        folder.id = extract_string(*object, "folder_id");
        folder.name = extract_string(*object, "name");
        folder.categories = strings(*object, "categories");
        folder.included = strings(*object, "included_conversation_ids");
        folder.excluded = strings(*object, "excluded_conversation_ids");
        folder.exclude_archived = extract_bool(*object, "exclude_archived", true);
        folder.exclude_read = extract_bool(*object, "exclude_read");
        folder.exclude_muted = extract_bool(*object, "exclude_muted");
        if (!folder.id.empty() && !folder.name.empty()) result.folders.push_back(std::move(folder));
    }
    result.revision = extract_number(*payload, "revision");
    result.ok = true;
    return result;
}

backend::ChatFoldersResult ControlPlaneClient::get_chat_folders() {
    const auto response = send_and_wait("chat_folders_get_request", "{}");
    if (!response) return {false, 0, {}, "transport_error", {}};
    return parse_chat_folders_event(*response);
}

backend::ChatFoldersResult ControlPlaneClient::set_chat_folders(
    long long revision, const std::vector<backend::ChatFolder>& folders) {
    std::string payload = "{\"expected_revision\":" + std::to_string(revision) + ",\"folders\":[";
    const char* separator = "";
    for (const auto& folder : folders) {
        payload += separator;
        separator = ",";
        payload += "{\"folder_id\":" + quote(folder.id) + ",\"name\":" + quote(folder.name)
            + ",\"categories\":" + quote_string_array(folder.categories)
            + ",\"included_conversation_ids\":" + quote_string_array(folder.included)
            + ",\"excluded_conversation_ids\":" + quote_string_array(folder.excluded)
            + ",\"exclude_archived\":" + (folder.exclude_archived ? "true" : "false")
            + ",\"exclude_read\":" + (folder.exclude_read ? "true" : "false")
            + ",\"exclude_muted\":" + (folder.exclude_muted ? "true}" : "false}");
    }
    payload += "]}";
    const auto response = send_and_wait("chat_folders_update_request", payload);
    if (!response) return {false, 0, {}, "transport_error", {}};
    return parse_chat_folders_event(*response);
}

backend::ArchiveSettingsResult parse_archive_settings_event(const std::string& response) {
    backend::ArchiveSettingsResult result;
    const auto payload = parse_payload(response);
    if (extract_type(response) != "archive_settings_response" || !payload) {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    result.revision = extract_number(*payload, "revision");
    result.unarchive_policy = extract_string(*payload, "unarchive_policy");
    result.archive_and_mute = extract_bool(*payload, "archive_and_mute");
    result.ok = result.unarchive_policy == "any_unmuted" || result.unarchive_policy == "not_in_folders_unmuted"
        || result.unarchive_policy == "none";
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::ArchiveSettingsResult ControlPlaneClient::get_archive_settings() {
    const auto response = send_and_wait("archive_settings_get_request", "{}");
    if (!response) return {{false, "transport_error", {}}, 0, {}, false};
    return parse_archive_settings_event(*response);
}

backend::ArchiveSettingsResult ControlPlaneClient::set_archive_settings(long long revision, const std::string& policy,
                                                                        bool archive_and_mute) {
    const std::string payload = "{\"expected_revision\":" + std::to_string(revision)
        + ",\"unarchive_policy\":" + quote(policy) + ",\"archive_and_mute\":" + (archive_and_mute ? "true}" : "false}");
    const auto response = send_and_wait("archive_settings_update_request", payload);
    if (!response) return {{false, "transport_error", {}}, 0, {}, false};
    return parse_archive_settings_event(*response);
}

backend::ScheduledMessagesResult parse_scheduled_messages_event(const std::string& response) {
    backend::ScheduledMessagesResult result;
    const auto payload = parse_payload(response);
    if (extract_type(response) != "scheduled_messages_response" || !payload) {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    auto conversation = parse_conversation_descriptor(*payload);
    if (!conversation) {
        result.error_code = "bad_response";
        return result;
    }
    result.conversation_id = std::move(conversation->conversation_id);
    result.messages = std::move(conversation->messages);
    result.revision = extract_number(*payload, "revision");
    result.ok = !result.conversation_id.empty();
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::ScheduledMessagesResult ControlPlaneClient::list_scheduled_messages(const std::string& conversation_id) {
    const auto response = send_and_wait("scheduled_messages_list_request", "{\"conversation_id\":" + quote(conversation_id) + "}");
    if (!response) return {{false, "transport_error", {}}, {}, {}, 0};
    return parse_scheduled_messages_event(*response);
}

namespace {
MessageResult parse_scheduled_mutation(const std::optional<std::string>& response) {
    MessageResult result;
    if (!response) { result.error_code = "transport_error"; return result; }
    const auto payload = parse_payload(*response);
    if (extract_type(*response) != "message_deliver" || !payload) {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    fill_message_result(result, *payload);
    result.ok = !result.message_id.empty();
    if (!result.ok) result.error_code = "bad_response";
    return result;
}
}  // namespace

MessageResult ControlPlaneClient::reschedule_pending_message(
    const std::string& conversation_id, const std::string& message_id, long long due_at_ms) {
    return reschedule_pending_message(conversation_id, message_id, due_at_ms, std::nullopt);
}

MessageResult ControlPlaneClient::reschedule_pending_message(const std::string& conversation_id,
                                                             const std::string& message_id, long long due_at_ms,
                                                             std::optional<int> schedule_repeat_period) {
    if (schedule_repeat_period) {
        const backend::MessageSendOptions options{{}, false, due_at_ms, *schedule_repeat_period};
        if (!backend::valid_message_send_options(options)) {
            MessageResult result;
            result.error_code = "invalid_send_options";
            return result;
        }
        const auto support = check_send_support(options, SendCapabilityMode::RepeatOnly);
        if (!support.ok) {
            MessageResult result;
            result.error_code = support.error_code;
            result.error_message = support.error_message;
            return result;
        }
    }
    std::string payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id) +
                          ",\"scheduled_at_ms\":" + std::to_string(due_at_ms);
    if (schedule_repeat_period) {
        payload += ",\"schedule_repeat_period\":" + std::to_string(*schedule_repeat_period);
    }
    payload += '}';
    return parse_scheduled_mutation(send_and_wait("scheduled_message_reschedule_request", payload));
}

MessageResult ControlPlaneClient::send_pending_message_now(const std::string& conversation_id, const std::string& message_id) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"message_id\":" + quote(message_id) + "}";
    return parse_scheduled_mutation(send_and_wait("scheduled_message_send_now_request", payload));
}

backend::ConversationHistoryResult parse_conversation_history_event(const std::string& response) {
    backend::ConversationHistoryResult result;
    const auto payload = parse_payload(response);
    const auto type = extract_type(response);
    if ((type != "saved_messages_history_updated" && type != "conversation_history_updated") || !payload) {
        capture_error(result, payload ? &*payload : nullptr, "bad_response");
        return result;
    }
    result.conversation_id = extract_string(*payload, "conversation_id");
    result.removed = extract_bool(*payload, "removed");
    if (const auto* conversation = find_member(*payload, "conversation"); conversation && conversation->is_object()) {
        result.conversation = parse_conversation_descriptor(*conversation->as_object());
    }
    result.ok = !result.conversation_id.empty() && (result.removed ||
        (result.conversation && result.conversation->conversation_id == result.conversation_id));
    if (!result.ok) result.error_code = "bad_response";
    return result;
}

backend::ConversationHistoryResult ControlPlaneClient::clear_saved_messages(const std::string& conversation_id, bool remove) {
    const auto response = send_and_wait("saved_messages_history_update_request", "{\"conversation_id\":" + quote(conversation_id)
        + ",\"remove_conversation\":" + (remove ? "true}" : "false}"));
    if (!response) return {{false, "transport_error", {}}, {}, false, std::nullopt};
    return parse_conversation_history_event(*response);
}

backend::ConversationHistoryResult ControlPlaneClient::update_conversation_history(
    const std::string& conversation_id, bool remove, bool for_everyone) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id)
        + ",\"remove_conversation\":" + (remove ? "true" : "false")
        + ",\"for_everyone\":" + (for_everyone ? "true}" : "false}");
    const auto response = send_and_wait("conversation_history_update_request", payload);
    if (!response) return {{false, "transport_error", {}}, {}, false, std::nullopt};
    return parse_conversation_history_event(*response);
}

backend::ConversationHistoryResult ControlPlaneClient::delete_channel(const std::string& conversation_id) {
    const std::string payload = "{\"conversation_id\":" + quote(conversation_id) + ",\"confirmed\":true}";
    const auto response = send_and_wait("channel_delete_request", payload);
    if (!response) return {{false, "transport_error", {}}, {}, false, std::nullopt};
    return parse_conversation_history_event(*response);
}

backend::AutoDeleteResult parse_auto_delete_response(const std::optional<std::string>& response) {
    if (!response) return {{false, "transport_error", {}}, 0};
    const auto payload = parse_payload(*response);
    if (!payload) return {{false, "bad_response", {}}, 0};
    if (extract_type(*response) != "auto_delete_response") {
        return {{false, extract_string(*payload, "code"), extract_string(*payload, "message")}, 0};
    }
    return {{true, {}, {}}, static_cast<int>(extract_number(*payload, "seconds"))};
}

backend::AutoDeleteResult ControlPlaneClient::auto_delete(const std::string& conversation_id, std::optional<int> seconds) {
    auto payload = "{\"conversation_id\":" + quote(conversation_id);
    if (seconds) payload += ",\"seconds\":" + std::to_string(*seconds);
    return parse_auto_delete_response(send_and_wait("auto_delete_request", payload + "}"));
}

backend::AutoDeleteResult ControlPlaneClient::apply_default_auto_delete(const std::vector<std::string>& conversation_ids) {
    return parse_auto_delete_response(send_and_wait("auto_delete_request",
        "{\"conversation_ids\":" + quote_string_array(conversation_ids) + "}"));
}

RemoteInputAckResult ControlPlaneClient::remote_input_event(
    const std::string& remote_session_id,
    const std::string& kind,
    const std::string& data_json) {
    RemoteInputAckResult result;
    const std::string body = data_json.empty() ? std::string("{}") : data_json;
    const std::string payload =
        "{\"remote_session_id\":" + quote(remote_session_id)
        + ",\"kind\":" + quote(kind)
        + ",\"data\":" + body + "}";
    auto response = send_and_wait("remote_input_event", payload);
    if (!response) { result.error_code = "transport_error"; return result; }
    auto payload_obj = parse_payload(*response);
    const std::string type = extract_type(*response);
    if (type != "remote_input_ack" || !payload_obj) {
        capture_error(result, payload_obj ? &*payload_obj : nullptr, "bad_response");
        return result;
    }
    result.ok = true;
    result.remote_session_id = extract_string(*payload_obj, "remote_session_id");
    result.sequence = static_cast<int>(extract_number(*payload_obj, "sequence"));
    result.kind = extract_string(*payload_obj, "kind");
    return result;
}

static std::optional<media::GifItem> read_gif_item(const JsonObject& body) {
    const auto* saved = find_member(body, "saved");
    const auto document = read_document_media(body);
    if (!saved || !std::holds_alternative<bool>(saved->storage) || !document) {
        return {};
    }
    media::GifItem item;
    item.id = extract_string(body, "id");
    item.attachment_id = extract_string(body, "attachment_id");
    item.filename = extract_string(body, "filename");
    item.mime_type = extract_string(body, "mime_type");
    item.document = *document;
    item.saved = extract_bool(body, "saved");
    return media::valid_gif_item(item) ? std::optional(item) : std::nullopt;
}

static media::GifPage read_gif_page(const std::optional<std::string>& response,
    const media::GifRequest& request, std::string_view response_type) {
    media::GifPage result;
    result.request = request;
    AckResult status;
    const auto body = parse_domain_response(response, response_type, status);
    result.error = status.error_message.empty() ? "The GIF catalogue could not be loaded." : status.error_message;
    if (!body || extract_string(*body, "user_id") != request.actor) {
        return result;
    }
    long long revision = 0;
    const auto scope = extract_string(*body, "scope");
    const auto* rows = find_member(*body, "items");
    const auto* offset = find_member(*body, "next_offset");
    if (scope.empty() || scope.size() > 512 || !domain_nonnegative_integer(*body, "revision", revision)
        || revision == 0 || !rows || !rows->is_array() || rows->as_array()->size() > 4096
        || !offset || !std::holds_alternative<std::string>(offset->storage)) {
        return result;
    }
    const auto next = extract_string(*body, "next_offset");
    if (next.size() > 4096 || (response_type == "gif_catalog_response" && request.query.empty() && !next.empty())) {
        return result;
    }
    std::vector<media::GifItem> items;
    std::set<std::string> ids;
    for (const auto& value : *rows->as_array()) {
        const auto* row = value.as_object();
        const auto item = row ? read_gif_item(*row) : std::nullopt;
        if (!item || !ids.insert(item->id).second
            || (response_type == "gif_catalog_response" && request.query.empty() && !item->saved)) {
            return result;
        }
        items.push_back(*item);
    }
    result.scope = scope;
    result.revision = static_cast<std::uint64_t>(revision);
    result.items = std::move(items);
    result.next_offset = next;
    result.error.clear();
    result.state = media::GifState::Ready;
    return result;
}

media::GifPage ControlPlaneClient::gif_catalog_query(const media::GifRequest& request) {
    if (request.actor.empty() || request.actor.size() > 512 || request.query.size() > 4096
        || request.offset.size() > 4096) {
        media::GifPage result;
        result.request = request;
        result.error = "Invalid GIF catalogue request.";
        return result;
    }
    const auto payload = "{\"actor\":" + quote(request.actor) + ",\"query\":" + quote(request.query)
        + ",\"offset\":" + quote(request.offset) + '}';
    return read_gif_page(send_and_wait("gif_catalog_request", payload), request, "gif_catalog_response");
}

std::optional<media::GifItem> ControlPlaneClient::gif_catalog_item(const std::string& actor,
    const std::string& scope, std::uint64_t revision, const std::string& id) {
    if (actor.empty() || actor.size() > 512 || scope.empty() || scope.size() > 512
        || !revision || revision > 9007199254740991ULL || id.empty() || id.size() > 512) {
        return {};
    }
    const auto payload = "{\"actor\":" + quote(actor) + ",\"scope\":" + quote(scope)
        + ",\"revision\":" + std::to_string(revision) + ",\"id\":" + quote(id) + '}';
    const auto page = read_gif_page(send_and_wait("gif_catalog_item_request", payload),
        media::GifRequest{actor, {}, {}, 1}, "gif_catalog_item_response");
    if (page.state != media::GifState::Ready || page.scope != scope || page.revision != revision
        || page.items.size() != 1 || page.items.front().id != id || !page.next_offset.empty()) {
        return {};
    }
    return page.items.front();
}

bool ControlPlaneClient::gif_catalog_set_saved(const std::string& actor, const std::string& scope,
    std::uint64_t revision, const media::GifItem& item, bool saved) {
    if (!media::valid_gif_item(item)) {
        return false;
    }
    const auto current = gif_catalog_item(actor, scope, revision, item.id);
    if (!current || *current != item) {
        return false;
    }
    const auto payload = "{\"actor\":" + quote(actor) + ",\"scope\":" + quote(scope)
        + ",\"revision\":" + std::to_string(revision) + ",\"id\":" + quote(item.id)
        + ",\"saved\":" + (saved ? "true" : "false") + '}';
    AckResult status;
    const auto body = parse_domain_response(send_and_wait("gif_library_update_request", payload),
        "gif_library_update_response", status);
    if (!body || extract_string(*body, "user_id") != actor || extract_string(*body, "scope") != scope) {
        return false;
    }
    const auto* saved_value = find_member(*body, "saved");
    const auto* changed = find_member(*body, "changed");
    long long updated = 0;
    if (!saved_value || !std::holds_alternative<bool>(saved_value->storage)
        || extract_bool(*body, "saved") != saved || !changed || !std::holds_alternative<bool>(changed->storage)
        || !domain_nonnegative_integer(*body, "revision", updated)) {
        return false;
    }
    const auto expected = revision + (extract_bool(*body, "changed") ? 1 : 0);
    if (static_cast<std::uint64_t>(updated) != expected) {
        return false;
    }
    if (extract_bool(*body, "changed")) {
        ++gif_catalog_change_sequence_;
    }
    return true;
}

static std::optional<media::StickerItem> read_sticker_item(const JsonObject& body,
    std::optional<media::StickerSetKind> set_kind) {
    const auto* favorite = find_member(body, "favorite");
    const auto document = read_document_media(body);
    long long size_bytes = 0;
    if (!favorite || !std::holds_alternative<bool>(favorite->storage) || !document
        || !domain_nonnegative_integer(body, "size_bytes", size_bytes)) {
        return {};
    }
    media::StickerItem item;
    item.id = extract_string(body, "id");
    item.attachment_id = extract_string(body, "attachment_id");
    item.filename = extract_string(body, "filename");
    item.mime_type = extract_string(body, "mime_type");
    item.document = *document;
    item.size_bytes = static_cast<std::uint64_t>(size_bytes);
    item.favorite = extract_bool(body, "favorite");
    const auto expected_kind = set_kind.value_or(document->sticker
        ? document->sticker->set_kind : media::StickerSetKind::Regular);
    return media::valid_sticker_item(item, expected_kind) ? std::optional(item) : std::nullopt;
}

static std::optional<media::StickerItem> read_sticker_item(const JsonObject& body) {
    return read_sticker_item(body, media::StickerSetKind::Regular);
}

static std::optional<media::OwnedEmojiStatusCollectible> read_status_collectible(const JsonObject& object) {
    media::OwnedEmojiStatusCollectible item;
    for (const auto& [name, output] : {std::pair{"id", &item.id}, {"title", &item.title},
                                     {"slug", &item.slug}}) {
        const auto* value = find_member(object, name);
        if (!value || !value->as_string()) {
            return std::nullopt;
        }
        *output = *value->as_string();
    }
    for (const auto& [name, output] : {std::pair{"model", &item.model}, {"pattern", &item.pattern}}) {
        const auto* value = find_member(object, name);
        const auto* asset = value ? value->as_object() : nullptr;
        auto parsed = asset ? read_sticker_item(*asset, media::StickerSetKind::Regular) : std::nullopt;
        if (!parsed && asset) {
            parsed = read_sticker_item(*asset, media::StickerSetKind::CustomEmoji);
        }
        if (!parsed) {
            return std::nullopt;
        }
        *output = *parsed;
    }
    for (const auto& [name, output] : {std::pair{"center_color", &item.center_color},
            {"edge_color", &item.edge_color}, {"pattern_color", &item.pattern_color},
            {"text_color", &item.text_color}}) {
        long long color = 0;
        if (!domain_nonnegative_integer(object, name, color) || color > 0xFFFFFF) {
            return std::nullopt;
        }
        *output = static_cast<std::uint32_t>(color);
    }
    return media::valid_emoji_status_collectibles({item}) ? std::optional(item) : std::nullopt;
}

static bool same_status_collectible(media::OwnedEmojiStatusCollectible left,
        media::OwnedEmojiStatusCollectible right) {
    left.model.favorite = right.model.favorite = false;
    left.pattern.favorite = right.pattern.favorite = false;
    return left == right;
}

static bool read_status_document(const JsonObject& body, std::optional<media::StickerItem>& document,
        std::optional<media::OwnedEmojiStatusCollectible>* collectible) {
    document.reset();
    if (collectible) {
        collectible->reset();
    }
    std::optional<media::OwnedEmojiStatusCollectible> owned;
    if (const auto* value = find_member(body, "collectible")) {
        const auto* object = value->as_object();
        owned = object ? read_status_collectible(*object) : std::nullopt;
        long long expiry = 0;
        const auto* text = find_member(body, "text");
        if (!owned || !domain_nonnegative_integer(body, "expires_at_ms", expiry)
                || !text || !text->as_string() || !text->as_string()->empty()) {
            return false;
        }
    }
    const auto* entry = find_member(body, "document");
    if (!entry || std::holds_alternative<std::nullptr_t>(entry->storage)) {
        return !owned;
    }
    const auto* object = entry->as_object();
    if (!object) {
        return false;
    }
    const auto kind = owned ? owned->model.document.sticker->set_kind : media::StickerSetKind::CustomEmoji;
    document = read_sticker_item(*object, kind);
    if (!document || (owned && *document != owned->model)) {
        return false;
    }
    if (collectible) {
        *collectible = std::move(owned);
    }
    return true;
}

media::StickerPage ControlPlaneClient::sticker_catalog_query(const media::StickerRequest& request) {
    media::StickerPage result;
    result.request = request;
    result.error = "The sticker catalogue could not be loaded.";
    if (request.actor.empty() || request.actor.size() > 512 || request.query.size() > 4096
        || request.set_id.size() > 512 || request.offset.size() > 4096
        || (!request.query.empty() && !request.set_id.empty())
        || (request.set_kind != media::StickerSetKind::Regular
            && request.set_kind != media::StickerSetKind::CustomEmoji)) {
        return result;
    }
    auto payload = "{\"actor\":" + quote(request.actor) + ",\"query\":" + quote(request.query)
        + ",\"set_id\":" + quote(request.set_id) + ",\"offset\":" + quote(request.offset);
    if (request.set_kind == media::StickerSetKind::CustomEmoji) {
        payload += ",\"set_kind\":\"custom_emoji\"";
    }
    payload += '}';
    AckResult status;
    const auto body = parse_domain_response(send_and_wait("sticker_catalog_request", payload),
        "sticker_catalog_response", status);
    long long revision = 0;
    if (!body || extract_string(*body, "user_id") != request.actor
        || !domain_nonnegative_integer(*body, "revision", revision) || !revision) {
        return result;
    }
    const auto scope = extract_string(*body, "scope");
    const auto* groups = find_member(*body, "groups");
    const auto* offset = find_member(*body, "next_offset");
    if (scope.empty() || scope.size() > 512 || !groups || !groups->is_array()
        || groups->as_array()->size() > 512 || !offset
        || !std::holds_alternative<std::string>(offset->storage)
        || extract_string(*body, "next_offset").size() > 4096) {
        return result;
    }
    std::vector<media::StickerGroup> decoded;
    std::size_t total = 0;
    for (const auto& value : *groups->as_array()) {
        const auto* row = value.as_object();
        if (!row) {
            return result;
        }
        const auto kind = extract_string(*row, "kind");
        const auto* installed = find_member(*row, "installed");
        const auto* items = find_member(*row, "items");
        if ((kind != "favorites" && kind != "recent" && kind != "pack")
            || !installed || !std::holds_alternative<bool>(installed->storage)
            || !items || !items->is_array() || items->as_array()->size() > 8192
            || (total += items->as_array()->size()) > 8192) {
            return result;
        }
        media::StickerGroup group;
        group.kind = kind == "favorites" ? media::StickerGroupKind::Favorites
            : kind == "recent" ? media::StickerGroupKind::Recent : media::StickerGroupKind::Pack;
        group.id = extract_string(*row, "id");
        group.title = extract_string(*row, "title");
        group.installed = extract_bool(*row, "installed");
        for (const auto& entry : *items->as_array()) {
            const auto* object = entry.as_object();
            const auto item = object ? read_sticker_item(*object, request.set_kind) : std::nullopt;
            if (!item) {
                return result;
            }
            group.items.push_back(*item);
        }
        decoded.push_back(std::move(group));
    }
    if (!media::valid_sticker_groups(decoded, request.set_kind)) {
        return result;
    }
    result.state = media::StickerCatalogState::Ready;
    result.scope = scope;
    result.revision = static_cast<std::uint64_t>(revision);
    result.next_offset = extract_string(*body, "next_offset");
    result.groups = std::move(decoded);
    result.error.clear();
    return result;
}

backend::EmojiStatusCatalog ControlPlaneClient::emoji_status_catalog(const std::string& actor) {
    backend::EmojiStatusCatalog result;
    result.user_id = actor;
    if (actor.empty() || actor.size() > 512 || actor.find('\0') != std::string::npos) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    const auto body = parse_domain_response(send_and_wait("emoji_status_catalog_request",
        "{\"actor\":" + quote(actor) + '}'), "emoji_status_catalog_response", result);
    if (!body) {
        return result;
    }
    result.ok = false;
    result.error_code = "bad_response";
    result.error_message = "The emoji status catalogue could not be read.";
    long long revision = 0, status_revision = 0, expiry = 0;
    const auto* status_value = find_member(*body, "status");
    const auto* status = status_value ? status_value->as_object() : nullptr;
    const auto* current = find_member(*body, "current_item");
    const auto scope = extract_string(*body, "scope");
    if (extract_string(*body, "user_id") != actor || scope.empty() || scope.size() > 512
            || !domain_nonnegative_integer(*body, "revision", revision) || !revision
            || revision > 9007199254740991LL || !status || !current) {
        return result;
    }
    const auto* text = find_member(*status, "text");
    const auto* premium = find_member(*status, "premium");
    if (!text || !std::holds_alternative<std::string>(text->storage)
            || extract_string(*status, "text").size() > 128
            || !premium || !std::holds_alternative<bool>(premium->storage)
            || !domain_nonnegative_integer(*status, "revision", status_revision)
            || status_revision > 2147483647LL
            || !domain_nonnegative_integer(*status, "expires_at_ms", expiry)
            || !read_status_document(*status, result.status.document, &result.status.collectible)) {
        return result;
    }
    const auto read_list = [&](const char* name, std::size_t limit, std::vector<media::StickerItem>& output,
            media::StickerSetKind kind = media::StickerSetKind::CustomEmoji, bool optional = false) {
        const auto* value = find_member(*body, name);
        if (!value && optional) {
            return true;
        }
        if (!value || !value->is_array() || value->as_array()->size() > limit) {
            return false;
        }
        for (const auto& entry : *value->as_array()) {
            const auto* object = entry.as_object();
            const auto item = object ? read_sticker_item(*object, kind) : std::nullopt;
            if (!item) {
                return false;
            }
            output.push_back(*item);
        }
        return true;
    };
    if (!read_list("colored", 120, result.lists.colored)
            || !read_list("recent", 40, result.lists.recent)
            || !read_list("default", 120, result.lists.defaults)
            || !read_list("generic_effects", 120, result.lists.generic_effects,
                media::StickerSetKind::Regular, true)) {
        return result;
    }
    if (!std::holds_alternative<std::nullptr_t>(current->storage)) {
        const auto* object = current->as_object();
        result.lists.current = object ? read_sticker_item(*object, media::StickerSetKind::CustomEmoji) : std::nullopt;
        if (!result.lists.current) {
            return result;
        }
    }
    if (result.lists.current.has_value() != (result.status.document.has_value() && !result.status.collectible)) {
        return result;
    }
    if (result.lists.current) {
        auto canonical = *result.lists.current;
        canonical.favorite = false;
        if (canonical != *result.status.document) {
            return result;
        }
    }
    const auto* owned = find_member(*body, "collectibles");
    const auto* owned_revision_value = find_member(*body, "collectibles_revision");
    long long owned_revision = 0;
    if (owned || owned_revision_value) {
        if (!owned || !owned->is_array() || owned->as_array()->size() > 120
                || !domain_nonnegative_integer(*body, "collectibles_revision", owned_revision)
                || owned_revision > 9007199254740991LL || (!owned->as_array()->empty() && !owned_revision)) {
            return result;
        }
        for (const auto& entry : *owned->as_array()) {
            const auto* object = entry.as_object();
            const auto item = object ? read_status_collectible(*object) : std::nullopt;
            if (!item) {
                return result;
            }
            result.collectibles.push_back(*item);
        }
        result.collectibles_revision = static_cast<std::uint64_t>(owned_revision);
    }
    if (!media::valid_emoji_status_collectibles(result.collectibles, result.lists)) {
        return result;
    }
    const auto owned_matches = [&](const media::OwnedEmojiStatusCollectible& item) {
        return std::any_of(result.collectibles.begin(), result.collectibles.end(), [&](const auto& candidate) {
            return same_status_collectible(item, candidate);
        });
    };
    if (result.status.collectible && !owned_matches(*result.status.collectible)) {
        return result;
    }
    if (const auto* recent = find_member(*body, "recent_statuses")) {
        if (!recent->is_array() || recent->as_array()->size() > 40) {
            return result;
        }
        std::set<std::pair<bool, std::string>> seen;
        for (const auto& value : *recent->as_array()) {
            const auto* entry = value.as_object();
            if (!entry || entry->size() != 1) {
                return result;
            }
            media::EmojiStatusRecentEntry item;
            if (const auto* value = find_member(*entry, "collectible")) {
                const auto* object = value->as_object();
                item.collectible = object ? read_status_collectible(*object) : std::nullopt;
                if (!item.collectible || !owned_matches(*item.collectible)
                        || !seen.emplace(true, item.collectible->id).second) {
                    return result;
                }
            } else {
                if (!read_status_document(*entry, item.document) || !item.document
                        || !seen.emplace(false, item.document->id).second) {
                    return result;
                }
            }
            result.recent_statuses.push_back(std::move(item));
        }
    }
    if (!media::valid_emoji_status_recent(result.recent_statuses, result.collectibles, result.lists)) {
        return result;
    }
    result.scope = scope;
    result.revision = static_cast<std::uint64_t>(revision);
    result.status.text = extract_string(*status, "text");
    result.status.premium = extract_bool(*status, "premium");
    result.status.revision = static_cast<int>(status_revision);
    result.status.expires_at_ms = expiry;
    result.status.ok = true;
    result.ok = true;
    result.error_code.clear();
    result.error_message.clear();
    return result;
}

std::optional<media::StickerItem> ControlPlaneClient::sticker_catalog_item(const std::string& actor,
    const std::string& scope, std::uint64_t revision, const std::string& id) {
    if (actor.empty() || actor.size() > 512 || scope.empty() || scope.size() > 512
        || !revision || revision > 9007199254740991ULL || id.empty() || id.size() > 512) {
        return {};
    }
    const auto payload = "{\"actor\":" + quote(actor) + ",\"scope\":" + quote(scope)
        + ",\"revision\":" + std::to_string(revision) + ",\"id\":" + quote(id) + '}';
    AckResult status;
    const auto body = parse_domain_response(send_and_wait("sticker_catalog_item_request", payload),
        "sticker_catalog_item_response", status);
    long long actual_revision = 0;
    if (!body || extract_string(*body, "user_id") != actor || extract_string(*body, "scope") != scope
        || !domain_nonnegative_integer(*body, "revision", actual_revision)
        || static_cast<std::uint64_t>(actual_revision) != revision) {
        return {};
    }
    const auto* value = find_member(*body, "item");
    const auto* object = value ? value->as_object() : nullptr;
    const auto item = object ? read_sticker_item(*object, std::nullopt) : std::nullopt;
    return item && item->id == id ? item : std::nullopt;
}

media::StickerActionResult ControlPlaneClient::sticker_catalog_action(const media::StickerAction& action) {
    using Status = media::StickerActionStatus;
    std::string operation;
    switch (action.kind) {
    case media::StickerActionKind::SetFavorite: operation = "favorite"; break;
    case media::StickerActionKind::RemoveRecent: operation = "remove_recent"; break;
    case media::StickerActionKind::SetInstalled: operation = "install"; break;
    case media::StickerActionKind::RecordRecent: operation = "record_recent"; break;
    default: return {Status::Invalid, "Invalid sticker action."};
    }
    if (action.actor.empty() || action.actor.size() > 512 || action.scope.empty() || action.scope.size() > 512
        || !action.revision || action.revision > 9007199254740991ULL || action.id.empty() || action.id.size() > 512) {
        return {Status::Invalid, "Invalid sticker action context."};
    }
    const auto payload = "{\"actor\":" + quote(action.actor) + ",\"scope\":" + quote(action.scope)
        + ",\"revision\":" + std::to_string(action.revision) + ",\"id\":" + quote(action.id)
        + ",\"operation\":" + quote(operation) + ",\"enabled\":" + (action.enabled ? "true" : "false") + '}';
    AckResult status;
    const auto body = parse_domain_response(send_and_wait("sticker_library_update_request", payload),
        "sticker_library_update_response", status);
    if (!body) {
        return {status.error_code == "sticker_library_conflict" ? Status::Stale
            : status.error_code == "invalid_input_payload" || status.error_code == "unknown_attachment"
                ? Status::Invalid : Status::Unavailable, status.error_message};
    }
    const auto* changed = find_member(*body, "changed");
    const auto* enabled = find_member(*body, "enabled");
    long long revision = 0;
    if (extract_string(*body, "user_id") != action.actor || extract_string(*body, "scope") != action.scope
        || extract_string(*body, "id") != action.id || extract_string(*body, "operation") != operation
        || !changed || !std::holds_alternative<bool>(changed->storage)
        || !enabled || !std::holds_alternative<bool>(enabled->storage)
        || extract_bool(*body, "enabled") != action.enabled
        || !domain_nonnegative_integer(*body, "revision", revision)
        || static_cast<std::uint64_t>(revision) != action.revision + (extract_bool(*body, "changed") ? 1 : 0)) {
        return {Status::Unavailable, "The service returned an invalid sticker action result."};
    }
    if (extract_bool(*body, "changed")) {
        ++sticker_catalog_change_sequence_;
    }
    return {Status::Applied, {}};
}

namespace {

std::optional<backend::PhotoAlbumSendResult> read_photo_album_receipt(
        const JsonObject& body, const std::string& peer, const std::string& key,
        const std::string& actor, std::size_t expected_count, long long scheduled_at_ms = 0,
        bool allow_initial_due = false, bool media_album = false) {
    backend::PhotoAlbumSendResult result;
    const auto* replayed_value = find_member(body, "replayed");
    const auto* replayed = replayed_value ? std::get_if<bool>(&replayed_value->storage) : nullptr;
    const auto* ids_value = find_member(body, "message_ids");
    const auto* ids = ids_value ? ids_value->as_array() : nullptr;
    const auto* messages_value = find_member(body, "messages");
    const auto* messages = messages_value ? messages_value->as_array() : nullptr;
    if (extract_string(body, "conversation_id") != peer || extract_string(body, "request_id") != key
            || !replayed || !ids || ids->size() != expected_count || !messages
            || messages->size() > ids->size() || (!*replayed && messages->size() != ids->size())) {
        return std::nullopt;
    }
    for (const auto& value : *ids) {
        const auto* identifier = value.as_string();
        if (!identifier || identifier->empty() || identifier->size() > 256
                || identifier->find('\0') != std::string::npos || identifier->starts_with("local_")
                || std::find(result.message_ids.begin(), result.message_ids.end(), *identifier) != result.message_ids.end()) {
            return std::nullopt;
        }
        result.message_ids.push_back(*identifier);
    }
    std::size_t next_position = 0;
    std::string group;
    std::optional<bool> initially_scheduled;
    for (const auto& value : *messages) {
        const auto* fields = value.as_object();
        if (!fields) {
            return std::nullopt;
        }
        for (const auto* name : {"conversation_id", "message_id", "sender_user_id", "text",
                                 "attachment_id", "filename", "mime_type", "reply_to_message_id"}) {
            const auto* field = find_member(*fields, name);
            if (!field || !field->as_string()) {
                return std::nullopt;
            }
        }
        for (const auto* name : {"forwarded_from_conversation_id", "forwarded_from_message_id",
                                 "forwarded_from_sender_user_id", "forwarded_from_name", "story_reply_to_id"}) {
            const auto* field = find_member(*fields, name);
            if (field && !field->is_string()) {
                return std::nullopt;
            }
        }
        const auto identifier = extract_string(*fields, "message_id");
        const auto found = std::find(result.message_ids.begin() + next_position, result.message_ids.end(), identifier);
        const auto size = read_nonnegative_integer(*fields, "size_bytes", media_album
            ? static_cast<long long>(backend::attachment_upload_max_bytes) : media::photo_max_bytes);
        const auto created = read_nonnegative_integer(*fields, "created_at_ms");
        const auto scheduled_at = read_nonnegative_integer(*fields, "scheduled_at_ms");
        const auto period = read_nonnegative_integer(*fields, "schedule_repeat_period");
        const auto* silent_value = find_member(*fields, "silent");
        const auto* silent = silent_value ? std::get_if<bool>(&silent_value->storage) : nullptr;
        const auto* scheduled_value = find_member(*fields, "scheduled");
        const auto* scheduled = scheduled_value ? std::get_if<bool>(&scheduled_value->storage) : nullptr;
        if (found == result.message_ids.end() || !size || !*size || !created || !*created
                || !scheduled_at || !period || *period || !silent || !scheduled) {
            return std::nullopt;
        }
        if (scheduled_at_ms) {
            if (*scheduled_at > 253402300799999LL || *created > 253402300799999LL
                    || *scheduled != (*scheduled_at > 0) || (*scheduled && *created != *scheduled_at)
                    || (!*replayed && (*scheduled ? *scheduled_at != scheduled_at_ms
                        : (!allow_initial_due || *created < scheduled_at_ms)))
                    || (!*replayed && initially_scheduled && *initially_scheduled != *scheduled)) {
                return std::nullopt;
            }
        } else if (*scheduled_at || *scheduled) {
            return std::nullopt;
        }
        initially_scheduled = *scheduled;
        const auto* document = find_member(*fields, "document_media");
        if (!media_album && document && !std::holds_alternative<std::nullptr_t>(document->storage)) {
            return std::nullopt;
        }
        for (const auto* name : {"contact_card", "poll", "checklist",
                                 "call_action", "pin_action", "business_bot"}) {
            const auto* field = find_member(*fields, name);
            if (field && !std::holds_alternative<std::nullptr_t>(field->storage)) {
                return std::nullopt;
            }
        }
        const auto position = static_cast<std::size_t>(found - result.message_ids.begin());
        next_position = position + 1;
        MessageResult message;
        fill_message_result(message, *fields);
        if (document && !std::holds_alternative<std::nullptr_t>(document->storage)
                && !message.document_media) {
            return std::nullopt;
        }
        if (!message.ok || message.conversation_id != peer || message.sender_user_id != actor
                || (media_album ? !media::is_album_member(message.document_media, message.mime_type)
                    : message.mime_type != "image/png" || message.document_media.has_value())
                || (message.mime_type == "image/png" && *size > media::photo_max_bytes)
                || message.attachment_id.empty() || message.attachment_id == "pending"
                || message.filename.empty() || message.grouped_id.empty()
                || (!group.empty() && message.grouped_id != group)
                || message.contact_card || message.poll || message.checklist
                || message.call_action || message.pin_action || message.business_bot
                || (!scheduled_at_ms && message.scheduled_at_ms) || message.schedule_repeat_period
                || !message.story_reply_to_id.empty()) {
            return std::nullopt;
        }
        group = message.grouped_id;
        const auto* formatting = find_member(*fields, "formatting");
        if (!formatting) {
            return std::nullopt;
        }
        if (!std::holds_alternative<std::nullptr_t>(formatting->storage)) {
            const auto* layout = formatting->as_object();
            const auto* spans = layout ? find_member(*layout, "spans") : nullptr;
            const auto* blocks = layout ? find_member(*layout, "blocks") : nullptr;
            if (!spans || !spans->is_array() || !blocks || !blocks->is_array()
                    || spans->as_array()->size() != message.formatting.spans.size()
                    || blocks->as_array()->size() != message.formatting.blocks.size()) {
                return std::nullopt;
            }
        }
        result.messages.push_back(std::move(message));
    }
    result.conversation_id = peer;
    result.request_id = key;
    result.replayed = *replayed;
    result.ok = true;
    return result;
}

} // namespace

backend::PhotoAlbumSendResult ControlPlaneClient::send_photo_album_once(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& photos,
        const std::string& request_id, const backend::MessageSendOptions& options,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return send_album_once(conversation_id, photos, request_id, options, std::move(progress), chunk_size, false);
}

backend::PhotoAlbumSendResult ControlPlaneClient::send_media_album_once(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& parts,
        const std::string& request_id, const backend::MessageSendOptions& options,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size) {
    return send_album_once(conversation_id, parts, request_id, options, std::move(progress), chunk_size, true);
}

backend::PhotoAlbumSendResult ControlPlaneClient::send_album_once(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& photos,
        const std::string& request_id, const backend::MessageSendOptions& options,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size, bool media_album) {
    backend::PhotoAlbumSendResult result;
    if (conversation_id.empty() || !backend::valid_send_request_id(request_id)
            || photos.size() < 2 || photos.size() > media::media_group_max_items
            || !backend::valid_message_send_options(options) || !options.clear_draft
            || options.media_clear_draft.value_or(false)
            || options.schedule_repeat_period) {
        result.error_code = "invalid_attachment_payload";
        result.error_message = "Choose a photo album that preserves the chat draft.";
        return result;
    }
    const bool has_video = std::any_of(photos.begin(), photos.end(), [](const auto& part) {
        return media::is_regular_album_video(part.document_media, part.mime_type);
    });
    if (has_video != media_album) {
        result.error_code = "invalid_attachment_payload";
        return result;
    }
    std::size_t total = 0;
    for (const auto& photo : photos) {
        const bool video = media::is_regular_album_video(photo.document_media, photo.mime_type);
        if ((media_album ? !media::is_album_member(photo.document_media, photo.mime_type)
                : photo.mime_type != "image/png" || photo.document_media.has_value())
                || photo.content.empty() || photo.content.size() > (video
                    ? backend::attachment_upload_max_bytes : static_cast<std::size_t>(media::photo_max_bytes))
                || photo.content.size() > backend::attachment_upload_max_bytes - total
                || photo.filename.empty() || photo.filename.find('\0') != std::string::npos
                || photo.filename.find_first_of("/\\") != std::string::npos) {
            result.error_code = "invalid_attachment_payload";
            return result;
        }
        total += photo.content.size();
    }
    const auto peer = conversation_id;
    const auto key = request_id;
    const auto actor = user_id_;
    const auto session = session_id_;
    auto original_options = options;
    original_options.media_clear_draft = false;
    const auto formatting_json = [](const backend::TextFormatting& formatting) {
        std::ostringstream stream;
        write_text_formatting(stream, formatting,
            [](auto& output, const auto& value) { output << quote(value); });
        return stream.str();
    };
    struct ExpectedPhoto {
        std::string filename;
        std::size_t size_bytes;
        std::string text;
        std::string formatting;
        std::string mime_type;
        std::optional<media::DocumentMedia> document_media;
    };
    std::vector<ExpectedPhoto> expected;
    std::string content;
    content.reserve(total);
    std::string manifest = "[";
    for (const auto& photo : photos) {
        if (!expected.empty()) {
            manifest += ',';
        }
        auto formatting = formatting_json(photo.formatting);
        manifest += "{\"filename\":" + quote(photo.filename) + ",\"mime_type\":" + quote(photo.mime_type)
            + ",\"size_bytes\":" + std::to_string(photo.content.size())
            + ",\"text\":" + quote(photo.text) + ",\"formatting\":" + formatting
            + (photo.document_media ? ",\"document_media\":" + document_media_json(*photo.document_media) : "") + '}';
        expected.push_back({photo.filename, photo.content.size(), photo.text, std::move(formatting),
            photo.mime_type, photo.document_media});
        content += photo.content;
    }
    manifest += ']';
    const auto support = check_send_support(original_options,
        media_album ? SendCapabilityMode::MediaAlbum : SendCapabilityMode::PhotoAlbum);
    if (!support.ok) {
        result.error_code = support.error_code;
        result.error_message = support.error_message;
        return result;
    }
    ChunkedUploadRequest request;
    request.init_type = media_album ? "media_album_upload_init_request" : "photo_album_upload_init_request";
    request.init_payload = "{\"conversation_id\":" + quote(peer) + ",\"request_id\":" + quote(key)
        + ",\"files\":" + manifest + ",\"options\":{\"clear_draft\":false,\"silent\":"
        + (original_options.silent ? "true" : "false") + ",\"reply_to_message_id\":"
        + quote(original_options.reply_to_message_id)
        + (original_options.scheduled_at_ms ? ",\"scheduled_at_ms\":"
            + std::to_string(original_options.scheduled_at_ms) : "") + "}}";
    request.complete_type = media_album ? "media_album_upload_complete_request" : "photo_album_upload_complete_request";
    request.request_id = key;
    request.expected_actor = actor;
    request.expected_session = session;
    request.require_binding = true;
    const auto response = upload_content(request, content, std::move(progress), chunk_size, result);
    if (!response) {
        return result;
    }
    const auto body = parse_domain_response(response,
        media_album ? "media_album_send_response" : "photo_album_send_response", result);
    if (!body) {
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto invalid = [] {
        backend::PhotoAlbumSendResult failed;
        failed.error_code = "bad_response";
        failed.error_message = "The album acknowledgement does not match the original upload.";
        return failed;
    };
    JsonValue envelope;
    if (!JsonParser(*response).parse(envelope) || !envelope.is_object()
            || extract_string(*envelope.as_object(), "actor_user_id") != actor
            || extract_string(*envelope.as_object(), "session_id") != session) {
        return invalid();
    }
    auto receipt = read_photo_album_receipt(*body, peer, key, actor, expected.size(),
        original_options.scheduled_at_ms, true, media_album);
    if (!receipt) {
        return invalid();
    }
    for (std::size_t position = 0; position != receipt->messages.size(); ++position) {
        const auto& message = receipt->messages[position];
        const auto found = std::find(receipt->message_ids.begin(), receipt->message_ids.end(), message.message_id);
        const auto& original = expected[static_cast<std::size_t>(found - receipt->message_ids.begin())];
        if (!message.forwarded_from_message_id.empty() || !message.forwarded_from_conversation_id.empty()
                || !message.forwarded_from_sender_user_id.empty() || !message.forwarded_from_name.empty()
                || message.mime_type != original.mime_type || message.document_media != original.document_media
                || (!receipt->replayed && (message.filename != original.filename
                    || message.size_bytes != static_cast<long long>(original.size_bytes)
                    || message.text != original.text || formatting_json(message.formatting) != original.formatting
                    || message.reply_to_message_id != original_options.reply_to_message_id
                    || message.silent != original_options.silent))) {
            return invalid();
        }
    }
    return *receipt;
}

backend::PhotoAlbumForwardResult ControlPlaneClient::forward_photo_album_once(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options) {
    return forward_album_once(source_conversation_id, source_message_ids, target_conversation_id,
        request_id, options, false);
}

backend::PhotoAlbumForwardResult ControlPlaneClient::forward_media_album_once(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options) {
    return forward_album_once(source_conversation_id, source_message_ids, target_conversation_id,
        request_id, options, true);
}

backend::PhotoAlbumForwardResult ControlPlaneClient::forward_album_once(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options, bool media_album) {
    backend::PhotoAlbumForwardResult result;
    const auto valid_identifier = [](const std::string& value, std::size_t maximum) {
        return !value.empty() && value.size() <= maximum && value.find('\0') == std::string::npos;
    };
    if (!valid_identifier(source_conversation_id, 128) || !valid_identifier(target_conversation_id, 128)
            || !backend::valid_send_request_id(request_id) || !options.valid()
            || source_message_ids.size() < 2 || source_message_ids.size() > media::media_group_max_items) {
        result.error_code = "invalid_input_payload";
        return result;
    }
    for (std::size_t index = 0; index != source_message_ids.size(); ++index) {
        const auto& identifier = source_message_ids[index];
        if (!valid_identifier(identifier, 256) || identifier.starts_with("local_")
                || std::find(source_message_ids.begin(), source_message_ids.begin() + index, identifier)
                    != source_message_ids.begin() + index) {
            result.error_code = "invalid_input_payload";
            return result;
        }
    }
    const auto source = source_conversation_id;
    const auto identifiers = source_message_ids;
    const auto target = target_conversation_id;
    const auto key = request_id;
    const auto original_options = options;
    const auto actor = user_id_;
    const auto session = session_id_;
    const auto features = account_features_get();
    if (!features.ok) {
        result.error_code = features.error_code;
        result.error_message = features.error_message;
        return result;
    }
    if (actor.empty() || session.empty() || features.user_id != actor
            || user_id_ != actor || session_id_ != session) {
        result.error_code = "invalid_session";
        return result;
    }
    if (!(media_album ? features.media_album_forward_supported : features.photo_album_forward_supported)
            || (original_options.silent && !(media_album ? features.media_album_forward_silent_supported
                : features.photo_album_forward_silent_supported))
            || (original_options.scheduled_at_ms && !(media_album ? features.media_album_forward_schedule_supported
                : features.photo_album_forward_schedule_supported))) {
        result.error_code = "unsupported_provider";
        return result;
    }
    std::string manifest = "[";
    for (const auto& identifier : identifiers) {
        if (manifest.size() > 1) {
            manifest += ',';
        }
        manifest += quote(identifier);
    }
    manifest += ']';
    const auto response = send_and_wait(media_album ? "media_album_forward_request" : "photo_album_forward_request",
        "{\"source_conversation_id\":" + quote(source) + ",\"source_message_ids\":" + manifest
        + ",\"target_conversation_id\":" + quote(target) + ",\"request_id\":" + quote(key)
        + ",\"drop_author\":" + (original_options.drop_author ? "true" : "false")
        + ",\"drop_media_captions\":" + (original_options.drop_media_captions ? "true" : "false")
        + (original_options.silent ? ",\"silent\":true" : "")
        + (original_options.scheduled_at_ms ? ",\"scheduled_at_ms\":" + std::to_string(original_options.scheduled_at_ms) : "") + '}');
    if (user_id_ != actor || session_id_ != session) {
        result.error_code = "invalid_session";
        return result;
    }
    const auto body = parse_domain_response(response,
        media_album ? "media_album_forward_response" : "photo_album_forward_response", result);
    if (!body) {
        if (result.error_code.empty()) {
            result.error_code = "bad_response";
        }
        return result;
    }
    const auto invalid = [] {
        backend::PhotoAlbumForwardResult failed;
        failed.error_code = "bad_response";
        failed.error_message = "The album acknowledgement does not match the original forward.";
        return failed;
    };
    JsonValue envelope;
    if (!response || !JsonParser(*response).parse(envelope) || !envelope.is_object()
            || extract_string(*envelope.as_object(), "actor_user_id") != actor
            || extract_string(*envelope.as_object(), "session_id") != session) {
        return invalid();
    }
    const auto* source_ids_value = find_member(*body, "source_message_ids");
    const auto* source_ids = source_ids_value ? source_ids_value->as_array() : nullptr;
    const auto boolean = [&](const char* name) -> const bool* {
        const auto* value = find_member(*body, name);
        return value ? std::get_if<bool>(&value->storage) : nullptr;
    };
    const auto* drop_author = boolean("drop_author");
    const auto* drop_captions = boolean("drop_media_captions");
    const auto* silent = boolean("silent");
    if ((find_member(*body, "silent") && !silent)
            || (silent ? *silent : false) != original_options.silent
            || extract_string(*body, "source_conversation_id") != source
            || !source_ids || source_ids->size() != identifiers.size()
            || !drop_author || *drop_author != original_options.drop_author
            || !drop_captions || *drop_captions != original_options.drop_media_captions) {
        return invalid();
    }
    for (std::size_t index = 0; index != identifiers.size(); ++index) {
        const auto* identifier = (*source_ids)[index].as_string();
        if (!identifier || *identifier != identifiers[index]) {
            return invalid();
        }
    }
    auto receipt = read_photo_album_receipt(*body, target, key, actor, identifiers.size(),
        original_options.scheduled_at_ms, false, media_album);
    if (!receipt || (media_album && !receipt->replayed
            && std::none_of(receipt->messages.begin(), receipt->messages.end(), [](const auto& message) {
                return media::is_regular_album_video(message.document_media, message.mime_type);
            }))) {
        return invalid();
    }
    for (const auto& identifier : receipt->message_ids) {
        if (std::find(identifiers.begin(), identifiers.end(), identifier) != identifiers.end()) {
            return invalid();
        }
    }
    for (const auto& message : receipt->messages) {
        const bool any_reference = !message.forwarded_from_conversation_id.empty()
            || !message.forwarded_from_message_id.empty() || !message.forwarded_from_sender_user_id.empty();
        const bool full_reference = valid_identifier(message.forwarded_from_conversation_id, 128)
            && valid_identifier(message.forwarded_from_message_id, 256)
            && valid_identifier(message.forwarded_from_sender_user_id, 128);
        if (message.silent != original_options.silent || !message.reply_to_message_id.empty()
                || (original_options.drop_author && (any_reference || !message.forwarded_from_name.empty()))
                || (!original_options.drop_author && (any_reference
                    ? !full_reference || !message.forwarded_from_name.empty()
                    : message.forwarded_from_name.empty() || message.forwarded_from_name.find('\0') != std::string::npos))
                || (original_options.drop_media_captions && !receipt->replayed
                    && (!message.text.empty() || !message.formatting.empty()))) {
            return invalid();
        }
    }
    result.source_conversation_id = source;
    result.source_message_ids = identifiers;
    result.conversation_id = target;
    result.request_id = key;
    result.message_ids = std::move(receipt->message_ids);
    result.messages = std::move(receipt->messages);
    result.replayed = receipt->replayed;
    result.drop_author = original_options.drop_author;
    result.drop_media_captions = original_options.drop_media_captions;
    result.silent = original_options.silent;
    result.ok = true;
    return result;
}

}  // namespace telegram_like::client::transport

namespace telegram_like::client::backend {
std::shared_ptr<ChatBackend> make_backend(std::string_view provider) {
    if (provider != "project") return {};
    return std::make_shared<transport::ControlPlaneClient>();
}
}
