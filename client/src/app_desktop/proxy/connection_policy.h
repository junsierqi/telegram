#pragma once

#include "backend/chat_backend.h"
#include "app_desktop/proxy/device_proxy_credentials.h"

#include <QList>
#include <QNetworkProxy>
#include <QNetworkProxyQuery>
#include <QString>
#include <QStringView>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QSettings;

namespace telegram_like::client::app_desktop {
struct AccountConnection;

namespace proxy {

struct DesktopProxySelection {
    QString mode = "system";
    QString type = "socks5";
    QString host;
    unsigned short port = 0;
    QString username;
    bool try_ipv6 = false;
};

struct ProxyPolicyResult {
    bool ok = false;
    DesktopProxySelection selection;
    // Worker-local values, never retained by account metadata or forwarded to UI status.
    std::vector<net::ConnectionOptions> routes;
    QString error_code;
};

struct ProxyRouteStatus {
    QString mode;
    QString type;
    QString host;
    unsigned short port = 0;
    bool via_proxy = false;
    bool try_ipv6 = false;
};

struct ProxyConnectionResult {
    bool ok = false;
    ProxyRouteStatus route;
    QString error_code;
    QString error_message;
};

using SystemProxyResolver = std::function<QList<QNetworkProxy>(const QNetworkProxyQuery&)>;

[[nodiscard]] DesktopProxySelection read_desktop_proxy_selection(QSettings& settings);
[[nodiscard]] ProxyCredentialResult save_desktop_proxy(QSettings& settings,
    const DesktopProxySelection& selection, QStringView credential);
[[nodiscard]] ProxyCredentialResult remove_desktop_proxy(QSettings& settings);
[[nodiscard]] bool set_desktop_proxy_mode(QSettings& settings, QStringView mode);
[[nodiscard]] bool set_desktop_proxy_ipv6(QSettings& settings, bool enabled);
[[nodiscard]] ProxyPolicyResult resolve_desktop_proxy_policy(QSettings& settings,
    const AccountConnection& connection, const SystemProxyResolver& resolver = {});
[[nodiscard]] ProxyConnectionResult connect_desktop_provider(
    const std::shared_ptr<backend::ChatBackend>& provider, const AccountConnection& connection,
    QSettings& settings, const SystemProxyResolver& resolver = {});
[[nodiscard]] ProxyConnectionResult connect_desktop_provider(
    const std::shared_ptr<backend::ChatBackend>& provider, const AccountConnection& connection);
[[nodiscard]] std::optional<ProxyRouteStatus> desktop_proxy_route(
    const std::shared_ptr<backend::ChatBackend>& provider);
[[nodiscard]] QString desktop_proxy_error_message(QStringView code);

} // namespace proxy
} // namespace telegram_like::client::app_desktop
