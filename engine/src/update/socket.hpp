// A connected TCP socket with deadlines, for the update client only (ADR 0016).
// The one place in the product that opens a network connection; the
// `no-network` guard keeps it that way.
#ifndef ULSP_ENGINE_SRC_UPDATE_SOCKET_HPP
#define ULSP_ENGINE_SRC_UPDATE_SOCKET_HPP

#include "engine/core/error.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace ulsp::update {

class TcpSocket {
public:
    /// Resolves `host`, connects to the first address that answers within
    /// `timeout`. A bracketed IPv6 literal is accepted.
    static core::Result<TcpSocket> connect(const std::string& host, std::uint16_t port,
                                           std::chrono::milliseconds timeout);

    TcpSocket(TcpSocket&& other) noexcept;
    TcpSocket& operator=(TcpSocket&& other) noexcept;
    TcpSocket(const TcpSocket&) = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;
    ~TcpSocket();

    /// Bytes sent (≥ 1), or a negative value on error. Never raises SIGPIPE.
    std::ptrdiff_t send(std::span<const std::uint8_t> bytes) noexcept;

    enum class Recv : std::uint8_t { data, eof, timeout, error };

    /// Waits up to `timeout` for data; `got` is set only for `Recv::data`.
    Recv receive(std::span<std::uint8_t> into, std::chrono::milliseconds timeout,
                 std::size_t& got) noexcept;

private:
    explicit TcpSocket(std::intptr_t handle) noexcept : handle_(handle) {}

    std::intptr_t handle_ = -1;
};

} // namespace ulsp::update

#endif // ULSP_ENGINE_SRC_UPDATE_SOCKET_HPP
