// Message framing for the two stdio protocols — the outermost decode seam.
//   content_length — the LSP base protocol: `Content-Length: N` header lines
//     ended by `\r\n`, a blank line, then N bytes of body. Header names are
//     case-insensitive and every other header (Content-Type) is ignored.
//   newline — the MCP stdio transport: one JSON-RPC message per line, ended by
//     `\n` (a trailing `\r` is tolerated); the message itself holds no newline.
//
// The decoder is pure — bytes in, whole bodies out — and indifferent to where a
// read boundary falls. A malformed header or a frame over the cap is a
// `ProtocolError` naming the header or the cap: a byte stream cannot be
// resynchronised after either, so the connection that owns the decoder closes.
#ifndef ULSP_ENGINE_TRANSPORT_FRAMING_HPP
#define ULSP_ENGINE_TRANSPORT_FRAMING_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::transport {

enum class Framing : std::uint8_t { content_length, newline };

std::string_view to_string(Framing framing) noexcept;

class FrameDecoder {
public:
    /// A frame this large is an attack or a bug, never a document: the biggest
    /// legitimate message is a `didOpen` of one file, and files are capped well below.
    static constexpr std::size_t default_max_frame_bytes = std::size_t{64} << 20;
    /// The LSP header block is a line or two; 8 KiB without a blank line is garbage.
    static constexpr std::size_t max_header_bytes = 8192;

    explicit FrameDecoder(Framing framing, std::size_t max_frame_bytes = default_max_frame_bytes);

    /// Appends bytes as read. Call `next()` until nullopt after every feed.
    void feed(std::string_view bytes);

    /// The next complete body, or nullopt until more bytes arrive. Throws
    /// `ProtocolError` for a malformed header, a declared length over the cap,
    /// or a header block / line that has outgrown its cap without ending.
    std::optional<std::string> next();

    /// True when bytes of an unfinished frame are buffered — at EOF, a truncated message.
    bool has_partial() const noexcept;

    Framing framing() const noexcept { return framing_; }

    /// Bytes that were searched for the end of a line, each time they were: a long line comes
    /// in a thousand reads, and none may look at the whole of it again.
    std::size_t looked_at() const noexcept { return looked_at_; }

private:
    std::optional<std::string> next_content_length();
    std::optional<std::string> next_line();
    std::string_view pending() const noexcept;
    void consume(std::size_t bytes) noexcept;

    Framing framing_;
    std::size_t max_frame_bytes_;
    std::string buffer_;
    std::size_t consumed_ = 0;
    std::size_t searched_ = 0; // of `pending()`: no line ends in it
    std::size_t looked_at_ = 0;
    /// Content-Length of the frame whose header is parsed but whose body is still arriving.
    std::optional<std::size_t> body_length_;
};

/// One framed message. A `newline` body containing `\n` is an `InvariantError`:
/// the encoder (yyjson, compact) never produces one, so it is a bug upstream.
std::string encode_frame(Framing framing, std::string_view body);

} // namespace ulsp::transport

#endif // ULSP_ENGINE_TRANSPORT_FRAMING_HPP
