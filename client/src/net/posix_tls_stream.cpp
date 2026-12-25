#include "net/posix_tls_stream.h"

#if defined(TELEGRAM_OPENSSL_TLS)
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>

namespace telegram_like::client::net {
namespace {

constexpr std::size_t kCipherLimit = 256 * 1024;
constexpr std::size_t kRecordSize = 16 * 1024;
constexpr auto kHandshakeTimeout = std::chrono::seconds(10);

bool configure_socket(int socket) {
    const int flags = ::fcntl(socket, F_GETFL, 0);
    const int descriptor_flags = ::fcntl(socket, F_GETFD, 0);
    if (flags < 0 || descriptor_flags < 0
        || ::fcntl(socket, F_SETFL, flags | O_NONBLOCK) < 0
        || ::fcntl(socket, F_SETFD, descriptor_flags | FD_CLOEXEC) < 0) {
        return false;
    }
#if defined(__APPLE__)
    const int enabled = 1;
    if (::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0) {
        return false;
    }
#endif
    return true;
}

ssize_t send_without_signal(int socket, const void* bytes, std::size_t size) {
#if defined(MSG_NOSIGNAL)
    return ::send(socket, bytes, size, MSG_NOSIGNAL);
#else
    return ::send(socket, bytes, size, 0);
#endif
}

bool would_block() {
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

}  // namespace

class PosixTlsStream::Implementation {
public:
    explicit Implementation(int socket) : socket_(socket) {
    }

    ~Implementation() {
        stop();
        for (int descriptor : wake_) {
            if (descriptor >= 0) {
                ::close(descriptor);
            }
        }
    }

    bool handshake(const std::string& server_name, bool verify_peer) {
        if (server_name.empty() || server_name.find('\0') != std::string::npos || !configure_socket(socket_)
            || ::socketpair(AF_UNIX, SOCK_STREAM, 0, wake_.data()) != 0
            || !configure_socket(wake_[0]) || !configure_socket(wake_[1])) {
            return false;
        }
        context_.reset(SSL_CTX_new(TLS_client_method()));
        if (!context_ || SSL_CTX_set_min_proto_version(context_.get(), TLS1_2_VERSION) != 1) {
            return false;
        }
        SSL_CTX_set_verify(context_.get(), verify_peer ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, nullptr);
        if (verify_peer && SSL_CTX_set_default_verify_paths(context_.get()) != 1) {
            return false;
        }
        ssl_.reset(SSL_new(context_.get()));
        if (!ssl_) {
            return false;
        }
        std::array<unsigned char, 16> address {};
        const bool ip_address = ::inet_pton(AF_INET, server_name.c_str(), address.data()) == 1
            || ::inet_pton(AF_INET6, server_name.c_str(), address.data()) == 1;
        if (ip_address) {
            if (verify_peer && X509_VERIFY_PARAM_set1_ip_asc(
                    SSL_get0_param(ssl_.get()), server_name.c_str()) != 1) {
                return false;
            }
        } else {
            if (SSL_set_tlsext_host_name(ssl_.get(), server_name.c_str()) != 1
                || (verify_peer && SSL_set1_host(ssl_.get(), server_name.c_str()) != 1)) {
                return false;
            }
            SSL_set_hostflags(ssl_.get(), X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        }
        std::unique_ptr<BIO, decltype(&BIO_free)> input(BIO_new(BIO_s_mem()), BIO_free);
        std::unique_ptr<BIO, decltype(&BIO_free)> output(BIO_new(BIO_s_mem()), BIO_free);
        if (!input || !output) {
            return false;
        }
        BIO_set_mem_eof_return(input.get(), -1);
        BIO_set_mem_eof_return(output.get(), -1);
        SSL_set0_rbio(ssl_.get(), input.release());
        SSL_set0_wbio(ssl_.get(), output.release());
        SSL_set_connect_state(ssl_.get());
        const auto deadline = std::chrono::steady_clock::now() + kHandshakeTimeout;
        bool completed = false;
        while (std::chrono::steady_clock::now() < deadline) {
            if (!completed) {
                ERR_clear_error();
                const int result = SSL_do_handshake(ssl_.get());
                completed = result == 1;
                if (!completed && !retryable(result)) {
                    return false;
                }
            }
            if (!drain_output() || !flush_output()) {
                return false;
            }
            if (completed && cipher_.empty()) {
                return !verify_peer || SSL_get_verify_result(ssl_.get()) == X509_V_OK;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0 || !exchange(static_cast<int>(remaining))) {
                return false;
            }
        }
        return false;
    }

    long long send(const void* data, std::size_t size) {
        auto write = std::make_shared<Write>();
        write->bytes.assign(static_cast<const char*>(data), size);
        std::unique_lock lock(mutex_);
        if (stopped_ || pending_) {
            return -1;
        }
        pending_ = write;
        wake_reader();
        changed_.wait(lock, [&] { return stopped_ || write->completed; });
        return write->completed ? static_cast<long long>(size) : -1;
    }

    long long receive(void* data, std::size_t size) {
        // Only this reader thread touches SSL after handshake. Senders publish owned bytes.
        while (true) {
            std::shared_ptr<Write> write;
            {
                std::lock_guard lock(mutex_);
                if (stopped_) {
                    return -1;
                }
                write = pending_;
            }
            bool progressed = false;
            if (write && write->offset < write->bytes.size() && cipher_.size() < kCipherLimit / 2) {
                std::size_t written = 0;
                const auto count = std::min(kRecordSize, write->bytes.size() - write->offset);
                ERR_clear_error();
                const int result = SSL_write_ex(ssl_.get(), write->bytes.data() + write->offset,
                                               count, &written);
                if (result == 1) {
                    write->offset += written;
                    progressed = written != 0;
                } else if (!retryable(result)) {
                    stop();
                    return -1;
                }
            }
            if (!drain_output() || !flush_output()) {
                stop();
                return -1;
            }
            if (write && write->offset == write->bytes.size() && cipher_.empty()) {
                std::lock_guard lock(mutex_);
                if (!stopped_) {
                    write->completed = true;
                    pending_.reset();
                    changed_.notify_all();
                }
            }
            std::size_t received = 0;
            ERR_clear_error();
            const int result = SSL_read_ex(ssl_.get(), data, size, &received);
            if (result == 1) {
                return static_cast<long long>(received);
            }
            if (!retryable(result) || !drain_output() || !flush_output()) {
                stop();
                return -1;
            }
            if (!progressed && !exchange(-1)) {
                stop();
                return -1;
            }
        }
    }

    void stop() noexcept {
        std::lock_guard lock(mutex_);
        stopped_ = true;
        changed_.notify_all();
        wake_reader();
    }

private:
    struct Write {
        std::string bytes;
        std::size_t offset = 0;
        bool completed = false;
    };

    bool retryable(int result) const {
        const int error = SSL_get_error(ssl_.get(), result);
        return error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE;
    }

    void wake_reader() noexcept {
        if (wake_[1] >= 0) {
            const char byte = 0;
            // EAGAIN means a wakeup is already pending; no user data uses this socketpair.
            while (send_without_signal(wake_[1], &byte, 1) < 0 && errno == EINTR) {
            }
        }
    }

    bool drain_output() {
        BIO* output = SSL_get_wbio(ssl_.get());
        const auto pending = BIO_ctrl_pending(output);
        if (pending > kCipherLimit - cipher_.size()) {
            return false;
        }
        std::array<char, kRecordSize> buffer {};
        while (BIO_ctrl_pending(output) != 0) {
            const int count = BIO_read(output, buffer.data(), static_cast<int>(buffer.size()));
            if (count <= 0) {
                return false;
            }
            cipher_.append(buffer.data(), static_cast<std::size_t>(count));
        }
        return true;
    }

    bool flush_output() {
        while (!cipher_.empty()) {
            const auto count = send_without_signal(socket_, cipher_.data(), cipher_.size());
            if (count > 0) {
                cipher_.erase(0, static_cast<std::size_t>(count));
            } else if (count < 0 && errno == EINTR) {
                continue;
            } else {
                return count < 0 && would_block();
            }
        }
        return true;
    }

    bool exchange(int timeout_ms) {
        std::array<pollfd, 2> descriptors {{
            {socket_, static_cast<short>(POLLIN | (cipher_.empty() ? 0 : POLLOUT)), 0},
            {wake_[0], POLLIN, 0},
        }};
        const int ready = ::poll(descriptors.data(), descriptors.size(), timeout_ms);
        if (ready < 0) {
            return errno == EINTR;
        }
        if (ready == 0) {
            return false;
        }
        if (descriptors[1].revents & POLLIN) {
            std::array<char, 256> ignored {};
            while (::recv(wake_[0], ignored.data(), ignored.size(), 0) > 0) {
            }
        }
        if (descriptors[0].revents & (POLLIN | POLLHUP)) {
            std::array<char, 64 * 1024> input {};
            const auto count = ::recv(socket_, input.data(), input.size(), 0);
            if (count > 0) {
                return BIO_write(SSL_get_rbio(ssl_.get()), input.data(), static_cast<int>(count)) == count;
            }
            return count < 0 && (would_block() || errno == EINTR);
        }
        return !(descriptors[0].revents & (POLLERR | POLLNVAL));
    }

    const int socket_;
    std::array<int, 2> wake_ {{-1, -1}};
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context_ {nullptr, SSL_CTX_free};
    std::unique_ptr<SSL, decltype(&SSL_free)> ssl_ {nullptr, SSL_free};
    std::string cipher_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::shared_ptr<Write> pending_;
    bool stopped_ = false;
};

PosixTlsStream::PosixTlsStream(int socket) : implementation_(std::make_unique<Implementation>(socket)) {
}

PosixTlsStream::~PosixTlsStream() = default;

bool PosixTlsStream::handshake(const std::string& server_name, bool verify_peer) {
    return implementation_->handshake(server_name, verify_peer);
}

long long PosixTlsStream::send(const void* data, std::size_t size) {
    return implementation_->send(data, size);
}

long long PosixTlsStream::receive(void* data, std::size_t size) {
    return implementation_->receive(data, size);
}

void PosixTlsStream::stop() noexcept {
    implementation_->stop();
}

}  // namespace telegram_like::client::net
#else
namespace telegram_like::client::net {
class PosixTlsStream::Implementation {};
PosixTlsStream::PosixTlsStream(int) : implementation_(std::make_unique<Implementation>()) {}
PosixTlsStream::~PosixTlsStream() = default;
bool PosixTlsStream::handshake(const std::string&, bool) { return false; }
long long PosixTlsStream::send(const void*, std::size_t) { return -1; }
long long PosixTlsStream::receive(void*, std::size_t) { return -1; }
void PosixTlsStream::stop() noexcept {}
}  // namespace telegram_like::client::net
#endif
