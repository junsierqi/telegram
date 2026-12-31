#include "app_desktop/proxy/connection_policy.h"
#include "app_desktop/proxy/device_proxy_credentials.h"
#include "app_desktop/accounts/authentication_controller.h"

#include <QCoreApplication>
#include <QSettings>
#include <QFile>
#include <QDir>
#include <QThread>

#include <future>
#include <iostream>
#include <stdexcept>

namespace {
using namespace telegram_like::client;
using namespace telegram_like::client::app_desktop;
using namespace telegram_like::client::app_desktop::proxy;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

AccountConnection target(unsigned short port = 1) {
    AccountConnection result;
    result.host = "127.0.0.1";
    result.port = port;
    return result;
}

void credential_case(const QString& file, const QString& mode) {
    QSettings settings(file, QSettings::IniFormat);
    DesktopProxySelection selection;
    selection.type = "socks5";
    selection.host = "127.0.0.1";
    selection.port = 1080;
    selection.username = "owned-user";
    const auto identity = proxy_credential_identity(selection.type, selection.host,
        selection.port, selection.username);
    if (mode == "credential-write") {
        require(save_desktop_proxy(settings, selection, u"owned-password").ok,
            "Device configuration/credential save failed");
        require(set_desktop_proxy_mode(settings, u"custom") && set_desktop_proxy_ipv6(settings, true),
            "Device mode/IPv6 persistence failed");
        const auto record = settings.value("proxy/protected_credential").toByteArray();
        auto invalid = selection;
        invalid.type = "unknown-owned-type";
        require(!save_desktop_proxy(settings, invalid, u"different-owned-password").ok
            && settings.value("proxy/protected_credential").toByteArray() == record,
            "Invalid save replaced the protected configuration");
        require(!set_desktop_proxy_mode(settings, u"unknown-owned-mode")
            && settings.value("proxy/mode").toString() == "custom", "Invalid mode changed device policy");
        QFile raw(file);
        require(raw.open(QIODevice::ReadOnly), "Owned settings could not be inspected");
        require(!raw.readAll().contains("owned-password"), "Credential was saved in plaintext");
        raw.close();
    } else if (mode == "credential-read") {
        const auto saved = read_desktop_proxy_selection(settings);
        require(saved.mode == "custom" && saved.host == selection.host && saved.port == selection.port
            && saved.username == selection.username && saved.try_ipv6, "Cold device configuration changed");
        const auto credential = read_proxy_credential(settings, identity);
        require(credential.ok && credential.value == "owned-password", "Cold protected credential was lost");
        auto wrong = identity;
        wrong.port += 1;
        require(!read_proxy_credential(settings, wrong).ok, "Cold credential crossed endpoint identity");
        const auto policy = resolve_desktop_proxy_policy(settings, target());
        require(policy.ok && policy.routes.size() == 1 && policy.routes[0].proxy.password == "owned-password",
            "Cold policy did not use its owned protected credential");
    } else {
        require(mode == "credential-erase", "Unknown owned credential mode");
        const auto removed = remove_desktop_proxy(settings);
        require(removed.ok && removed.cleanup_verified, "Owned device credential deletion failed");
        QSettings cold(file, QSettings::IniFormat);
        require(!cold.contains("proxy/host") && !cold.contains("proxy/protected_credential")
            && cold.value("proxy/mode").toString() == "system", "Deleted device credential/configuration returned");
        require(remove_desktop_proxy(cold).ok, "Repeated owned proxy removal failed");
    }
}

void policy_cases(const QString& file) {
    const auto blocked_path = file + ".owned-directory";
    require(QDir().mkpath(blocked_path), "Owned unwritable settings fixture could not be created");
    QSettings blocked(blocked_path, QSettings::IniFormat);
    require(!set_desktop_proxy_mode(blocked, u"custom") && !blocked.contains("proxy/mode"),
        "Failed mode write left a changed in-memory route");
    require(!set_desktop_proxy_ipv6(blocked, true) && !blocked.contains("proxy/ipv6"),
        "Failed IPv6 write left a changed in-memory route");
    DesktopProxySelection rejected;
    rejected.host = "127.0.0.1";
    rejected.port = 1080;
    rejected.username = "owned-user";
    require(!save_desktop_proxy(blocked, rejected, u"owned-password").ok
        && !blocked.contains("proxy/host") && !blocked.contains("proxy/protected_credential"),
        "Failed protected device write left a partial configuration");
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue("proxy/mode", "off");
    auto policy = resolve_desktop_proxy_policy(settings, target());
    require(policy.ok && policy.routes.size() == 1
        && policy.routes.front().proxy.type == net::ProxyType::Direct, "Direct policy failed");
    settings.setValue("proxy/ipv6", true);
    policy = resolve_desktop_proxy_policy(settings, target());
    require(policy.ok && policy.routes.front().try_ipv6, "IPv6 preference was ignored");
    settings.setValue("proxy/mode", "custom");
    settings.setValue("proxy/type", "socks5");
    settings.setValue("proxy/host", "127.0.0.1");
    settings.setValue("proxy/port", 1080);
    policy = resolve_desktop_proxy_policy(settings, target(), [](const QNetworkProxyQuery&) {
        throw std::runtime_error("Custom route queried system policy");
        return QList<QNetworkProxy>();
    });
    require(policy.ok && policy.routes.size() == 1
        && policy.routes.front().proxy.type == net::ProxyType::Socks5, "Anonymous custom policy failed");
    settings.setValue("proxy/username", "owned-user");
    policy = resolve_desktop_proxy_policy(settings, target());
    require(!policy.ok && policy.routes.empty(), "Missing credentials downgraded to anonymous");
    const auto identity = proxy_credential_identity("socks5", "127.0.0.1", 1080, "owned-user");
    require(write_proxy_credential(settings, identity, u"owned-password").ok, "Owned policy credential save failed");
    policy = resolve_desktop_proxy_policy(settings, target());
    require(policy.ok && policy.routes.front().proxy.password == "owned-password", "Policy did not use protected credential");
    settings.setValue("proxy/port", 1081);
    require(!resolve_desktop_proxy_policy(settings, target()).ok, "Credential crossed an endpoint edit");
    settings.setValue("proxy/type", "mtproto");
    policy = resolve_desktop_proxy_policy(settings, target());
    require(!policy.ok && policy.error_code == "proxy_type_unsupported", "Unsupported type silently connected");
    settings.setValue("proxy/mode", "system");
    bool called = false;
    policy = resolve_desktop_proxy_policy(settings, target(), [&](const QNetworkProxyQuery& query) {
        require(QThread::currentThread() != QCoreApplication::instance()->thread(), "System lookup ran on GUI thread");
        require(query.peerHostName() == "127.0.0.1" && query.queryType() == QNetworkProxyQuery::TcpSocket,
                "System discovery queried the wrong destination/type");
        called = true;
        return QList<QNetworkProxy>{QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 8181),
                                    QNetworkProxy(QNetworkProxy::NoProxy)};
    });
    require(called && policy.ok && policy.routes.size() == 2
        && policy.routes[0].proxy.type == net::ProxyType::HttpConnect
        && policy.routes[1].proxy.type == net::ProxyType::Direct, "Explicit system route ordering changed");
    policy = resolve_desktop_proxy_policy(settings, target(), [](const QNetworkProxyQuery&) {
        return QList<QNetworkProxy>{QNetworkProxy(QNetworkProxy::DefaultProxy)};
    });
    require(!policy.ok && policy.routes.empty(), "Unsupported system route became implicit direct");
    policy = resolve_desktop_proxy_policy(settings, target(), [](const QNetworkProxyQuery&) -> QList<QNetworkProxy> {
        throw std::runtime_error("Owned system discovery failure");
    });
    require(!policy.ok && policy.error_code == "system_proxy_unavailable", "System failure became direct");
    settings.setValue("proxy/mode", "unknown-owned-mode");
    require(!resolve_desktop_proxy_policy(settings, target()).ok, "Unknown policy became direct");
    require(erase_proxy_credential(settings).ok, "Owned policy fixture key cleanup failed");
}

void network_case(const QString& file, unsigned short service_port, unsigned short proxy_port, const QString& route) {
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue("proxy/mode", "custom");
    settings.setValue("proxy/type", route);
    settings.setValue("proxy/host", "127.0.0.1");
    settings.setValue("proxy/port", proxy_port);
    settings.setValue("proxy/username", "owned-user");
    require(write_proxy_credential(settings,
        proxy_credential_identity(route, "127.0.0.1", proxy_port, "owned-user"), u"owned-password").ok,
        "Owned network credential save failed");
    auto api = backend::make_backend();
    const auto connection = target(service_port);
    require(connect_desktop_provider(api, connection, settings).ok, "Desktop adapter did not connect");
    const auto summary = desktop_proxy_route(api);
    require(summary && summary->via_proxy && summary->port == proxy_port, "Actual provider route status missing");
    const auto anonymous = api->profile_get();
    require(!anonymous.ok && anonymous.error_code == "invalid_session",
        "Anonymous request did not reach Python authority");
    const auto wrong = api->login("alice", "wrong-owned-password", "desktop-policy-owned");
    require(!wrong.ok && wrong.error_code == "invalid_credentials", "Wrong service password accepted");
    require(api->login("alice", "alice_pw", "desktop-policy-owned").ok, "Actual policy login failed");
    require(!connect_desktop_provider(api, connection, settings).ok && api->profile_get().ok,
            "Busy adapter damaged an existing authorization");
    api->disconnect();
    require(!desktop_proxy_route(api), "Disconnected provider still reported active proxy");
    require(connect_desktop_provider(api, connection, settings).ok && api->profile_get().ok,
            "Retained-session proxy reconnect failed");
    api->disconnect();
    settings.setValue("proxy/mode", "off");
    require(connect_desktop_provider(api, connection, settings).ok && api->profile_get().ok,
            "Explicit direct policy reset failed");
    const auto direct = desktop_proxy_route(api);
    require(direct && !direct->via_proxy, "Direct route was reported as proxy");
    api->disconnect();
    require(erase_proxy_credential(settings).ok, "Owned network fixture key cleanup failed");
}
} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    try {
        require(argc == 3 || argc == 6, "Expected owned settings path unit|network [service-port proxy-port route]");
        const auto file = QString::fromLocal8Bit(argv[1]);
        const auto mode = QString::fromLatin1(argv[2]);
        QSettings foreground(file + ".foreground", QSettings::IniFormat);
        require(!resolve_desktop_proxy_policy(foreground, target()).ok, "GUI-thread connection work accepted");
        auto work = std::async(std::launch::async, [&] {
            if (mode.startsWith("credential-")) {
                credential_case(file, mode);
            } else if (mode == "unit") {
                policy_cases(file);
            } else {
                require(argc == 6 && mode == "network", "Invalid owned policy mode");
                const auto service = std::stoul(argv[3]);
                const auto proxy = std::stoul(argv[4]);
                require(service > 0 && service <= 65535 && proxy > 0 && proxy <= 65535, "Invalid owned port");
                network_case(file, static_cast<unsigned short>(service), static_cast<unsigned short>(proxy),
                    QString::fromLatin1(argv[5]));
            }
        });
        work.get();
        std::cout << "owned desktop policy probe ok" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "owned desktop policy probe failed: " << error.what() << '\n';
        return 1;
    }
}
