#include "transport/business_bot_codec.h"
#include "transport/document_media_codec.h"

#include <cstdint>
#include <utility>

namespace telegram_like::client::transport {
namespace {

struct DecodedText {
    std::size_t units = 0;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    bool nonblank = false;
};

bool whitespace(std::uint32_t value) {
    return value == 0x20 || (value >= 9 && value <= 13) || (value >= 0x1C && value <= 0x1F)
        || value == 0x85 || value == 0xA0 || value == 0x1680 || (value >= 0x2000 && value <= 0x200A)
        || value == 0x2028 || value == 0x2029 || value == 0x202F || value == 0x205F || value == 0x3000;
}

std::optional<DecodedText> decode(std::string_view text, bool multiline, bool allow_controls = false) {
    DecodedText result;
    for (std::size_t index = 0; index < text.size();) {
        const auto lead = static_cast<unsigned char>(text[index++]);
        std::uint32_t point = lead;
        std::uint32_t minimum = 0;
        int following = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            point = lead & 0x1F;
            minimum = 0x80;
            following = 1;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            point = lead & 0x0F;
            minimum = 0x800;
            following = 2;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            point = lead & 7;
            minimum = 0x10000;
            following = 3;
        } else if (lead >= 0x80) {
            return std::nullopt;
        }
        for (int part = 0; part < following; ++part) {
            if (index == text.size()) {
                return std::nullopt;
            }
            const auto next = static_cast<unsigned char>(text[index++]);
            if ((next & 0xC0) != 0x80) {
                return std::nullopt;
            }
            point = (point << 6) | (next & 0x3F);
        }
        if (point < minimum || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)
            || (!allow_controls && point < 32 && (!multiline || (point != 9 && point != 10 && point != 13)))) {
            return std::nullopt;
        }
        if (result.units == 0) {
            result.first = point;
        }
        result.last = point;
        result.units += point >= 0x10000 ? 2 : 1;
        result.nonblank = result.nonblank || !whitespace(point);
    }
    return result;
}

bool label(const JsonObject& object, const char* key, std::string& result, std::size_t maximum,
           bool allow_empty = false) {
    const auto* entry = find_member(object, key);
    const auto* value = entry ? entry->as_string() : nullptr;
    if (!value || !valid_business_bot_identifier(*value, maximum, allow_empty)) {
        return false;
    }
    result = *value;
    return true;
}

bool read_message_fields(const JsonObject& object, backend::MessageResult& parsed, bool photo) {
    const auto* text_entry = find_member(object, "text");
    const auto* text = text_entry ? text_entry->as_string() : nullptr;
    const auto caption = photo && text && text->size() <= 16384 ? decode(*text, true) : std::nullopt;
    const bool valid_text = text && (photo ? caption && caption->units <= 4096 : valid_business_bot_text(*text));
    const auto created = read_nonnegative_integer(object, "created_at_ms", 253402300799999LL);
    if (!valid_text || !created || !find_member(object, "business_bot")
        || !label(object, "message_id", parsed.message_id, 1024)
        || !label(object, "sender_user_id", parsed.sender_user_id, 1024)
        || !label(object, "reply_to_message_id", parsed.reply_to_message_id, 1024, true)
        || !read_business_bot_author(object, parsed.business_bot)) {
        return false;
    }
    parsed.text = *text;
    parsed.created_at_ms = *created;
    parsed.ok = true;
    return true;
}

bool read_attachment_fields(const JsonObject& object, backend::MessageResult& message, bool photos) {
    backend::MessageResult parsed;
    const auto* filename_entry = find_member(object, "filename");
    const auto* filename = filename_entry ? filename_entry->as_string() : nullptr;
    const auto size = read_nonnegative_integer(object, "size_bytes", backend::attachment_upload_max_bytes);
    if (!size || !*size || !label(object, "attachment_id", parsed.attachment_id, 1024)
        || !filename || filename->empty() || filename->size() > 4096 || !decode(*filename, false)
        || !label(object, "mime_type", parsed.mime_type, photos ? 128 : 255)
        || (photos && parsed.mime_type != "image/png" && parsed.mime_type != "image/jpeg")) {
        return false;
    }
    message.attachment_id = std::move(parsed.attachment_id);
    message.filename = *filename;
    message.mime_type = std::move(parsed.mime_type);
    message.size_bytes = *size;
    return true;
}

bool valid_sticker_field(const JsonObject& object, const char* key, std::size_t maximum) {
    const auto* entry = find_member(object, key);
    const auto* value = entry ? entry->as_string() : nullptr;
    // Canonical sticker labels permit controls other than NUL, unlike message IDs.
    return value && value->size() <= maximum && value->find('\0') == std::string::npos
        && decode(*value, true, true).has_value();
}

bool read_sticker_fields(const JsonObject& document) {
    const auto* entry = find_member(document, "sticker");
    const auto* fields = entry ? entry->as_object() : nullptr;
    return fields && fields->size() == 6 && find_member(*fields, "format")
        && find_member(*fields, "set_kind") && find_member(*fields, "premium")
        && find_member(*fields, "text_color") && valid_sticker_field(*fields, "alt", 4096)
        && valid_sticker_field(*fields, "set_id", 512);
}

enum class BusinessBotDocumentKind { File, Voice, Music, Video, VideoNote, Animation, Sticker };

bool read_business_document_metadata(const JsonObject& object, backend::MessageResult& message,
        BusinessBotDocumentKind kind) {
    backend::MessageResult parsed;
    const auto* document = find_member(object, "document_media");
    if (!document || !read_attachment_fields(object, parsed, false)
        || (kind == BusinessBotDocumentKind::Sticker && !document->as_object())) {
        return false;
    }
    if (!std::holds_alternative<std::nullptr_t>(document->storage)) {
        const auto* fields = document->as_object();
        if (!fields || fields->size() != (kind == BusinessBotDocumentKind::Sticker ? 5 : 4)
            || !find_member(*fields, "kind") || !find_member(*fields, "width")
            || !find_member(*fields, "height") || !find_member(*fields, "duration_ms")
            || (kind == BusinessBotDocumentKind::Sticker && !read_sticker_fields(*fields))) {
            return false;
        }
        parsed.document_media = read_document_media(object);
        if (!parsed.document_media) {
            return false;
        }
        const auto parsed_kind = parsed.document_media->kind;
        if ((kind == BusinessBotDocumentKind::Sticker && parsed_kind != media::DocumentMediaKind::Sticker)
            || (kind == BusinessBotDocumentKind::File && parsed_kind != media::DocumentMediaKind::File
                && parsed_kind != media::DocumentMediaKind::Regular)
            || (kind == BusinessBotDocumentKind::Voice && parsed_kind != media::DocumentMediaKind::Voice)
            || (kind == BusinessBotDocumentKind::Music && parsed_kind != media::DocumentMediaKind::Music
                && parsed_kind != media::DocumentMediaKind::Regular)
            || (kind == BusinessBotDocumentKind::Video && parsed_kind != media::DocumentMediaKind::Regular)
            || (kind == BusinessBotDocumentKind::VideoNote && parsed_kind != media::DocumentMediaKind::VideoNote)
            || (kind == BusinessBotDocumentKind::Animation && parsed_kind != media::DocumentMediaKind::Animation
                && parsed_kind != media::DocumentMediaKind::Regular)) {
            return false;
        }
    }
    auto mime = parsed.mime_type;
    for (auto& character : mime) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character + ('a' - 'A'));
        }
    }
    if (kind == BusinessBotDocumentKind::Sticker) {
        if (!media::is_sticker(parsed.document_media, mime)) {
            return false;
        }
    } else if (kind == BusinessBotDocumentKind::Voice) {
        if (!media::is_voice_message(parsed.document_media, mime, parsed.filename)) {
            return false;
        }
    } else if (kind == BusinessBotDocumentKind::Music) {
        if (!media::is_music(parsed.document_media, mime, parsed.filename)) {
            return false;
        }
    } else if (kind == BusinessBotDocumentKind::Animation) {
        if (!media::is_animation(parsed.document_media, mime)) {
            return false;
        }
    } else if (kind == BusinessBotDocumentKind::VideoNote) {
        if (!media::is_video_note(parsed.document_media, mime, parsed.filename)) {
            return false;
        }
    } else if (kind == BusinessBotDocumentKind::Video) {
        if (!mime.starts_with("video/") || media::is_video_note(parsed.document_media, mime, parsed.filename)) {
            return false;
        }
    } else if (!media::is_sent_as_file(parsed.document_media)
        && (mime.starts_with("image/") || mime.starts_with("video/") || mime.starts_with("audio/")
            || mime == "application/x-tgsticker" || mime == "application/x-telegram-sticker")) {
        return false;
    }
    message.attachment_id = std::move(parsed.attachment_id);
    message.filename = std::move(parsed.filename);
    message.mime_type = std::move(parsed.mime_type);
    message.size_bytes = parsed.size_bytes;
    message.document_media = std::move(parsed.document_media);
    return true;
}

} // namespace

bool valid_business_bot_text(std::string_view text) {
    if (text.empty() || text.size() > 16384) {
        return false;
    }
    const auto value = decode(text, true);
    return value && value->nonblank && value->units <= 4096;
}

bool valid_business_bot_identifier(std::string_view text, std::size_t maximum, bool allow_empty) {
    if (text.empty()) {
        return allow_empty;
    }
    if (text.size() > maximum) {
        return false;
    }
    const auto value = decode(text, false);
    return value && !whitespace(value->first) && !whitespace(value->last);
}

bool valid_business_bot_author(const backend::BusinessBotAuthor& author, std::string_view sender) {
    return valid_business_bot_identifier(sender) && valid_business_bot_identifier(author.id)
        && author.id != sender && valid_business_bot_identifier(author.name, 256)
        && valid_business_bot_identifier(author.username, 256);
}

bool read_business_bot_author(const JsonObject& object, std::optional<backend::BusinessBotAuthor>& author) {
    const auto* entry = find_member(object, "business_bot");
    if (!entry || std::holds_alternative<std::nullptr_t>(entry->storage)) {
        author.reset();
        return true;
    }
    const auto* fields = entry->as_object();
    backend::BusinessBotAuthor parsed;
    const auto* sender_entry = find_member(object, "sender_user_id");
    const auto* sender = sender_entry ? sender_entry->as_string() : nullptr;
    if (!fields || fields->size() != 3 || !sender || sender->empty()
        || !label(*fields, "id", parsed.id, 1024) || parsed.id == *sender
        || !label(*fields, "name", parsed.name, 256) || !label(*fields, "username", parsed.username, 256)
        || !valid_business_bot_author(parsed, *sender)) {
        return false;
    }
    author = std::move(parsed);
    return true;
}

bool read_business_text_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    if (object.size() != 6 || !read_message_fields(object, parsed, false)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_photo_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_attachment_fields(object, message, true);
}

bool read_business_photo_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "photo");
    const auto* photo = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !photo || photo->size() != 4
        || !read_message_fields(object, parsed, true) || !read_business_photo_metadata(*photo, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_file_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::File);
}

bool read_business_file_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "file");
    const auto* file = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !file || file->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_file_metadata(*file, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_voice_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::Voice);
}

bool read_business_voice_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "voice");
    const auto* voice = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !voice || voice->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_voice_metadata(*voice, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_music_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::Music);
}

bool read_business_music_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "music");
    const auto* music = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !music || music->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_music_metadata(*music, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_video_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::Video);
}

bool read_business_video_note_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::VideoNote);
}

bool read_business_animation_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::Animation);
}

bool read_business_sticker_metadata(const JsonObject& object, backend::MessageResult& message) {
    return read_business_document_metadata(object, message, BusinessBotDocumentKind::Sticker);
}

bool read_business_video_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "video");
    const auto* video = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !video || video->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_video_metadata(*video, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_video_note_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "video_note");
    const auto* video_note = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !video_note || video_note->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_video_note_metadata(*video_note, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_animation_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "animation");
    const auto* animation = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !animation || animation->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_animation_metadata(*animation, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

bool read_business_sticker_message(const JsonObject& object, backend::MessageResult& message) {
    backend::MessageResult parsed;
    const auto* entry = find_member(object, "sticker");
    const auto* sticker = entry ? entry->as_object() : nullptr;
    if (object.size() != 7 || !sticker || sticker->size() != 5 || !read_message_fields(object, parsed, true)
        || !read_business_sticker_metadata(*sticker, parsed)) {
        return false;
    }
    message = std::move(parsed);
    return true;
}

} // namespace telegram_like::client::transport
