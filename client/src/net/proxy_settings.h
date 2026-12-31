#pragma once

#include <string>

namespace telegram_like::client::net {

enum class ProxyType {
    Direct,
    Socks5,
    HttpConnect,
};

struct ProxySettings {
    ProxyType type = ProxyType::Direct;
    std::string host;
    unsigned short port = 0;
    std::string username;
    std::string password;

    bool operator==(const ProxySettings&) const = default;
};

struct ConnectionOptions {
    ProxySettings proxy;
    bool try_ipv6 = false;
    unsigned timeout_ms = 3000;

    bool operator==(const ConnectionOptions&) const = default;
};

} // namespace telegram_like::client::net
