// The open-document text store: what `didOpen` / `didChange` / `didClose` say
// an editor's buffers hold. Positions arrive in the negotiated wire encoding
// and are converted here, through text::LineIndex, the moment they enter —
// after this seam every offset is a UTF-8 byte (docs/engine/position-encoding.md).
//
// Thread model: one document's notifications run on one interactive worker,
// in order (the dispatcher's lane key is the URI), so a document has one
// writer. The mutex guards the map against other documents' workers and
// against readers; it is never held across anything but a text splice.
#ifndef ULSP_ENGINE_LSP_DOCUMENT_STORE_HPP
#define ULSP_ENGINE_LSP_DOCUMENT_STORE_HPP

#include "engine/text/position.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp {

struct WireRange {
    text::WirePosition start;
    text::WirePosition end;
};

/// One applied change in internal offsets: bytes [begin, end) of the text
/// before it became `text`.
struct ByteEdit {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::string text;
};

/// One `TextDocumentContentChangeEvent`: a range edit, or the whole text when
/// `range` is absent.
struct ContentChange {
    std::optional<WireRange> range;
    std::string text;
};

class DocumentStore {
public:
    /// Throws `ProtocolError` when `uri` is already open.
    void open(std::string uri, std::string language_id, std::int64_t version, std::string text);

    /// Applies `changes` in order, each against the text the previous one left
    /// (LSP 3.17). All or nothing: on a `ProtocolError` — unknown document,
    /// version not increasing, a position inside a character, end before start
    /// — the document keeps its previous text and version. Returns the edits
    /// applied, in order, converted to byte offsets.
    std::vector<ByteEdit> change(std::string_view uri, std::int64_t version,
                                 std::span<const ContentChange> changes,
                                 text::PositionEncoding encoding);

    /// Throws `ProtocolError` when `uri` is not open.
    void close(std::string_view uri);

    std::optional<std::string> text(std::string_view uri) const;
    std::optional<std::int64_t> version(std::string_view uri) const;

private:
    struct Document {
        std::string language_id;
        std::int64_t version = 0;
        std::string text;
    };

    mutable std::mutex mutex_;
    std::map<std::string, Document, std::less<>> documents_;
};

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_DOCUMENT_STORE_HPP
