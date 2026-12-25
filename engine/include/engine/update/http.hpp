// `ulsp update`'s HTTP client: GET only, HTTPS only (plain HTTP to
// loopback for tests), redirects followed, bodies capped (ADR 0016). The
// serving library never links this; the `no-network` guard keeps it here.
#ifndef ULSP_ENGINE_UPDATE_HTTP_HPP
#define ULSP_ENGINE_UPDATE_HTTP_HPP

#include "engine/core/error.hpp"
#include "engine/update/http_wire.hpp"

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::update {

struct HttpOptions {
    /// Connect, handshake, and the longest silence between two reads.
    std::chrono::milliseconds timeout{30'000};
    /// A body larger than this is refused, never truncated.
    std::size_t max_body = std::size_t{256} << 20U;
    int max_redirects = 5;
    std::vector<Header> headers;
    /// When to give up on it all, however steadily it still comes; empty: never.
    std::optional<std::chrono::steady_clock::time_point> until = {};
};

struct HttpResponse {
    int status = 0;
    std::string body;
    /// After redirects.
    std::string url;
};

/// A non-2xx final status is a response, not an error: the caller knows whether
/// a 404 means "no such release" or a bug.
core::Result<HttpResponse> http_get(std::string_view url, const HttpOptions& options);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_HTTP_HPP
