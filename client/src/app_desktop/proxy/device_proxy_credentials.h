#pragma once

#include <QString>
#include <QStringView>

class QSettings;

namespace telegram_like::client::app_desktop::proxy {

struct ProxyCredentialIdentity {
    QString type;
    QString host;
    unsigned short port = 0;
    QString username;

    bool operator==(const ProxyCredentialIdentity&) const = default;
};

struct ProxyCredentialResult {
    bool ok = false;
    QString value;
    QString error_code;
    bool cleanup_verified = true;
};

[[nodiscard]] ProxyCredentialIdentity proxy_credential_identity(
    QString type, QString host, unsigned short port, QString username);
[[nodiscard]] ProxyCredentialResult read_proxy_credential(
    QSettings& settings, const ProxyCredentialIdentity& identity);
[[nodiscard]] ProxyCredentialResult write_proxy_credential(
    QSettings& settings, const ProxyCredentialIdentity& identity, QStringView value);
[[nodiscard]] ProxyCredentialResult erase_proxy_credential(QSettings& settings);

} // namespace telegram_like::client::app_desktop::proxy
