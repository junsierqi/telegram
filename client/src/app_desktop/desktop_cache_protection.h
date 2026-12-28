#pragma once

#include <QByteArray>
#include <QByteArrayView>

#include <optional>

namespace telegram_like::client::app_desktop {

[[nodiscard]] QByteArray create_platform_cache_key();
[[nodiscard]] QByteArray store_platform_cache_key(QByteArrayView key);
[[nodiscard]] QByteArray load_platform_cache_key(QByteArrayView record);
[[nodiscard]] QByteArray seal_platform_cache(QByteArrayView data, QByteArrayView key);
[[nodiscard]] std::optional<QByteArray> open_platform_cache(QByteArrayView data, QByteArrayView key);
// Remove only the exact item created by an owned component fixture.
[[nodiscard]] bool remove_platform_cache_key(QByteArrayView record);

} // namespace telegram_like::client::app_desktop
