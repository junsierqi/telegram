#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <optional>
#include <string_view>

namespace telegram_like::client::transport {

[[nodiscard]] bool valid_business_bot_text(std::string_view text);
[[nodiscard]] bool valid_business_bot_identifier(std::string_view value, std::size_t maximum = 1024,
                                                bool allow_empty = false);
[[nodiscard]] bool valid_business_bot_author(const backend::BusinessBotAuthor& author,
                                             std::string_view sender);
[[nodiscard]] bool read_business_bot_author(const JsonObject& object,
                                           std::optional<backend::BusinessBotAuthor>& author);
[[nodiscard]] bool read_business_text_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_photo_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_photo_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_file_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_file_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_voice_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_voice_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_music_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_music_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_video_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_video_note_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_animation_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_sticker_metadata(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_video_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_video_note_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_animation_message(const JsonObject& object, backend::MessageResult& message);
[[nodiscard]] bool read_business_sticker_message(const JsonObject& object, backend::MessageResult& message);

} // namespace telegram_like::client::transport
