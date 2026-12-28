#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QStringView>

#include <optional>

namespace telegram_like::client::app_desktop {

struct LocalPasscodeSetup {
    QByteArray record;
    QByteArray key;
};

[[nodiscard]] bool local_cache_protection_supported();
[[nodiscard]] bool local_passcode_supported();
[[nodiscard]] qint64 local_passcode_device_idle_ms();
[[nodiscard]] std::optional<LocalPasscodeSetup> create_local_passcode(QStringView passcode, QByteArrayView existing_cache_key = {});
[[nodiscard]] QByteArray unlock_local_passcode(QByteArrayView record, QStringView passcode);
[[nodiscard]] QByteArray create_local_cache_key();
[[nodiscard]] QByteArray protect_local_cache_key(QByteArrayView key);
[[nodiscard]] QByteArray restore_local_cache_key(QByteArrayView record);
[[nodiscard]] QByteArray protect_local_cache(QByteArrayView plaintext, QByteArrayView key);
[[nodiscard]] std::optional<QByteArray> open_local_cache(QByteArrayView protected_data, QByteArrayView key);
void clear_local_passcode_key(QByteArray& key);

} // namespace telegram_like::client::app_desktop
