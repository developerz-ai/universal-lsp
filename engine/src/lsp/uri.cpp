#include "engine/lsp/uri.hpp"

#include "engine/core/error.hpp"
#include "engine/core/path_encoding.hpp"

#include <array>
#include <cctype>

namespace ulsp::lsp {
namespace {

constexpr std::string_view scheme = "file://";

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string percent_decode(std::string_view text, std::string_view uri) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            out.push_back(text[i]);
            continue;
        }
        const int high = i + 2 < text.size() ? hex_value(text[i + 1]) : -1;
        const int low = i + 2 < text.size() ? hex_value(text[i + 2]) : -1;
        if (high < 0 || low < 0) {
            throw core::ProtocolError(
                "lsp::uri_to_path",
                "malformed percent escape at byte " + std::to_string(i) + " of '" +
                    std::string(uri) + "'",
                "send URIs percent-encoded per RFC 3986 (%XX, two hex digits)");
        }
        out.push_back(static_cast<char>((high << 4) | low));
        i += 2;
    }
    if (out.find('\0') != std::string::npos) { // the disk would read no further
        throw core::ProtocolError("lsp::uri_to_path", "a zero byte in '" + std::string(uri) + "'",
                                  "send the URI of a file: no path has one");
    }
    return out;
}

bool unreserved(unsigned char c) noexcept {
    return std::isalnum(c) != 0 || c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
}

} // namespace

std::optional<std::filesystem::path> uri_to_path(std::string_view uri) {
    if (uri.size() < scheme.size()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < scheme.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(uri[i])) != scheme[i]) {
            return std::nullopt;
        }
    }
    std::string_view rest = uri.substr(scheme.size());
    if (rest.starts_with("localhost/")) {
        rest.remove_prefix(std::string_view("localhost").size());
    }
    if (!rest.starts_with('/')) {
        return std::nullopt; // file://host/share: not a local path
    }
    if (const auto cut = rest.find_first_of("?#"); cut != std::string_view::npos) {
        rest = rest.substr(0, cut);
    }
    std::string path = percent_decode(rest, uri);
#if defined(_WIN32)
    // file:///c:/x -> c:/x
    if (path.size() >= 3 && path[0] == '/' && std::isalpha(static_cast<unsigned char>(path[1])) &&
        path[2] == ':') {
        path.erase(0, 1);
    }
#endif
    return core::path_from_utf8(path);
}

std::string path_to_uri(const std::filesystem::path& absolute) {
    std::string path = core::path_to_utf8(absolute);
    if (!path.starts_with('/')) {
        path.insert(path.begin(), '/'); // c:/x -> /c:/x
    }
    constexpr std::array<char, 16> digits{'0', '1', '2', '3', '4', '5', '6', '7',
                                          '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
    std::string out(scheme);
    for (const char c : path) {
        const auto u = static_cast<unsigned char>(c);
        if (unreserved(u)) {
            out.push_back(c);
            continue;
        }
        out.push_back('%');
        out.push_back(digits[u >> 4U]);
        out.push_back(digits[u & 0x0FU]);
    }
    return out;
}

} // namespace ulsp::lsp
