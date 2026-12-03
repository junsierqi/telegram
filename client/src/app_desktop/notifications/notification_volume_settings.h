#pragma once

#include <QString>

namespace telegram_like::client::app_desktop {

// Device preferences for one authenticated account on one service endpoint.
class NotificationVolumeSettings final {
public:
    explicit NotificationVolumeSettings(QString account_scope);

    static QString account_scope(const QString& provider, bool tls, const QString& host, int port,
                                 const QString& tls_server_name, const QString& user_id);
    static int master_volume();
    static bool save_master_volume(int volume);

    int category_volume(const QString& category) const;
    int peer_volume(const QString& conversation_id) const;
    int effective_volume(const QString& category, const QString& conversation_id) const;
    bool save_category_volume(const QString& category, int volume) const;
    bool save_peer_volume(const QString& conversation_id, int volume) const;

private:
    QString category_key(const QString& category) const;
    QString peer_key(const QString& conversation_id) const;
    QString account_scope_;
};

} // namespace telegram_like::client::app_desktop
