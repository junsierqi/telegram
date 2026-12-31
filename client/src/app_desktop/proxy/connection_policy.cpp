#include "app_desktop/proxy/connection_policy.h"

#include "app_desktop/accounts/authentication_controller.h"
#include "app_desktop/proxy/device_proxy_credentials.h"
#include "net/proxy_connection.h"

#include <QCoreApplication>
#include <QHostAddress>
#include <QNetworkProxyFactory>
#include <QSettings>
#include <QThread>
#include <QUrl>
#include <QVariant>

#include <map>
#include <mutex>
#include <utility>

namespace telegram_like::client::app_desktop::proxy {
namespace {

std::mutex settings_mutex;
std::mutex routes_mutex;
using ProviderOwner = std::weak_ptr<backend::ChatBackend>;
std::map<ProviderOwner, ProxyRouteStatus, std::owner_less<ProviderOwner>> routes;

bool background_thread() {
    const auto* application = QCoreApplication::instance();
    return !application || QThread::currentThread() != application->thread();
}

std::string bytes(const QString& text) {
    return text.toUtf8().toStdString();
}

QString endpoint(const QString& input) {
    auto host = input.trimmed();
    if (host.startsWith('[') && host.endsWith(']')) {
        host = host.mid(1, host.size() - 2);
    }
    QHostAddress address;
    if (address.setAddress(host)) {
        return address.toString();
    }
    return QString::fromLatin1(QUrl::toAce(host));
}

DesktopProxySelection read_selection(QSettings& settings) {
    DesktopProxySelection result;
    result.mode = settings.value("proxy/mode", "system").toString().trimmed().toLower();
    result.type = settings.value("proxy/type", "socks5").toString().trimmed().toLower();
    result.host = settings.value("proxy/host").toString().trimmed();
    bool valid_port = false;
    const auto port = settings.value("proxy/port", 0).toUInt(&valid_port);
    result.port = valid_port && port <= 65535 ? static_cast<unsigned short>(port) : 0;
    result.username = settings.value("proxy/username").toString();
    result.try_ipv6 = settings.value("proxy/ipv6", false).toBool();
    return result;
}

bool save_preference(QSettings& settings, const QString& key, const QVariant& value) {
    const bool existed = settings.contains(key);
    const auto previous = settings.value(key);
    settings.setValue(key, value);
    settings.sync();
    if (settings.status() == QSettings::NoError) {
        return true;
    }
    if (existed) {
        settings.setValue(key, previous);
    } else {
        settings.remove(key);
    }
    settings.sync();
    return false;
}

void prune_routes() {
    for (auto item = routes.begin(); item != routes.end();) {
        if (item->first.expired()) {
            item = routes.erase(item);
        } else {
            ++item;
        }
    }
}

ProxyConnectionResult failure(const QString& code) {
    return {false, {}, code, desktop_proxy_error_message(code)};
}

ProxyRouteStatus route_status(const DesktopProxySelection& selection, const net::ConnectionOptions& option) {
    ProxyRouteStatus result;
    result.mode = selection.mode;
    result.via_proxy = option.proxy.type != net::ProxyType::Direct;
    result.type = option.proxy.type == net::ProxyType::Socks5 ? "socks5"
        : option.proxy.type == net::ProxyType::HttpConnect ? "http" : "direct";
    result.host = result.via_proxy ? QString::fromStdString(option.proxy.host) : QString();
    result.port = result.via_proxy ? option.proxy.port : 0;
    result.try_ipv6 = option.try_ipv6;
    return result;
}

} // namespace

DesktopProxySelection read_desktop_proxy_selection(QSettings& settings) {
    std::lock_guard lock(settings_mutex);
    return read_selection(settings);
}

ProxyCredentialResult save_desktop_proxy(QSettings& settings,
        const DesktopProxySelection& selection, QStringView credential) {
    if (!background_thread()) {
        return {false, {}, "proxy_background_required"};
    }
    const auto identity = proxy_credential_identity(selection.type, selection.host,
        selection.port, selection.username);
    if (selection.type != "socks5" && selection.type != "http" && selection.type != "mtproto") {
        return {false, {}, "proxy_configuration_invalid"};
    }
    if (selection.host.trimmed().isEmpty() || selection.port == 0) {
        return {false, {}, "proxy_configuration_invalid"};
    }
    std::lock_guard lock(settings_mutex);
    const QStringList keys{"proxy/type", "proxy/host", "proxy/port", "proxy/username"};
    QList<QVariant> previous;
    for (const auto& key : keys) {
        previous.push_back(settings.value(key));
    }
    settings.setValue(keys[0], selection.type);
    settings.setValue(keys[1], selection.host.trimmed());
    settings.setValue(keys[2], selection.port);
    settings.setValue(keys[3], selection.username);
    auto result = write_proxy_credential(settings, identity, credential);
    if (!result.ok) {
        for (qsizetype index = 0; index < keys.size(); ++index) {
            if (previous[index].isValid()) {
                settings.setValue(keys[index], previous[index]);
            } else {
                settings.remove(keys[index]);
            }
        }
        settings.sync();
    }
    return result;
}

ProxyCredentialResult remove_desktop_proxy(QSettings& settings) {
    if (!background_thread()) {
        return {false, {}, "proxy_background_required"};
    }
    std::lock_guard lock(settings_mutex);
    auto result = erase_proxy_credential(settings);
    if (!result.ok) {
        return result;
    }
    for (const auto* key : {"proxy/type", "proxy/host", "proxy/port", "proxy/username"}) {
        settings.remove(key);
    }
    settings.setValue("proxy/mode", "system");
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        result.ok = false;
        result.error_code = "proxy_credential_write_failed";
    }
    return result;
}

bool set_desktop_proxy_mode(QSettings& settings, QStringView mode) {
    if (mode != u"off" && mode != u"system" && mode != u"custom") {
        return false;
    }
    std::lock_guard lock(settings_mutex);
    return save_preference(settings, "proxy/mode", mode.toString());
}

bool set_desktop_proxy_ipv6(QSettings& settings, bool enabled) {
    std::lock_guard lock(settings_mutex);
    return save_preference(settings, "proxy/ipv6", enabled);
}

ProxyPolicyResult resolve_desktop_proxy_policy(QSettings& settings,
        const AccountConnection& connection, const SystemProxyResolver& resolver) {
    ProxyPolicyResult result;
    if (!background_thread()) {
        result.error_code = "proxy_background_required";
        return result;
    }
    net::ConnectionOptions direct;
    {
        std::lock_guard lock(settings_mutex);
        result.selection = read_selection(settings);
        const auto& selection = result.selection;
        direct.try_ipv6 = selection.try_ipv6;
        if (selection.mode == "off") {
            result.routes.push_back(direct);
            result.ok = true;
            return result;
        }
        if (selection.mode == "custom") {
            if (selection.type != "socks5" && selection.type != "http") {
                result.error_code = "proxy_type_unsupported";
                return result;
            }
            auto option = direct;
            option.proxy.type = selection.type == "socks5" ? net::ProxyType::Socks5 : net::ProxyType::HttpConnect;
            option.proxy.host = bytes(endpoint(selection.host));
            option.proxy.port = selection.port;
            option.proxy.username = bytes(selection.username);
            const auto identity = proxy_credential_identity(selection.type, selection.host,
                selection.port, selection.username);
            const auto credential = read_proxy_credential(settings, identity);
            if (credential.ok) {
                option.proxy.password = bytes(credential.value);
            } else if (!selection.username.isEmpty() || credential.error_code != "proxy_credentials_missing") {
                result.error_code = credential.error_code;
                return result;
            }
            if (!net::valid_connection_options(option)) {
                result.error_code = "proxy_configuration_invalid";
                return result;
            }
            result.routes.push_back(std::move(option));
            result.ok = true;
            return result;
        }
        if (selection.mode != "system") {
            result.error_code = "proxy_configuration_invalid";
            return result;
        }
    }
    // WinHTTP/PAC or platform key discovery must not run on the GUI thread or change a global proxy.
    const QNetworkProxyQuery query(QString::fromStdString(connection.host), int(connection.port),
        QStringLiteral("tcp"), QNetworkProxyQuery::TcpSocket);
    QList<QNetworkProxy> discovered;
    try {
        discovered = resolver ? resolver(query) : QNetworkProxyFactory::systemProxyForQuery(query);
    } catch (...) {
        result.error_code = "system_proxy_unavailable";
        return result;
    }
    for (const auto& proxy : discovered) {
        auto option = direct;
        if (proxy.type() == QNetworkProxy::NoProxy) {
            // A direct system route is used only when explicitly returned by OS discovery.
            result.routes.push_back(option);
            continue;
        }
        if ((proxy.type() != QNetworkProxy::Socks5Proxy && proxy.type() != QNetworkProxy::HttpProxy)
            || !proxy.capabilities().testFlag(QNetworkProxy::TunnelingCapability)) {
            continue;
        }
        option.proxy.type = proxy.type() == QNetworkProxy::Socks5Proxy
            ? net::ProxyType::Socks5 : net::ProxyType::HttpConnect;
        option.proxy.host = bytes(endpoint(proxy.hostName()));
        option.proxy.port = proxy.port();
        option.proxy.username = bytes(proxy.user());
        option.proxy.password = bytes(proxy.password());
        if (net::valid_connection_options(option)) {
            result.routes.push_back(std::move(option));
        }
    }
    if (result.routes.empty()) {
        result.error_code = "system_proxy_unsupported";
        return result;
    }
    result.ok = true;
    return result;
}

ProxyConnectionResult connect_desktop_provider(
        const std::shared_ptr<backend::ChatBackend>& provider, const AccountConnection& connection,
        QSettings& settings, const SystemProxyResolver& resolver) {
    if (!provider || provider->is_connected()) {
        return failure("transport_busy");
    }
    {
        std::lock_guard lock(routes_mutex);
        prune_routes();
        routes.erase(ProviderOwner(provider));
    }
    const auto policy = resolve_desktop_proxy_policy(settings, connection, resolver);
    if (!policy.ok) {
        return failure(policy.error_code);
    }
    for (const auto& option : policy.routes) {
        const auto configured = provider->configure_connection(option);
        if (!configured.ok) {
            return failure(QString::fromStdString(configured.error_code));
        }
        const bool connected = connection.tls
            ? provider->connect_tls(connection.host, connection.port, connection.insecure_skip_verify,
                                    connection.server_name)
            : provider->connect(connection.host, connection.port);
        if (connected) {
            const auto summary = route_status(policy.selection, option);
            std::lock_guard lock(routes_mutex);
            prune_routes();
            routes[ProviderOwner(provider)] = summary;
            return {true, summary, {}, {}};
        }
        provider->disconnect();
        // Custom has exactly one route. System alternatives retain only the explicit OS ordering.
    }
    return failure(policy.selection.mode == "custom" ? "custom_proxy_connection_failed" : "connection_failed");
}

ProxyConnectionResult connect_desktop_provider(
        const std::shared_ptr<backend::ChatBackend>& provider, const AccountConnection& connection) {
    QSettings settings;
    return connect_desktop_provider(provider, connection, settings);
}

std::optional<ProxyRouteStatus> desktop_proxy_route(const std::shared_ptr<backend::ChatBackend>& provider) {
    if (!provider || !provider->is_connected()) {
        return std::nullopt;
    }
    std::lock_guard lock(routes_mutex);
    prune_routes();
    const auto found = routes.find(ProviderOwner(provider));
    return found == routes.end() ? std::nullopt : std::optional<ProxyRouteStatus>(found->second);
}

QString desktop_proxy_error_message(QStringView code) {
    if (code == u"proxy_background_required") {
        return "Connection setup must run in the background.";
    }
    if (code == u"proxy_type_unsupported") {
        return "This service supports SOCKS5 and HTTP CONNECT proxies. Choose one of these proxy types.";
    }
    if (code.startsWith(u"proxy_credential")) {
        return "Proxy credentials are missing or unavailable. Edit this proxy and save its credentials again.";
    }
    if (code == u"proxy_configuration_invalid" || code == u"invalid_connection_options") {
        return "Check the selected proxy address, port and credentials.";
    }
    if (code.startsWith(u"system_proxy")) {
        return "System proxy settings did not provide a supported TCP connection. Check the system settings or choose a custom proxy.";
    }
    if (code == u"custom_proxy_connection_failed") {
        return "Could not connect using the selected proxy. Check its address and credentials.";
    }
    if (code == u"transport_busy") {
        return "Disconnect before changing the connection route.";
    }
    return "Could not connect to the account server. Check the connection settings and try again.";
}

} // namespace telegram_like::client::app_desktop::proxy
