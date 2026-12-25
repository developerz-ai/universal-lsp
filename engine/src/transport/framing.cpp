#include "engine/transport/framing.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <charconv>
#include <string>
#include <system_error>

namespace ulsp::transport {
namespace {

constexpr std::string_view seam = "transport::FrameDecoder";
constexpr std::string_view header_end = "\r\n\r\n";
/// Compact the buffer once this much consumed prefix has piled up.
constexpr std::size_t compact_threshold = std::size_t{64} << 10;

bool is_blank(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r';
}

std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && is_blank(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_blank(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

bool equals_ignoring_case(std::string_view a, std::string_view b) noexcept {
    return std::ranges::equal(a, b, [](char x, char y) {
        const auto lower = [](char c) {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        };
        return lower(x) == lower(y);
    });
}

/// A header line quoted in an error, cut so a binary blob cannot flood the log.
std::string quoted(std::string_view line) {
    constexpr std::size_t shown = 64;
    std::string out = "'" + std::string(line.substr(0, shown));
    if (line.size() > shown) {
        out += "...";
    }
    return out + "'";
}

core::ProtocolError cap_error(std::string_view what, std::size_t size, std::size_t cap) {
    return core::ProtocolError(std::string(seam),
                               std::string(what) + " of " + std::to_string(size) +
                                   " bytes exceeds the cap of " + std::to_string(cap) + " bytes",
                               "send smaller messages; the cap is FrameDecoder's max_frame_bytes "
                               "(engine/include/engine/transport/framing.hpp)");
}

std::size_t parse_length(std::string_view value, std::size_t cap) {
    std::uint64_t length = 0;
    const char* end = value.data() + value.size();
    const auto [ptr, ec] = std::from_chars(value.data(), end, length);
    if (value.empty() || ec != std::errc{} || ptr != end) {
        throw core::ProtocolError(std::string(seam),
                                  "Content-Length value " + quoted(value) +
                                      " is not a non-negative decimal integer",
                                  "send `Content-Length: <bytes of the UTF-8 body>`");
    }
    if (length > cap) {
        throw cap_error("Content-Length", static_cast<std::size_t>(length), cap);
    }
    return static_cast<std::size_t>(length);
}

/// Parses the header block (without its terminating blank line).
std::size_t parse_headers(std::string_view block, std::size_t cap) {
    std::optional<std::size_t> length;
    while (!block.empty()) {
        const std::size_t eol = block.find("\r\n");
        const std::string_view line = block.substr(0, eol);
        block = eol == std::string_view::npos ? std::string_view{} : block.substr(eol + 2);
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            throw core::ProtocolError(
                std::string(seam), "header line " + quoted(line) + " has no ':'",
                "frame each message as `Content-Length: N\\r\\n\\r\\n<body>`");
        }
        if (!equals_ignoring_case(trim(line.substr(0, colon)), "content-length")) {
            continue; // Content-Type and friends: allowed, and meaningless to us
        }
        const std::size_t value = parse_length(trim(line.substr(colon + 1)), cap);
        if (length && *length != value) {
            throw core::ProtocolError(std::string(seam),
                                      "two Content-Length headers disagree: " +
                                          std::to_string(*length) + " and " + std::to_string(value),
                                      "send exactly one Content-Length header per message");
        }
        length = value;
    }
    if (!length) {
        throw core::ProtocolError(std::string(seam), "header block has no Content-Length",
                                  "every LSP message starts with `Content-Length: N\\r\\n\\r\\n`");
    }
    return *length;
}

} // namespace

std::string_view to_string(Framing framing) noexcept {
    switch (framing) {
    case Framing::content_length:
        return "content-length";
    case Framing::newline:
        return "newline";
    }
    return "unknown";
}

FrameDecoder::FrameDecoder(Framing framing, std::size_t max_frame_bytes)
    : framing_(framing), max_frame_bytes_(max_frame_bytes) {
    if (max_frame_bytes_ == 0) {
        throw core::InvariantError(std::string(seam), "max_frame_bytes is 0",
                                   "pass a positive cap, or the default");
    }
}

void FrameDecoder::feed(std::string_view bytes) {
    buffer_.append(bytes);
}

std::optional<std::string> FrameDecoder::next() {
    switch (framing_) {
    case Framing::content_length:
        return next_content_length();
    case Framing::newline:
        return next_line();
    }
    return std::nullopt;
}

bool FrameDecoder::has_partial() const noexcept {
    if (body_length_) {
        return true;
    }
    return std::ranges::any_of(pending(), [](char c) { return !is_blank(c) && c != '\n'; });
}

std::string_view FrameDecoder::pending() const noexcept {
    return std::string_view{buffer_}.substr(consumed_);
}

void FrameDecoder::consume(std::size_t bytes) noexcept {
    consumed_ += bytes;
    if (consumed_ == buffer_.size()) {
        buffer_.clear();
        consumed_ = 0;
    } else if (consumed_ >= compact_threshold && consumed_ * 2 >= buffer_.size()) {
        buffer_.erase(0, consumed_);
        consumed_ = 0;
    }
}

std::optional<std::string> FrameDecoder::next_content_length() {
    if (!body_length_) {
        const std::string_view head = pending();
        const std::size_t end = head.find(header_end);
        if (end == std::string_view::npos) {
            if (head.size() > max_header_bytes) {
                throw cap_error("unterminated header block", head.size(), max_header_bytes);
            }
            return std::nullopt;
        }
        if (end > max_header_bytes) {
            throw cap_error("header block", end, max_header_bytes);
        }
        body_length_ = parse_headers(head.substr(0, end), max_frame_bytes_);
        consume(end + header_end.size());
    }
    const std::size_t length = *body_length_;
    if (pending().size() < length) {
        return std::nullopt;
    }
    std::string body(pending().substr(0, length));
    consume(length);
    body_length_.reset();
    return body;
}

std::optional<std::string> FrameDecoder::next_line() {
    for (;;) {
        const std::string_view rest = pending();
        const std::string_view unsearched = rest.substr(searched_);
        const std::size_t looked_at = std::min(unsearched.find('\n'), unsearched.size());
        looked_at_ += looked_at;
        searched_ += looked_at;
        const std::size_t line_size = searched_;
        if (line_size > max_frame_bytes_) {
            throw cap_error("message line", line_size, max_frame_bytes_);
        }
        if (line_size == rest.size()) {
            return std::nullopt;
        }
        std::string_view line = rest.substr(0, line_size);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::string body = trim(line).empty() ? std::string{} : std::string(line);
        consume(line_size + 1); // invalidates `line`; `body` is a copy
        searched_ = 0;
        if (!body.empty()) {
            return body;
        }
    }
}

std::string encode_frame(Framing framing, std::string_view body) {
    switch (framing) {
    case Framing::content_length:
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + std::string(body);
    case Framing::newline:
        if (body.find('\n') != std::string_view::npos) {
            throw core::InvariantError("transport::encode_frame",
                                       "a newline-framed body contains '\\n'",
                                       "serialise JSON compactly (rpc::MutDoc::write never "
                                       "emits a raw newline)");
        }
        return std::string(body) + "\n";
    }
    return {};
}

} // namespace ulsp::transport
