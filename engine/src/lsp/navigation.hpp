// The navigation core every L3/L4 method shares: what is under the cursor,
// which definitions it means, where those are, and where they are used.
//
// The overlay rule: an open document's buffer wins over the disk and the
// index for that file. An indexed definition in an open file is re-found in
// the buffer's facts by its identity (qualified name, kind, ordinal — ADR
// 0009) and placed there; the graph says which definitions reference a
// symbol, and each open file's references are re-read from its buffer.
//
// Resolution degrades, never guesses silently (spec §6.1): the index's
// proven edges first, then a same-name definition visible in the document,
// then same-name definitions anywhere — marked uncertain.
#ifndef ULSP_ENGINE_SRC_LSP_NAVIGATION_HPP
#define ULSP_ENGINE_SRC_LSP_NAVIGATION_HPP

#include "engine/index/index_snapshot.hpp"
#include "lsp/service.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using Row = analysis::index::Row;

inline constexpr Row kNoRow = analysis::index::SymbolTable::kNoRow;

/// What the cursor is on.
struct Cursor {
    enum class Kind : std::uint8_t { definition, reference, word };
    Kind kind = Kind::word;
    std::uint32_t index = kNone; // into the facts' defs or refs
    std::string name;
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// The innermost definition containing the cursor, or kNone.
    std::uint32_t enclosing = kNone;
};

/// The identifier `name` inside `span` of `text` (a reference's range may
/// cover `obj.name` or a whole call); `span` itself when it is not there.
analysis::extract::Span identifier_in(std::string_view text, analysis::extract::Span span,
                                      std::string_view name);

/// nullopt when the cursor is on no identifier.
std::optional<Cursor> cursor_at(const DocView& view, const FileFacts& facts, std::uint32_t offset);

/// A definition: indexed (`snap` + `row`), in an open document (`view` +
/// `def`), or both — then the document's position wins.
struct Symbol {
    FolderPtr folder;
    indexer::SnapshotPtr snap;
    Row row = kNoRow;
    ViewPtr view;
    std::uint32_t def = kNone;
    bool certain = true;
    std::string name;
    // A keyword binding is proof about the indexed revision of the callee.
    bool requires_exact_text = false;
};

/// The document's folder, relative path and snapshot (each may be absent).
struct Context {
    FolderPtr folder;
    std::string relative;
    indexer::SnapshotPtr snap;
    std::optional<std::uint32_t> file; // the document's index in `snap`
};

Context context_of(Service& service, const DocView& view);

/// The open document of an indexed file, or null.
ViewPtr open_view(Service& service, const Folder& folder, std::string_view relative);

/// Row `row`'s definition re-found in `live` facts; kNone when it is gone.
std::uint32_t live_def(const indexer::IndexSnapshot& snap, Row row, const FileFacts& live);

/// The snapshot row of definition `def` of `live` (file `file`); kNoRow when not indexed.
Row indexed_row(const indexer::IndexSnapshot& snap, std::uint32_t file, const FileFacts& live,
                std::uint32_t def);

/// Same language or same resolver family. `source` comes from the requesting
/// document, `target` from the indexed file of a candidate row. An empty target
/// (a config file, or a warm cache from before language was recorded) is
/// incompatible: it cannot justify a cross-file guess.
bool language_compatible(std::string_view source, std::string_view target) noexcept;

/// Gate for the global exact-name fallbacks. Markdown section headings are
/// navigable from a Markdown document or a document link only; a Python
/// reference must not land on a heading that shares its name.
bool fallback_language_ok(const indexer::IndexSnapshot& snap, Row row, const DocView& view);

/// A Python binding from the open document's current lexical scopes.
std::optional<analysis::extract::Span> python_local_definition(const DocView& view,
                                                               const FileFacts& facts,
                                                               const Cursor& cursor,
                                                               const std::stop_token& stop);

/// The definitions the cursor means, best first.
std::vector<Symbol> resolve(Service& service, const ViewPtr& view, const Cursor& cursor,
                            const std::stop_token& stop);

/// A symbol for an indexed row, placed in its open document when open.
Symbol symbol_for_row(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
                      Row row, bool certain, const std::stop_token& stop);

/// Texts answers convert positions in, one read per file per request: the
/// open buffer for an open file, else the disk.
class Places {
public:
    explicit Places(Service& service) : service_(service) {}

    struct Text {
        std::string uri;
        const Locator* locator = nullptr;
    };

    Text doc(const ViewPtr& view);
    /// nullopt when the file is unreadable.
    std::optional<Text> file(const Folder& folder, std::string_view relative);

private:
    struct Owned {
        explicit Owned(std::string bytes) : text(std::move(bytes)), locator(text) {}

        std::string text;
        Locator locator;
    };

    Service& service_;
    std::vector<ViewPtr> views_;
    std::map<std::string, std::unique_ptr<Owned>, std::less<>> disk_;
};

/// Where a symbol's definition is.
struct DefPlace {
    Places::Text text;
    analysis::extract::Span name;
    analysis::extract::Span whole;
    const FileFacts* facts = nullptr;
    std::uint32_t def = kNone;
};

std::optional<DefPlace> place(Places& places, const Symbol& symbol, const std::stop_token& stop);

/// One use of a symbol.
struct Site {
    Places::Text text;
    analysis::extract::Span span;
    bool certain = true;
    bool write = false;
    bool declaration = false;
};

/// Where `symbol` is used: the index's reference sites, with each open
/// file's re-read from its buffer; for a symbol only in an open document,
/// its same-name references in that document (uncertain: lexical). The
/// declaration first when asked for.
std::vector<Site> references(Service& service, Places& places, const Symbol& symbol,
                             bool include_declaration, const std::stop_token& stop);

/// `Location` JSON of a definition's name.
rpc::MutVal location_of(rpc::MutDoc& out, const DefPlace& place, text::PositionEncoding encoding);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_NAVIGATION_HPP
