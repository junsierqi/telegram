#pragma once

#include "chat/chat_store.h"

#include <QString>

namespace telegram_like::client::app_desktop {

struct PinServiceText {
    QString text;
    QString html;
};

// Only typed actions use this presentation. Links are fixed internal tokens;
// names, quoted text and document labels are always escaped as content.
[[nodiscard]] PinServiceText pin_service_text(
    const QString& actor, const chat::Message* target);

} // namespace telegram_like::client::app_desktop
