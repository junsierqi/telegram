#pragma once
#include <QString>
#include <optional>

namespace telegram_like::client::chat {struct Message;}
namespace telegram_like::client::presentation {
// Plain text for source-confirmed document types. No byte loading, widget or
// account state. Unmapped types retain their caller's existing fallback until
// their document attributes are normalized; MIME alone never implies Sticker.
[[nodiscard]] std::optional<QString> message_media_summary(const chat::Message&,bool hide_caption=false);
}
