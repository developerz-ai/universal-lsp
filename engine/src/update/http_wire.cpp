#include "engine/update/http_wire.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <system_error>

namespace ulsp::update {
namespace {

core::ProtocolError bad_url(std::string_view text, const std::string& problem) {
    return core::ProtocolError("update::parse_url", "'" + std::string(text) + "': " + problem,
                               "use an https:// URL (http:// only to 127.0.0.1 or localhost)");
}

core::ProtocolError bad_response(const std::string& problem) {
    return core::ProtocolError("update::http", problem,
                               "retry; if it persists the server or a proxy is broken");
}

bool iequals(std::string_view a, std::string_view b) noexcept {
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) ==
               std::tolower(static_cast<unsigned char>(y));
    });
}

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

} // namespace

std::string Url::to_string() const {
    std::string out = tls ? "https://" : "http://";
    out += host;
    if (port != (tls ? 443 : 80)) {
        out += ':' + std::to_string(port);
    }
    return out + target;
}

bool is_loopback_host(std::string_view host) noexcept {
    return host == "localhost" || host == "127.0.0.1" || host == "[::1]";
}

core::Result<Url> parse_url(std::string_view text) {
    Url url;
    std::string_view rest = text;
    if (rest.starts_with("https://")) {
        rest.remove_prefix(8);
    } else if (rest.starts_with("http://")) {
        url.tls = false;
        url.port = 80;
        rest.remove_prefix(7);
    } else {
        return core::fail(bad_url(text, "the scheme is not https:// or http://"));
    }
    const std::size_t slash = rest.find('/');
    std::string_view authority = rest.substr(0, slash);
    url.target = slash == std::string_view::npos ? "/" : std::string(rest.substr(slash));
    if (authority.find('@') != std::string_view::npos) {
        return core::fail(bad_url(text, "credentials in a URL are refused"));
    }
    // A bracketed IPv6 literal keeps its colons; the port follows the bracket.
    const std::size_t colon =
        authority.starts_with('[') ? authority.find("]:") : authority.rfind(':');
    if (colon != std::string_view::npos) {
        const std::size_t digits = authority[colon] == ']' ? colon + 2 : colon + 1;
        const std::string_view port = authority.substr(digits);
        unsigned value = 0;
        const auto [end, ec] = std::from_chars(port.data(), port.data() + port.size(), value);
        if (ec != std::errc{} || end != port.data() + port.size() || value == 0 ||
            value > std::numeric_limits<std::uint16_t>::max()) {
            return core::fail(bad_url(text, "the port is not a number in 1-65535"));
        }
        url.port = static_cast<std::uint16_t>(value);
        authority = authority.substr(0, authority[colon] == ']' ? colon + 1 : colon);
    }
    if (authority.empty()) {
        return core::fail(bad_url(text, "the host is empty"));
    }
    url.host = std::string(authority);
    for (const char c : url.target) {
        if (c <= ' ' || c == 0x7f) {
            return core::fail(bad_url(text, "the path holds whitespace or a control byte"));
        }
    }
    if (!url.tls && !is_loopback_host(url.host)) {
        return core::fail(bad_url(text, "plain http is refused off the loopback interface"));
    }
    return url;
}

core::Result<Url> resolve_location(const Url& base, std::string_view location) {
    if (location.starts_with('/') && !location.starts_with("//")) {
        Url next = base;
        next.target = std::string(location);
        return parse_url(next.to_string());
    }
    auto next = parse_url(location);
    if (next && base.tls && !next.value().tls) {
        return core::fail(core::IoError("update::resolve_location",
                                        "'" + base.host + "' redirects from https to '" +
                                            next.value().to_string() + "'",
                                        "the server or the network is misconfigured; retry later"));
    }
    return next;
}

std::string encode_get(const Url& url, const std::vector<Header>& extra) {
    std::string out = "GET " + url.target + " HTTP/1.1\r\nHost: " + url.host;
    if (url.port != (url.tls ? 443 : 80)) {
        out += ':' + std::to_string(url.port);
    }
    out += "\r\nConnection: close\r\n";
    for (const auto& [name, value] : extra) {
        out += name;
        out += ": ";
        out += value;
        out += "\r\n";
    }
    return out + "\r\n";
}

std::optional<std::string_view> ResponseHead::header(std::string_view name) const {
    for (const auto& [key, value] : headers) {
        if (iequals(key, name)) {
            return std::string_view(value);
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> head_end(std::string_view bytes) noexcept {
    const std::size_t at = bytes.find("\r\n\r\n");
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    return at + 4;
}

core::Result<ResponseHead> parse_head(std::string_view head) {
    ResponseHead out;
    std::size_t line_end = head.find("\r\n");
    const std::string_view status_line = head.substr(0, line_end);
    // "HTTP/1.x NNN reason"
    if (!status_line.starts_with("HTTP/1.") || status_line.size() < 12 || status_line[8] != ' ') {
        return core::fail(bad_response("not an HTTP/1.x status line: '" +
                                       std::string(status_line.substr(0, 64)) + "'"));
    }
    const std::string_view code = status_line.substr(9, 3);
    const auto [end, ec] = std::from_chars(code.data(), code.data() + 3, out.status);
    if (ec != std::errc{} || end != code.data() + 3 || out.status < 100) {
        return core::fail(bad_response("status code '" + std::string(code) + "' is not 3 digits"));
    }
    while (line_end != std::string_view::npos) {
        const std::size_t start = line_end + 2;
        line_end = head.find("\r\n", start);
        const std::string_view line = head.substr(start, line_end - start);
        if (line.empty()) {
            continue;
        }
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            return core::fail(
                bad_response("header line without a name: '" + std::string(line) + "'"));
        }
        out.headers.emplace_back(std::string(line.substr(0, colon)),
                                 std::string(trim(line.substr(colon + 1))));
    }
    return out;
}

core::Result<std::optional<std::string>> decode_chunked(std::string_view body) {
    std::string out;
    std::size_t at = 0;
    while (true) {
        const std::size_t line_end = body.find("\r\n", at);
        if (line_end == std::string_view::npos) {
            return std::optional<std::string>{};
        }
        std::string_view size_text = body.substr(at, line_end - at);
        size_text = size_text.substr(0, size_text.find(';')); // chunk extensions
        std::size_t size = 0;
        const auto [end, ec] =
            std::from_chars(size_text.data(), size_text.data() + size_text.size(), size, 16);
        if (ec != std::errc{} || end != size_text.data() + size_text.size() || size_text.empty()) {
            return core::fail(
                bad_response("chunk size '" + std::string(size_text) + "' is not hexadecimal"));
        }
        const std::size_t data = line_end + 2;
        if (size == 0) {
            // Trailers (ignored), then the final empty line.
            const std::size_t trailer_end = body.find("\r\n\r\n", line_end);
            if (body.substr(data, 2) == "\r\n" || trailer_end != std::string_view::npos) {
                return std::optional<std::string>(std::move(out));
            }
            return std::optional<std::string>{};
        }
        if (size > body.size() || body.size() - data < size + 2) {
            return std::optional<std::string>{};
        }
        if (body.substr(data + size, 2) != "\r\n") {
            return core::fail(bad_response("chunk of " + std::to_string(size) +
                                           " bytes is not followed by CRLF"));
        }
        out.append(body.substr(data, size));
        at = data + size + 2;
    }
}

} // namespace ulsp::update
