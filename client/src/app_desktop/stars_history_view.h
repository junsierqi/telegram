#pragma once

#include "app_desktop/preview_backend.h"

namespace telegram_like::client::app_desktop {

[[nodiscard]] std::optional<PreviewStarsHistoryPage> stars_history_view(
    backend::ChatBackend& provider, const std::string& actor, PreviewStarsHistoryFilter filter,
    const std::string& cursor = {});
[[nodiscard]] std::optional<PreviewStarsReceiptSnapshot> stars_receipt_view(
    backend::ChatBackend& provider, const std::string& actor, const std::string& id);

} // namespace telegram_like::client::app_desktop
