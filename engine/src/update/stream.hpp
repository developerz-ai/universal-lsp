// One HTTP connection's byte stream: TLS (mbedTLS) over a TcpSocket, or the
// bare socket for a loopback `http://` URL. Heap-pinned: mbedTLS keeps a
// pointer to the socket for the life of the session.
#ifndef ULSP_ENGINE_SRC_UPDATE_STREAM_HPP
#define ULSP_ENGINE_SRC_UPDATE_STREAM_HPP

#include "engine/core/error.hpp"
#include "engine/update/http_wire.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <variant>

namespace ulsp::update {

class Stream {
public:
    virtual ~Stream() = default;
    Stream() = default;
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    Stream(Stream&&) = delete;
    Stream& operator=(Stream&&) = delete;

    /// Connects (and for https, handshakes and verifies the certificate chain
    /// and host name against the OS trust store).
    static core::Result<std::unique_ptr<Stream>> open(const Url& url,
                                                      std::chrono::milliseconds timeout);

    virtual core::Result<std::monostate> write(std::string_view bytes) = 0;

    /// Bytes read into `into`; 0 is end of stream.
    virtual core::Result<std::size_t> read(std::span<std::uint8_t> into) = 0;
};

} // namespace ulsp::update

#endif // ULSP_ENGINE_SRC_UPDATE_STREAM_HPP
