#pragma once

#include "media/document_media.h"
#include "transport/json_value.h"
#include <string>
#include <string_view>

namespace telegram_like::client::transport {

// Optional own-service/cache member, not an MTProto wire definition. Unknown
// or malformed values remain unknown; text/file messages are still readable.
[[nodiscard]] std::optional<media::DocumentMedia> read_document_media(const JsonObject& payload);
[[nodiscard]] std::optional<media::DocumentMedia>
read_envelope_document_media(std::string_view envelope);
// Empty for invalid input. Callers omit the member entirely when absent.
[[nodiscard]] std::string document_media_json(const media::DocumentMedia& value);

} // namespace telegram_like::client::transport
