#include "net/proxy_connection.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <memory>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <poll.h>
#endif

namespace telegram_like::client::net {
namespace {

using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
constexpr std::size_t kMaximumHeaderBytes = 16 * 1024;

bool valid_host(std::string_view host) noexcept {
    return !host.empty() && host.size() <= 255
        && std::all_of(host.begin(), host.end(), [](unsigned char value) {
            return value > 0x20 && value < 0x7f;
        });
}

bool set_blocking(NativeSocket socket, bool blocking) {
#if defined(_WIN32)
    u_long mode = blocking ? 0 : 1;
    return ::ioctlsocket(socket, FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl(socket, F_GETFL, 0);
    return flags >= 0 && ::fcntl(socket, F_SETFL,
        blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK) == 0;
#endif
}

bool configure_socket(NativeSocket socket) {
    if (!set_blocking(socket, false)) {
        return false;
    }
#if !defined(_WIN32)
    const int flags = ::fcntl(socket, F_GETFD, 0);
    if (flags < 0 || ::fcntl(socket, F_SETFD, flags | FD_CLOEXEC) != 0) {
        return false;
    }
#endif
#if defined(__APPLE__)
    const int enabled = 1;
    if (::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0) {
        return false;
    }
#endif
    return true;
}

NetErrorCode wait_ready(NativeSocket socket, bool writing, Deadline deadline) {
    for (;;) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining.count() <= 0) {
            return NetErrorCode::kTimeout;
        }
        const int timeout = static_cast<int>((std::min)(
            static_cast<long long>(remaining.count()), static_cast<long long>(INT_MAX)));
#if defined(_WIN32)
        fd_set ready;
        fd_set errors;
        FD_ZERO(&ready);
        FD_ZERO(&errors);
        FD_SET(socket, &ready);
        FD_SET(socket, &errors);
        timeval duration{timeout / 1000, (timeout % 1000) * 1000};
        const int result = ::select(0, writing ? nullptr : &ready, writing ? &ready : nullptr, &errors, &duration);
#else
        pollfd descriptor{socket, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
        const int result = ::poll(&descriptor, 1, timeout);
#endif
        if (result > 0) {
            return NetErrorCode::kOk;
        }
        if (result == 0) {
            return NetErrorCode::kTimeout;
        }
        const auto error = last_error();
        if (error != NetErrorCode::kInterrupted) {
            return error;
        }
    }
}

bool pending_connect() {
    const int error = last_native_error();
#if defined(_WIN32)
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
#else
    return error == EINPROGRESS || error == EWOULDBLOCK;
#endif
}

NetErrorCode connect_address(Socket& socket, const addrinfo& address, Deadline deadline) {
    Socket candidate(::socket(address.ai_family, address.ai_socktype, address.ai_protocol));
    if (!candidate.valid()) {
        return last_error();
    }
    if (!configure_socket(candidate.get())) {
        return last_error();
    }
    if (::connect(candidate.get(), address.ai_addr, static_cast<socklen_type>(address.ai_addrlen)) != 0) {
        if (!pending_connect()) {
            return last_error();
        }
        const auto ready = wait_ready(candidate.get(), true, deadline);
        if (ready != NetErrorCode::kOk) {
            return ready;
        }
        int error = 0;
        socklen_type size = static_cast<socklen_type>(sizeof(error));
        if (::getsockopt(candidate.get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) != 0) {
            return last_error();
        }
        if (error != 0) {
            return map_native_error(error);
        }
    }
    socket = std::move(candidate);
    return NetErrorCode::kOk;
}

NetErrorCode write_bytes(NativeSocket socket, const void* bytes, std::size_t size, Deadline deadline) {
    const auto* cursor = static_cast<const char*>(bytes);
    std::size_t offset = 0;
    while (offset < size) {
        const auto ready = wait_ready(socket, true, deadline);
        if (ready != NetErrorCode::kOk) {
            return ready;
        }
        const auto written = send_without_signal(socket, cursor + offset, size - offset);
        if (written > 0) {
            offset += static_cast<std::size_t>(written);
        } else if (written == 0) {
            return NetErrorCode::kConnectionReset;
        } else {
            const auto error = last_error();
            if (error != NetErrorCode::kWouldBlock && error != NetErrorCode::kInterrupted) {
                return error;
            }
        }
    }
    return NetErrorCode::kOk;
}

NetErrorCode read_bytes(NativeSocket socket, void* bytes, std::size_t size, Deadline deadline) {
    auto* cursor = static_cast<char*>(bytes);
    std::size_t offset = 0;
    while (offset < size) {
        const auto ready = wait_ready(socket, false, deadline);
        if (ready != NetErrorCode::kOk) {
            return ready;
        }
        const auto received = native_recv(socket, cursor + offset, size - offset);
        if (received > 0) {
            offset += static_cast<std::size_t>(received);
        } else if (received == 0) {
            return NetErrorCode::kConnectionReset;
        } else {
            const auto error = last_error();
            if (error != NetErrorCode::kWouldBlock && error != NetErrorCode::kInterrupted) {
                return error;
            }
        }
    }
    return NetErrorCode::kOk;
}

bool valid_destination(std::string_view host) {
    if (!valid_host(host)) {
        return false;
    }
    std::array<unsigned char, 16> address{};
    const std::string value(host);
    if (::inet_pton(AF_INET, value.c_str(), address.data()) == 1
        || ::inet_pton(AF_INET6, value.c_str(), address.data()) == 1) {
        return true;
    }
    return std::all_of(host.begin(), host.end(), [](unsigned char value) {
        return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z')
            || (value >= '0' && value <= '9') || value == '-' || value == '.' || value == '_';
    });
}

NetErrorCode socks_reply_error(unsigned char reply) {
    switch (reply) {
    case 2: return NetErrorCode::kPermissionDenied;
    case 3: return NetErrorCode::kNetworkUnreachable;
    case 4: return NetErrorCode::kHostUnreachable;
    case 5: return NetErrorCode::kConnectionRefused;
    case 6: return NetErrorCode::kTimeout;
    default: return NetErrorCode::kUnknown;
    }
}

NetErrorCode negotiate_socks(NativeSocket socket, const std::string& host, unsigned short port,
                            const ProxySettings& proxy, Deadline deadline) {
    const unsigned char method = proxy.username.empty() ? 0 : 2;
    const std::array<unsigned char, 3> greeting{5, 1, method};
    auto error = write_bytes(socket, greeting.data(), greeting.size(), deadline);
    if (error != NetErrorCode::kOk) {
        return error;
    }
    std::array<unsigned char, 2> selected{};
    error = read_bytes(socket, selected.data(), selected.size(), deadline);
    if (error != NetErrorCode::kOk) {
        return error;
    }
    if (selected[0] != 5) {
        return NetErrorCode::kUnknown;
    }
    if (selected[1] != method) {
        return NetErrorCode::kPermissionDenied;
    }
    if (method == 2) {
        std::vector<unsigned char> credentials{1, static_cast<unsigned char>(proxy.username.size())};
        credentials.insert(credentials.end(), proxy.username.begin(), proxy.username.end());
        credentials.push_back(static_cast<unsigned char>(proxy.password.size()));
        credentials.insert(credentials.end(), proxy.password.begin(), proxy.password.end());
        error = write_bytes(socket, credentials.data(), credentials.size(), deadline);
        if (error != NetErrorCode::kOk) {
            return error;
        }
        error = read_bytes(socket, selected.data(), selected.size(), deadline);
        if (error != NetErrorCode::kOk) {
            return error;
        }
        if (selected[0] != 1 || selected[1] != 0) {
            return NetErrorCode::kPermissionDenied;
        }
    }
    std::vector<unsigned char> request{5, 1, 0};
    std::array<unsigned char, 16> address{};
    if (::inet_pton(AF_INET, host.c_str(), address.data()) == 1) {
        request.push_back(1);
        request.insert(request.end(), address.begin(), address.begin() + 4);
    } else if (::inet_pton(AF_INET6, host.c_str(), address.data()) == 1) {
        request.push_back(4);
        request.insert(request.end(), address.begin(), address.end());
    } else {
        request.push_back(3);
        request.push_back(static_cast<unsigned char>(host.size()));
        request.insert(request.end(), host.begin(), host.end());
    }
    request.push_back(static_cast<unsigned char>(port >> 8));
    request.push_back(static_cast<unsigned char>(port & 0xff));
    error = write_bytes(socket, request.data(), request.size(), deadline);
    if (error != NetErrorCode::kOk) {
        return error;
    }
    std::array<unsigned char, 4> reply{};
    error = read_bytes(socket, reply.data(), reply.size(), deadline);
    if (error != NetErrorCode::kOk) {
        return error;
    }
    if (reply[0] != 5 || reply[2] != 0) {
        return NetErrorCode::kUnknown;
    }
    if (reply[1] != 0) {
        return socks_reply_error(reply[1]);
    }
    std::size_t address_size = 0;
    if (reply[3] == 1) {
        address_size = 4;
    } else if (reply[3] == 4) {
        address_size = 16;
    } else if (reply[3] == 3) {
        unsigned char size = 0;
        error = read_bytes(socket, &size, 1, deadline);
        if (error != NetErrorCode::kOk) {
            return error;
        }
        if (size == 0) {
            return NetErrorCode::kUnknown;
        }
        address_size = size;
    } else {
        return NetErrorCode::kUnknown;
    }
    std::array<unsigned char, 258> bound_address{};
    return read_bytes(socket, bound_address.data(), address_size + 2, deadline);
}

std::string encode_basic_credentials(const ProxySettings& proxy) {
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto bytes = proxy.username + ":" + proxy.password;
    std::string encoded;
    encoded.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t offset = 0; offset < bytes.size(); offset += 3) {
        const auto first = static_cast<unsigned char>(bytes[offset]);
        const bool has_second = offset + 1 < bytes.size();
        const bool has_third = offset + 2 < bytes.size();
        const auto second = has_second ? static_cast<unsigned char>(bytes[offset + 1]) : 0;
        const auto third = has_third ? static_cast<unsigned char>(bytes[offset + 2]) : 0;
        encoded.push_back(alphabet[first >> 2]);
        encoded.push_back(alphabet[((first & 3) << 4) | (second >> 4)]);
        encoded.push_back(has_second ? alphabet[((second & 15) << 2) | (third >> 6)] : '=');
        encoded.push_back(has_third ? alphabet[third & 63] : '=');
    }
    return encoded;
}

bool valid_http_field_name(std::string_view name) {
    constexpr std::string_view punctuation = "!#$%&'*+-.^_`|~";
    return !name.empty() && std::all_of(name.begin(), name.end(), [&](unsigned char value) {
        return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z')
            || (value >= '0' && value <= '9') || punctuation.find(static_cast<char>(value)) != std::string_view::npos;
    });
}

NetErrorCode read_http_header(NativeSocket socket, std::string& header,
                             std::size_t& consumed, Deadline deadline) {
    header.clear();
    while (consumed < kMaximumHeaderBytes) {
        char value = 0;
        const auto error = read_bytes(socket, &value, 1, deadline);
        if (error != NetErrorCode::kOk) {
            return error;
        }
        ++consumed;
        if (value == '\0' || (value == '\n' && (header.empty() || header.back() != '\r'))
            || (!header.empty() && header.back() == '\r' && value != '\n')) {
            return NetErrorCode::kUnknown;
        }
        header.push_back(value);
        if (header.ends_with("\r\n\r\n")) {
            return NetErrorCode::kOk;
        }
    }
    return NetErrorCode::kUnknown;
}

int http_status(const std::string& header) {
    const auto first_end = header.find("\r\n");
    if (first_end == std::string::npos || first_end < 12) {
        return 0;
    }
    const std::string_view first(header.data(), first_end);
    if ((!first.starts_with("HTTP/1.0 ") && !first.starts_with("HTTP/1.1 "))
        || (first.size() > 12 && first[12] != ' ')
        || !std::all_of(first.begin() + 9, first.begin() + 12,
            [](char value) { return value >= '0' && value <= '9'; })
        || std::any_of(first.begin() + 12, first.end(),
            [](unsigned char value) { return (value < 0x20 && value != '\t') || value == 0x7f; })) {
        return 0;
    }
    for (std::size_t offset = first_end + 2; offset + 2 < header.size();) {
        const auto end = header.find("\r\n", offset);
        if (end == std::string::npos) {
            return 0;
        }
        const std::string_view line(header.data() + offset, end - offset);
        const auto colon = line.find(':');
        if (colon == std::string_view::npos || !valid_http_field_name(line.substr(0, colon))
            || std::any_of(line.begin() + static_cast<std::ptrdiff_t>(colon + 1), line.end(),
                [](unsigned char value) { return (value < 0x20 && value != '\t') || value == 0x7f; })) {
            return 0;
        }
        offset = end + 2;
    }
    return (first[9] - '0') * 100 + (first[10] - '0') * 10 + first[11] - '0';
}

NetErrorCode negotiate_http(NativeSocket socket, const std::string& host, unsigned short port,
                           const ProxySettings& proxy, Deadline deadline) {
    std::array<unsigned char, 16> address{};
    const auto authority = (::inet_pton(AF_INET6, host.c_str(), address.data()) == 1
        ? "[" + host + "]" : host) + ":" + std::to_string(port);
    std::string request = "CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\n";
    if (!proxy.username.empty()) {
        request += "Proxy-Authorization: Basic " + encode_basic_credentials(proxy) + "\r\n";
    }
    request += "\r\n";
    auto error = write_bytes(socket, request.data(), request.size(), deadline);
    if (error != NetErrorCode::kOk) {
        return error;
    }
    std::size_t consumed = 0;
    for (unsigned interim = 0; interim < 8; ++interim) {
        std::string header;
        error = read_http_header(socket, header, consumed, deadline);
        if (error != NetErrorCode::kOk) {
            return error;
        }
        const auto status = http_status(header);
        if (status == 0) {
            return NetErrorCode::kUnknown;
        }
        if (status >= 200 && status < 300) {
            // CONNECT switches protocols after headers; do not consume tunnel bytes
            // based on Content-Length or Transfer-Encoding in a successful reply.
            return NetErrorCode::kOk;
        }
        if (status < 100 || status >= 200) {
            return status == 407 ? NetErrorCode::kPermissionDenied : NetErrorCode::kConnectionRefused;
        }
    }
    return NetErrorCode::kUnknown;
}

} // namespace

long long send_without_signal(NativeSocket socket, const void* bytes, std::size_t size) noexcept {
#if defined(MSG_NOSIGNAL)
    return ::send(socket, bytes, size, MSG_NOSIGNAL);
#else
    return native_send(socket, bytes, size);
#endif
}

bool valid_connection_options(const ConnectionOptions& options) noexcept {
    if (options.timeout_ms == 0) {
        return false;
    }
    const auto& proxy = options.proxy;
    if (proxy.type == ProxyType::Direct) {
        return true;
    }
    if ((proxy.type != ProxyType::Socks5 && proxy.type != ProxyType::HttpConnect)
        || !valid_host(proxy.host) || proxy.port == 0) {
        return false;
    }
    const auto valid_credential = [](const std::string& value) {
        return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
            return byte >= 0x20 && byte != 0x7f;
        });
    };
    if (!valid_credential(proxy.username) || !valid_credential(proxy.password)
        || (proxy.username.empty() && !proxy.password.empty())) {
        return false;
    }
    if (proxy.type == ProxyType::Socks5) {
        return proxy.username.size() <= 255 && proxy.password.size() <= 255
            && (proxy.username.empty() || !proxy.password.empty());
    }
    return proxy.username.find(':') == std::string::npos
        && proxy.username.size() <= 4096 && proxy.password.size() <= 4096
        && proxy.username.size() + proxy.password.size() <= 4096;
}

NetErrorCode connect_configured_socket(Socket& destination, const std::string& host,
                                      unsigned short port, const ConnectionOptions& options) {
    if (destination.valid()) {
        return NetErrorCode::kPermissionDenied;
    }
    if (!valid_connection_options(options) || !valid_destination(host) || port == 0) {
        return NetErrorCode::kUnknown;
    }
    const bool direct = options.proxy.type == ProxyType::Direct;
    const auto& endpoint = direct ? host : options.proxy.host;
    const auto endpoint_port = direct ? port : options.proxy.port;
    addrinfo hints{};
    hints.ai_family = options.try_ipv6 ? AF_UNSPEC : AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* resolved = nullptr;
    const auto service = std::to_string(endpoint_port);
    if (::getaddrinfo(endpoint.c_str(), service.c_str(), &hints, &resolved) != 0) {
        return NetErrorCode::kDnsFailure;
    }
    std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> addresses(resolved, ::freeaddrinfo);
    std::vector<const addrinfo*> candidates;
    for (auto* item = addresses.get(); item; item = item->ai_next) {
        if (item->ai_family == AF_INET || item->ai_family == AF_INET6) {
            candidates.push_back(item);
        }
    }
    if (options.try_ipv6) {
        std::stable_partition(candidates.begin(), candidates.end(), [](const addrinfo* item) {
            return item->ai_family == AF_INET6;
        });
    }
    if (candidates.empty()) {
        return NetErrorCode::kDnsFailure;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(options.timeout_ms);
    NetErrorCode error = NetErrorCode::kNotConnected;
    Socket connected;
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        const auto now = Clock::now();
        if (now >= deadline) {
            return NetErrorCode::kTimeout;
        }
        // Reserve time for later addresses, including IPv4 after an IPv6 timeout.
        const auto share = (deadline - now) / static_cast<long long>(candidates.size() - index);
        error = connect_address(connected, *candidates[index], now + share);
        if (error == NetErrorCode::kOk) {
            break;
        }
    }
    if (!connected.valid()) {
        return error;
    }
    if (options.proxy.type == ProxyType::Socks5) {
        error = negotiate_socks(connected.get(), host, port, options.proxy, deadline);
    } else if (options.proxy.type == ProxyType::HttpConnect) {
        error = negotiate_http(connected.get(), host, port, options.proxy, deadline);
    }
    if (error != NetErrorCode::kOk) {
        return error;
    }
    if (!set_blocking(connected.get(), true)) {
        return last_error();
    }
    destination = std::move(connected);
    return NetErrorCode::kOk;
}

} // namespace telegram_like::client::net
