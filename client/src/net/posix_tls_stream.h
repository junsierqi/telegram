#pragma once

#include <cstddef>
#include <memory>
#include <string>

namespace telegram_like::client::net {

// Borrows the connected socket. The caller stops/joins its reader before destruction.
class PosixTlsStream {
public:
    explicit PosixTlsStream(int socket);
    ~PosixTlsStream();

    PosixTlsStream(const PosixTlsStream&) = delete;
    PosixTlsStream& operator=(const PosixTlsStream&) = delete;

    bool handshake(const std::string& server_name, bool verify_peer);
    long long send(const void* data, std::size_t size);
    long long receive(void* data, std::size_t size);
    void stop() noexcept;

private:
    class Implementation;
    std::unique_ptr<Implementation> implementation_;
};

}  // namespace telegram_like::client::net
