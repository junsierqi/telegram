#pragma once

#include "net/proxy_settings.h"
#include "net/socket_error.h"
#include "net/socket_raii.h"

namespace telegram_like::client::net {

[[nodiscard]] bool valid_connection_options(const ConnectionOptions& options) noexcept;

// Leaves the destination untouched on failure. DNS uses the platform resolver;
// the configured deadline bounds subsequent connect/proxy negotiation I/O.
[[nodiscard]] NetErrorCode connect_configured_socket(Socket& destination,
    const std::string& host, unsigned short port, const ConnectionOptions& options);

[[nodiscard]] long long send_without_signal(NativeSocket socket, const void* bytes, std::size_t size) noexcept;

} // namespace telegram_like::client::net
