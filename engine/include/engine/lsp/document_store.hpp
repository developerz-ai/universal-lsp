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
#include <variant>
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

/// A text that a document has as a whole, with nothing of the one before it.
struct WholeText {
    std::string language_id;
    std::string text;
};

/// A document is in step while its text here is the editor's. A change that cannot be applied puts
/// it out of step: the next one is of a text that is not here, and so is all that is said of it
/// from then on. Only a whole text puts it back.
class DocumentStore {
public:
    /// The whole text of a document, new or not.
    void open(std::string uri, std::string language_id, std::int64_t version, std::string text);

    /// Applies `changes` in order, each against the text the previous one left
    /// (LSP 3.17). All or nothing: on a `ProtocolError` — unknown document,
    /// version not increasing, a position inside a character, end before start
    /// — the document keeps its previous text and version, and the caller has to lose() it:
    /// so has it to for a change that it cannot even read.
    /// Returns the edits applied, in order, converted to byte offsets. Of a
    /// document that is out of step what comes before the last whole text of
    /// `changes` is not looked at, nor the version: the result is a WholeText.
    std::variant<std::vector<ByteEdit>, WholeText> change(std::string_view uri,
                                                          std::int64_t version,
                                                          std::span<const ContentChange> changes,
                                                          text::PositionEncoding encoding);

    /// The text of `uri` here is not the editor's any more. False when that was known, or when it
    /// is not open: a change of what nobody opened says nothing of a document.
    bool lose(std::string_view uri);
    /// The same of one whose `didOpen` could not be read, which is open to the editor.
    /// `language_id`: what that says all the same, "" for nothing: the whole text that comes says
    /// it no more.
    bool lose_unread(std::string uri, std::string_view language_id);
    /// Whether it is open and in step.
    bool in_step(std::string_view uri) const;

    /// Throws `ProtocolError` when `uri` is not open.
    void close(std::string_view uri);

    std::optional<std::string> text(std::string_view uri) const;
    std::optional<std::int64_t> version(std::string_view uri) const;

private:
    struct Document {
        std::string language_id;
        std::int64_t version = 0;
        std::string text;
        bool in_step = true;
    };

    mutable std::mutex mutex_;
    std::map<std::string, Document, std::less<>> documents_;
};

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_DOCUMENT_STORE_HPP
