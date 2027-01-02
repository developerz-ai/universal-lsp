// The navigation core every L3/L4 method shares: what is under the cursor,
// which definitions it means, where those are, and where they are used.
//
// The overlay rule: an open document's buffer wins over the disk and the
// index for that file. An indexed definition in an open file is re-found in
// the buffer's facts by its identity (qualified name, kind, ordinal — ADR
// 0009) and placed there; the graph says which definitions reference a
// symbol, and each open file's references are re-read from its buffer, where
// an edge proves only what still stands as it was indexed (unsaved.hpp).
//
// Resolution degrades, never guesses silently (spec §6.1): a local of the
// document first (locals.hpp), then the index's
// proven edges, then a same-name definition visible in the document,
// then same-name definitions anywhere in the source's language family —
// marked uncertain.
#ifndef ULSP_ENGINE_SRC_LSP_NAVIGATION_HPP
#define ULSP_ENGINE_SRC_LSP_NAVIGATION_HPP

#include "engine/core/hash.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/locals.hpp"
#include "lsp/service.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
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

using indexer::identifier_in;

/// The innermost definition containing `offset`, or kNone.
std::uint32_t enclosing_def(const FileFacts& facts, std::uint32_t offset) noexcept;

/// Whether `def` is `scope` or in it; anything is in kNone, the file.
bool within(const FileFacts& facts, std::uint32_t def, std::uint32_t scope);

/// nullopt when the cursor is on no identifier.
std::optional<Cursor> cursor_at(const DocView& view, const FileFacts& facts, std::uint32_t offset);

/// A definition: indexed (`snap` + `row`), in an open document (`view` +
/// `def`), or both — then the document's position wins. Or a local of an open
/// document (`local`), or a parameter a call names (`param`): neither has a row.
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
    // A Python parameter (a FileFacts::params row, not a definition): of
    // `view`'s facts when set, else of snapshot file `param_file`.
    std::uint32_t param = kNone;
    std::uint32_t param_file = kNone;
    // That parameter in the indexed text of `param_file`.
    std::uint32_t param_indexed = kNone;
    // A local or a parameter of `view`; `def` is set when it is a definition too.
    std::optional<Local> local = std::nullopt;
    // A syntax-only declaration with no named definition row.
    std::optional<analysis::extract::Span> syntax_span = std::nullopt;
    // A file of `snap`, whole: what the module `"./till"` is. Only a jump goes there, and the
    // hierarchy of what it runs outside of any definition: there a document that the index has not
    // is its `view`, with no definition and no module.
    std::uint32_t module = kNone;
    // Not certain, and nothing but the name speaks for it: no edge, no type, no place. A jump may
    // offer it; nothing is said to call it.
    bool namesake = false;
};

/// The document's folder, relative path and snapshot (each may be absent).
struct Context {
    FolderPtr folder;
    std::string relative;
    indexer::SnapshotPtr snap;
    std::optional<std::uint32_t> file; // the document's index in `snap`
};

Context context_of(Service& service, const DocView& view, const std::stop_token& stop);

/// The open document of an indexed file, or null.
ViewPtr open_view(Service& service, const Folder& folder, std::string_view relative);

/// Row `row`'s definition re-found in the document `view` of its file, also where a type around it
/// has another name there (renamed_defs.hpp); kNone when it is gone, or is called otherwise itself.
std::uint32_t live_def(const indexer::IndexSnapshot& snap, Row row, const DocView& view,
                       const std::stop_token& stop);

/// The definition of `in` that `def` of `from` is, by its identity, and of several of one name by
/// the parameters that a language tells them apart by; kNone when it has none.
std::uint32_t def_like(const FileFacts& from, std::uint32_t def, const FileFacts& in);

/// Whether the facts tell `def` from another of its name by what it takes, for def_like().
bool told_by_what_it_takes(const FileFacts& facts, std::uint32_t def);

/// That as a text which another text of the file is compared with; "" where they do not.
std::string what_it_takes(const FileFacts& facts, std::uint32_t def);

/// The snapshot row of definition `def` of `live` (file `file`); kNoRow when not indexed.
Row indexed_row(const indexer::IndexSnapshot& snap, std::uint32_t file, const FileFacts& live,
                std::uint32_t def);
/// The same of the document `view`, as live_def() finds it.
Row indexed_row(const indexer::IndexSnapshot& snap, std::uint32_t file, const DocView& view,
                std::uint32_t def, const std::stop_token& stop);

/// Parameter `parameter` of an indexed file in the document `view` of it: of the same function, and
/// bound by a label if it was. kNone: that has it no more.
std::uint32_t live_param(const indexer::IndexSnapshot& snap, indexer::ParameterRef parameter,
                         const DocView& view, const std::stop_token& stop);
/// The same the other way round: what `param` of the document `view` is in file `file`.
std::uint32_t indexed_param(const indexer::IndexSnapshot& snap, std::uint32_t file,
                            const DocView& view, std::uint32_t param, const std::stop_token& stop);

/// `symbol` is a definition of `view` that the bare name at `cursor` does not see: `run()` below
/// `check(function run() {})`.
bool out_of_sight(const Symbol& symbol, const DocView& view, const Cursor& cursor,
                  const std::stop_token& stop);

/// The definitions the cursor means, best first. Who asks at many places of one document asks with
/// one Asked (asked.hpp).
std::vector<Symbol> resolve(Service& service, const ViewPtr& view, const Cursor& cursor,
                            const std::stop_token& stop);

/// The same for a name that is no local, whatever local has its name.
std::vector<Symbol> resolve_past_locals(Service& service, const ViewPtr& view, const Cursor& cursor,
                                        const std::stop_token& stop);

/// Same-name guesses answer at most this many definitions.
inline constexpr std::size_t kMaxGuesses = 50;

/// Visits the live indexed rows named `name` that a `language` source can mean:
/// those of its family (LanguageRegistry::family) only, never a config key or
/// a Markdown heading for code, until `visit` returns false — so a caller that
/// needs a few never walks a bucket of thousands. Every same-name guess goes
/// through here.
void for_same_name_rows(const indexer::IndexSnapshot& snap, std::string_view name,
                        std::string_view language, const std::function<bool(Row)>& visit);

/// The other declarations, and the definition, of the C/C++ function `symbol` is.
std::vector<Symbol> twins(Service& service, const Symbol& symbol, const std::stop_token& stop);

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
        /// Of the text: a file of the index that has the same is this text.
        core::Hash128 content{};
        /// Of the client's document; nullopt when this is the file on disk.
        std::optional<std::int64_t> version = std::nullopt;
    };

    Text doc(const ViewPtr& view);
    /// nullopt when the file is unreadable.
    std::optional<Text> file(const Folder& folder, std::string_view relative);

    /// How many bytes of files it holds, for as long as it is there.
    std::size_t held() const noexcept { return held_; }

private:
    struct Owned {
        explicit Owned(std::string bytes)
            : text(std::move(bytes)), locator(text), content(core::hash128(text)) {}

        std::string text;
        Locator locator;
        core::Hash128 content;
    };

    Service& service_;
    std::vector<ViewPtr> views_;
    std::map<std::string, std::unique_ptr<Owned>, std::less<>> disk_;
    std::size_t held_ = 0;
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

/// assist.cpp: the definition's signature span on one line, else the first line of its range.
std::string signature_of(const DefPlace& at);

/// One use of a symbol.
struct Site {
    Places::Text text;
    analysis::extract::Span span;
    bool certain = true;
    bool write = false;
    bool declaration = false;
    /// The text of a buffer proves it, by what the index has not (live_uses).
    bool by_text = false;
    bool overloaded = false; // as LiveUse::overloaded
};

struct UsesOfMany; // uses_of_many.hpp

/// The scoped variable that `symbol` is in the file that declares it, open or on disk:
/// what proves its uses there. nullopt when it is none.
std::optional<Local> own_local(Service& service, const Symbol& symbol, const std::stop_token& stop);

/// Where `symbol` is used: the index's reference sites, with each open
/// file's re-read from its buffer (live_uses), and those of the documents that the index has not
/// (unsaved_uses). For a symbol only in an open document, the uses in all of them, and what the
/// index has of it under the name that it had. The declaration first when asked for. `many`: of
/// several symbols, `symbol` among them.
std::vector<Site> references(Service& service, Places& places, const Symbol& symbol,
                             bool include_declaration, const std::stop_token& stop,
                             UsesOfMany* many = nullptr);

/// The same, and the uses of `symbol` that spell another name, so no rename of it may touch them:
/// where an instance is made of the type it is a constructor of, and where an import gives it
/// another name (indexer::construction_sites, alias_sites). What an editor lists, and counts.
std::vector<Site> all_uses(Service& service, Places& places, const Symbol& symbol,
                           bool include_declaration, const std::stop_token& stop,
                           UsesOfMany* many = nullptr);

/// How the text is searched for the symbol's name: an open document's from its buffer.
indexer::NameScan name_scan(Service& service, const Symbol& symbol, std::size_t limit,
                            const std::stop_token& stop);

/// Declarations first, then by place, one site for each place.
void unique_sites(std::vector<Site>& sites);

/// `Location` JSON of a definition's name.
rpc::MutVal location_of(rpc::MutDoc& out, const DefPlace& place, text::PositionEncoding encoding);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_NAVIGATION_HPP
