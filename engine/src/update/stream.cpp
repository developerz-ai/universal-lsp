#include "update/stream.hpp"

#include "update/socket.hpp"
#include "update/trust_store.hpp"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <utility>

namespace ulsp::update {
namespace {

core::IoError io_error(const Url& url, const std::string& problem) {
    return core::IoError("update::stream", url.host + ": " + problem,
                         "check the network; retry `ulsp self-update`");
}

std::string tls_message(int rc) {
    std::array<char, 160> text{};
    mbedtls_strerror(rc, text.data(), text.size());
    return std::string(text.data()) + " (mbedtls " + std::to_string(rc) + ")";
}

class PlainStream final : public Stream {
public:
    PlainStream(TcpSocket socket, Url url, std::chrono::milliseconds timeout)
        : socket_(std::move(socket)), url_(std::move(url)), timeout_(timeout) {}

    core::Result<std::monostate> write(std::string_view bytes) override {
        const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            const std::ptrdiff_t n = socket_.send({data + sent, bytes.size() - sent});
            if (n <= 0) {
                return core::fail(io_error(url_, "the connection closed while sending"));
            }
            sent += static_cast<std::size_t>(n);
        }
        return std::monostate{};
    }

    core::Result<std::size_t> read(std::span<std::uint8_t> into) override {
        std::size_t got = 0;
        switch (socket_.receive(into, timeout_, got)) {
        case TcpSocket::Recv::data:
            return got;
        case TcpSocket::Recv::eof:
            return std::size_t{0};
        case TcpSocket::Recv::timeout:
            return core::fail(io_error(url_, "no data within the read timeout"));
        case TcpSocket::Recv::error:
            break;
        }
        return core::fail(io_error(url_, "the connection failed while reading"));
    }

private:
    TcpSocket socket_;
    Url url_;
    std::chrono::milliseconds timeout_;
};

int bio_send(void* context, const unsigned char* bytes, std::size_t size) {
    const std::ptrdiff_t n = static_cast<TcpSocket*>(context)->send({bytes, size});
    if (n < 0) {
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return static_cast<int>(std::min<std::ptrdiff_t>(n, std::numeric_limits<int>::max()));
}

int bio_recv(void* context, unsigned char* into, std::size_t size, std::uint32_t timeout_ms) {
    std::size_t got = 0;
    switch (static_cast<TcpSocket*>(context)->receive({into, size},
                                                      std::chrono::milliseconds(timeout_ms), got)) {
    case TcpSocket::Recv::data:
        return static_cast<int>(std::min<std::size_t>(got, std::numeric_limits<int>::max()));
    case TcpSocket::Recv::eof:
        return 0;
    case TcpSocket::Recv::timeout:
        return MBEDTLS_ERR_SSL_TIMEOUT;
    case TcpSocket::Recv::error:
        break;
    }
    return MBEDTLS_ERR_NET_RECV_FAILED;
}

void init_psa() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (psa_crypto_init() != PSA_SUCCESS) {
            throw core::IoError("update::stream", "psa_crypto_init failed",
                                "the platform entropy source is unavailable; report the OS");
        }
    });
}

class TlsStream final : public Stream {
public:
    TlsStream(TcpSocket socket, Url url) : socket_(std::move(socket)), url_(std::move(url)) {
        mbedtls_ssl_init(&ssl_);
        mbedtls_ssl_config_init(&config_);
        mbedtls_x509_crt_init(&roots_);
        mbedtls_entropy_init(&entropy_);
        mbedtls_ctr_drbg_init(&drbg_);
    }

    ~TlsStream() override {
        mbedtls_ssl_free(&ssl_);
        mbedtls_ssl_config_free(&config_);
        mbedtls_x509_crt_free(&roots_);
        mbedtls_ctr_drbg_free(&drbg_);
        mbedtls_entropy_free(&entropy_);
    }

    TlsStream(const TlsStream&) = delete;
    TlsStream& operator=(const TlsStream&) = delete;
    TlsStream(TlsStream&&) = delete;
    TlsStream& operator=(TlsStream&&) = delete;

    core::Result<std::monostate> handshake(std::chrono::milliseconds timeout) {
        init_psa();
        if (core::Result<std::monostate> roots = load_system_roots(roots_); !roots) {
            return roots;
        }
        static constexpr std::string_view personal = "ulsp-self-update";
        int rc = mbedtls_ctr_drbg_seed(&drbg_, mbedtls_entropy_func, &entropy_,
                                       reinterpret_cast<const unsigned char*>(personal.data()),
                                       personal.size());
        if (rc == 0) {
            rc = mbedtls_ssl_config_defaults(&config_, MBEDTLS_SSL_IS_CLIENT,
                                             MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT);
        }
        if (rc != 0) {
            return core::fail(io_error(url_, "TLS setup failed: " + tls_message(rc)));
        }
        mbedtls_ssl_conf_authmode(&config_, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&config_, &roots_, nullptr);
        mbedtls_ssl_conf_rng(&config_, mbedtls_ctr_drbg_random, &drbg_);
        mbedtls_ssl_conf_read_timeout(&config_, static_cast<std::uint32_t>(timeout.count()));
        rc = mbedtls_ssl_setup(&ssl_, &config_);
        if (rc == 0) {
            // SNI, and the name the certificate must carry.
            rc = mbedtls_ssl_set_hostname(&ssl_, url_.host.c_str());
        }
        if (rc != 0) {
            return core::fail(io_error(url_, "TLS setup failed: " + tls_message(rc)));
        }
        mbedtls_ssl_set_bio(&ssl_, &socket_, bio_send, nullptr, bio_recv);
        while ((rc = mbedtls_ssl_handshake(&ssl_)) != 0) {
            if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
                std::string problem = "TLS handshake failed: " + tls_message(rc);
                if (const std::uint32_t flags = mbedtls_ssl_get_verify_result(&ssl_);
                    flags != 0 && flags != std::numeric_limits<std::uint32_t>::max()) {
                    std::array<char, 256> why{};
                    mbedtls_x509_crt_verify_info(why.data(), why.size(), "", flags);
                    problem += "; certificate: " + std::string(why.data());
                }
                return core::fail(io_error(url_, problem));
            }
        }
        return std::monostate{};
    }

    core::Result<std::monostate> write(std::string_view bytes) override {
        const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            const int n = mbedtls_ssl_write(&ssl_, data + sent, bytes.size() - sent);
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                continue;
            }
            if (n <= 0) {
                return core::fail(io_error(url_, "TLS write failed: " + tls_message(n)));
            }
            sent += static_cast<std::size_t>(n);
        }
        return std::monostate{};
    }

    core::Result<std::size_t> read(std::span<std::uint8_t> into) override {
        while (true) {
            const int n = mbedtls_ssl_read(&ssl_, into.data(), into.size());
            if (n > 0) {
                return static_cast<std::size_t>(n);
            }
            if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                return std::size_t{0};
            }
            // TLS 1.3 servers send tickets after the handshake; they are not data.
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE ||
                n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
                continue;
            }
            return core::fail(io_error(url_, "TLS read failed: " + tls_message(n)));
        }
    }

private:
    TcpSocket socket_;
    Url url_;
    mbedtls_ssl_context ssl_{};
    mbedtls_ssl_config config_{};
    mbedtls_x509_crt roots_{};
    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context drbg_{};
};

} // namespace

core::Result<std::unique_ptr<Stream>> Stream::open(const Url& url,
                                                   std::chrono::milliseconds timeout) {
    core::Result<TcpSocket> socket = TcpSocket::connect(url.host, url.port, timeout);
    if (!socket) {
        return core::fail(socket.error());
    }
    if (!url.tls) {
        return std::unique_ptr<Stream>(
            std::make_unique<PlainStream>(std::move(socket).value(), url, timeout));
    }
    auto tls = std::make_unique<TlsStream>(std::move(socket).value(), url);
    if (core::Result<std::monostate> shaken = tls->handshake(timeout); !shaken) {
        return core::fail(shaken.error());
    }
    return std::unique_ptr<Stream>(std::move(tls));
}

} // namespace ulsp::update
