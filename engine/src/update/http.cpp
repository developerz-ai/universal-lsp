#include "engine/update/http.hpp"

#include "update/stream.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>

namespace ulsp::update {
namespace {

core::ProtocolError bad_body(const Url& url, const std::string& problem) {
    return core::ProtocolError("update::http_get", url.to_string() + ": " + problem,
                               "retry; if it persists the server or a proxy is broken");
}

bool is_redirect(int status) noexcept {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

/// How the body ends: a declared length, the chunked terminator, or EOF.
struct Framing {
    std::optional<std::size_t> length;
    bool chunked = false;
};

core::Result<Framing> framing_of(const Url& url, const ResponseHead& head, std::size_t cap) {
    Framing framing;
    if (const auto encoding = head.header("Transfer-Encoding")) {
        if (*encoding != "chunked") {
            return core::fail(
                bad_body(url, "unsupported Transfer-Encoding '" + std::string(*encoding) + "'"));
        }
        framing.chunked = true;
        return framing;
    }
    if (const auto length = head.header("Content-Length")) {
        std::size_t value = 0;
        const auto [end, ec] =
            std::from_chars(length->data(), length->data() + length->size(), value);
        if (ec != std::errc{} || end != length->data() + length->size()) {
            return core::fail(
                bad_body(url, "Content-Length '" + std::string(*length) + "' is not a number"));
        }
        if (value > cap) {
            return core::fail(bad_body(url, "body of " + std::to_string(value) +
                                                " bytes exceeds the " + std::to_string(cap) +
                                                "-byte limit"));
        }
        framing.length = value;
    }
    return framing;
}

/// Whether `body` is complete under `framing`; decodes chunked bodies in place.
core::Result<bool> complete(const Url& url, const Framing& framing, std::string& body, bool eof) {
    if (framing.chunked) {
        // Every chunked body ends "0\r\n...\r\n\r\n": decode only once that could be
        // the end, not after every read (which would be quadratic in the body).
        if (!eof && !body.ends_with("\r\n\r\n")) {
            return false;
        }
        core::Result<std::optional<std::string>> decoded = decode_chunked(body);
        if (!decoded) {
            return core::fail(decoded.error());
        }
        if (std::optional<std::string>& whole = decoded.value(); whole.has_value()) {
            body = std::move(whole.value());
            return true;
        }
        if (eof) {
            return core::fail(bad_body(url, "the connection closed inside a chunked body"));
        }
        return false;
    }
    if (framing.length) {
        if (body.size() >= *framing.length) {
            body.resize(*framing.length);
            return true;
        }
        if (eof) {
            return core::fail(bad_body(url, "the connection closed after " +
                                                std::to_string(body.size()) + " of " +
                                                std::to_string(*framing.length) + " bytes"));
        }
        return false;
    }
    return eof;
}

struct Fetched {
    ResponseHead head;
    std::string body;
};

core::Result<Fetched> fetch_once(const Url& url, const HttpOptions& options) {
    core::Result<std::unique_ptr<Stream>> opened = Stream::open(url, options.timeout);
    if (!opened) {
        return core::fail(opened.error());
    }
    Stream& stream = *opened.value();
    if (auto sent = stream.write(encode_get(url, options.headers)); !sent) {
        return core::fail(sent.error());
    }
    std::string raw;
    std::optional<Fetched> fetched;
    Framing framing;
    std::array<std::uint8_t, 16384> buffer{};
    while (true) {
        if (options.until && std::chrono::steady_clock::now() >= *options.until) {
            return core::fail(core::IoError("update::http_get",
                                            url.to_string() + ": still not all there in time",
                                            "retry on a faster connection"));
        }
        core::Result<std::size_t> got = stream.read(buffer);
        if (!got) {
            return core::fail(got.error());
        }
        const bool eof = got.value() == 0;
        std::string& sink = fetched ? fetched->body : raw;
        sink.append(reinterpret_cast<const char*>(buffer.data()), got.value());
        if (sink.size() > options.max_body + 65536) {
            return core::fail(bad_body(url, "response exceeds the " +
                                                std::to_string(options.max_body) + "-byte limit"));
        }
        if (!fetched) {
            const std::optional<std::size_t> end = head_end(raw);
            if (!end) {
                if (eof) {
                    return core::fail(
                        bad_body(url, "the connection closed before the headers ended"));
                }
                continue;
            }
            core::Result<ResponseHead> head = parse_head(std::string_view(raw).substr(0, *end - 4));
            if (!head) {
                return core::fail(head.error());
            }
            core::Result<Framing> framed = framing_of(url, head.value(), options.max_body);
            if (!framed) {
                return core::fail(framed.error());
            }
            framing = framed.value();
            fetched = Fetched{std::move(head).value(), raw.substr(*end)};
            if (is_redirect(fetched->head.status)) {
                return std::move(*fetched); // the body of a redirect is never read
            }
        }
        core::Result<bool> done = complete(url, framing, fetched->body, eof);
        if (!done) {
            return core::fail(done.error());
        }
        if (done.value()) {
            return std::move(*fetched);
        }
    }
}

} // namespace

core::Result<HttpResponse> http_get(std::string_view url_text, const HttpOptions& options) {
    core::Result<Url> url = parse_url(url_text);
    if (!url) {
        return core::fail(url.error());
    }
    for (int hop = 0; hop <= options.max_redirects; ++hop) {
        core::Result<Fetched> fetched = fetch_once(url.value(), options);
        if (!fetched) {
            return core::fail(fetched.error());
        }
        const ResponseHead& head = fetched.value().head;
        if (!is_redirect(head.status)) {
            return HttpResponse{head.status, std::move(fetched.value().body),
                                url.value().to_string()};
        }
        const auto location = head.header("Location");
        if (!location) {
            return core::fail(bad_body(url.value(), "redirect " + std::to_string(head.status) +
                                                        " without a Location header"));
        }
        url = resolve_location(url.value(), *location);
        if (!url) {
            return core::fail(url.error());
        }
    }
    return core::fail(core::ProtocolError("update::http_get",
                                          std::string(url_text) + ": more than " +
                                              std::to_string(options.max_redirects) + " redirects",
                                          "the release host is misconfigured; retry later"));
}

} // namespace ulsp::update
