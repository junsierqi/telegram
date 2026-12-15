#pragma once

#include "app_desktop/preview_backend.h"
#include "backend/backend_models.h"

namespace telegram_like::client::app_desktop {

[[nodiscard]] PreviewBusinessBotsSnapshot business_bots_view(const backend::BusinessBots& value,
    const std::string& account_scope, const std::vector<backend::BusinessBotIdentity>& catalogue);
[[nodiscard]] PreviewBusinessBotLookup business_bot_lookup_view(const backend::BusinessBotLookup& value,
    const std::string& account_scope, unsigned long long revision);
[[nodiscard]] backend::BusinessBotConfiguration business_bot_configuration(
    const PreviewBusinessBotConfiguration& value);

} // namespace telegram_like::client::app_desktop
