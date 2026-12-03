#include "app_desktop/notifications/notification_volume_settings.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto master_key = "notifications/volume";

QString digest(const QByteArray& value) {
    return QString::fromLatin1(QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex());
}

int read_volume(const QString& key, int fallback) {
    if (key.isEmpty()) {
        return fallback;
    }
    bool valid = false;
    const auto volume = QSettings().value(key).toInt(&valid);
    return valid && volume >= 1 && volume <= 100 ? volume : fallback;
}

bool save_volume(const QString& key, int volume) {
    if (key.isEmpty() || volume < 1 || volume > 100) {
        return false;
    }
    QSettings settings;
    const auto present = settings.contains(key);
    const auto before = settings.value(key);
    settings.setValue(key, volume);
    settings.sync();
    if (settings.status() == QSettings::NoError) {
        return true;
    }
    if (present) {
        settings.setValue(key, before);
    } else {
        settings.remove(key);
    }
    settings.sync();
    return false;
}
} // namespace

NotificationVolumeSettings::NotificationVolumeSettings(QString account_scope)
    : account_scope_(std::move(account_scope)) {}

QString NotificationVolumeSettings::account_scope(const QString& provider, bool tls, const QString& host, int port,
                                                  const QString& tls_server_name, const QString& user_id) {
    if (provider.isEmpty() || host.trimmed().isEmpty() || port < 1 || port > 65535 || user_id.isEmpty()) {
        return {};
    }
    return digest(QJsonDocument(QJsonArray{provider, tls ? "tls" : "tcp", host.trimmed().toLower(), port,
                                           tls ? tls_server_name.toLower() : QString(), user_id})
                      .toJson(QJsonDocument::Compact));
}

int NotificationVolumeSettings::master_volume() { return read_volume(master_key, 100); }

bool NotificationVolumeSettings::save_master_volume(int volume) { return save_volume(master_key, volume); }

QString NotificationVolumeSettings::category_key(const QString& category) const {
    if (account_scope_.isEmpty() || (category != "private" && category != "groups" && category != "channels")) {
        return {};
    }
    return "notifications/accounts/" + account_scope_ + "/volume/categories/" + category;
}

QString NotificationVolumeSettings::peer_key(const QString& conversation_id) const {
    if (account_scope_.isEmpty() || conversation_id.isEmpty()) {
        return {};
    }
    return "notifications/accounts/" + account_scope_ + "/volume/peers/" + digest(conversation_id.toUtf8());
}

int NotificationVolumeSettings::category_volume(const QString& category) const {
    return read_volume(category_key(category), 0);
}

int NotificationVolumeSettings::peer_volume(const QString& conversation_id) const {
    return read_volume(peer_key(conversation_id), 0);
}

int NotificationVolumeSettings::effective_volume(const QString& category, const QString& conversation_id) const {
    const auto peer = peer_volume(conversation_id);
    const auto fallback = category_volume(category);
    return peer ? peer : fallback ? fallback : master_volume();
}

bool NotificationVolumeSettings::save_category_volume(const QString& category, int volume) const {
    return save_volume(category_key(category), volume);
}

bool NotificationVolumeSettings::save_peer_volume(const QString& conversation_id, int volume) const {
    return save_volume(peer_key(conversation_id), volume);
}

} // namespace telegram_like::client::app_desktop
