// The HTTP/1.1 wire format for `ulsp self-update`'s one GET client (ADR 0016):
// URL parsing, request encoding, response-head parsing and chunked decoding.
// Pure functions over bytes, so every malformed shape is a unit test, not a
// socket test.
#ifndef ULSP_ENGINE_UPDATE_HTTP_WIRE_HPP
#define ULSP_ENGINE_UPDATE_HTTP_WIRE_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::update {

struct Url {
    bool tls = true;
    std::string host;
    std::uint16_t port = 443;
    /// Path plus query, always starting with `/`.
    std::string target = "/";

    std::string to_string() const;
};

/// `https://host[:port]/path?query`, or `http://` to a loopback host only: a
/// plain-text fetch from anywhere else is refused here, at the seam, rather than
/// trusted to a caller.
core::Result<Url> parse_url(std::string_view text);

/// A redirect's `Location`: absolute, or a path resolved against `base`.
core::Result<Url> resolve_location(const Url& base, std::string_view location);

bool is_loopback_host(std::string_view host) noexcept;

using Header = std::pair<std::string, std::string>;

/// `GET` with `Host`, `Connection: close` and `extra`; the request ends with an
/// empty line.
std::string encode_get(const Url& url, const std::vector<Header>& extra);

struct ResponseHead {
    int status = 0;
    std::vector<Header> headers;

    /// Case-insensitive; the first occurrence.
    std::optional<std::string_view> header(std::string_view name) const;
};

/// The status line and headers, without the terminating empty line.
core::Result<ResponseHead> parse_head(std::string_view head);

/// Where the head ends (the index just past `\r\n\r\n`), or nothing yet.
std::optional<std::size_t> head_end(std::string_view bytes) noexcept;

/// Decodes a complete `Transfer-Encoding: chunked` body. An empty optional means
/// "not complete yet: read more"; a malformed body is an error.
core::Result<std::optional<std::string>> decode_chunked(std::string_view body);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_HTTP_WIRE_HPP
