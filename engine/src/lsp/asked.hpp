// What a request asks about one document, at one place of it or at each: all of one snapshot, and
// what is read of the index for one place serves the others.
#ifndef ULSP_ENGINE_SRC_LSP_ASKED_HPP
#define ULSP_ENGINE_SRC_LSP_ASKED_HPP

#include "index/file_refs.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::lsp::detail {

class Asked {
public:
    Asked(Service& backend, const ViewPtr& document, const std::stop_token& stopping);
    /// Of the snapshot of `context`, which is the document's.
    Asked(Service& backend, ViewPtr document, Context context, std::stop_token stopping);

    /// The row of the document's definition `def`; kNoRow: only the document has it.
    Row row(std::uint32_t def) const;

    /// A symbol for the document's definition `def`, called `name` there.
    Symbol symbol(std::uint32_t def, bool certain, std::string name) const;

    /// The edges by which node `source` uses what is called `name`.
    std::span<const indexer::QueryEdge> uses(std::uint32_t source, std::string_view name);

    /// What was read of the files of the snapshot. Not without one.
    indexer::FileRefs& read();

    /// Whether `ref` calls what may be of a function that the file did not see when it was indexed:
    /// an
    /// `#include` that was typed since brings one of the name, and C++ takes the one that fits
    /// best. Which that is nobody has asked.
    bool overloaded_anew(std::uint32_t ref);

    /// Whether such an `#include` brings `symbol`.
    bool brings(const Symbol& symbol);

    /// What the cursor is on at reference `ref` of the document.
    Cursor cursor(std::uint32_t ref) const;
    /// The same where that writes what is called `name`, by writes(): `level=` at `till.level = 1`.
    Cursor cursor(std::uint32_t ref, std::string name) const;

    Service& service;
    const ViewPtr view;
    const Context ctx;
    const std::stop_token stop;
    const FileFacts& facts;
    /// The document as it was indexed; null when it was not.
    const indexer::RecordPtr record;
    /// That is the text that the document has.
    const bool indexed;

private:
    /// The files that the document includes and that the indexed text did not; of C++ alone.
    const std::set<std::string, std::less<>>& included_anew();

    std::optional<std::set<std::string, std::less<>>> included_; // once asked
    std::map<std::string_view, bool> overloaded_;                // by name
    std::unique_ptr<indexer::FileRefs> read_;
    /// By source, then by the name of what is used.
    std::map<std::uint32_t, std::unordered_map<std::string_view, std::vector<indexer::QueryEdge>>>
        uses_;
};

/// The definitions the cursor means, best first.
std::vector<Symbol> resolve(Asked& ask, const Cursor& cursor);

/// The same for a name that is no local, whatever local has its name.
std::vector<Symbol> resolve_past_locals(Asked& ask, const Cursor& cursor);

/// The same for a name that an import says more of than the index does: in its statement, whatever
/// is called so here, and where an alias alone has the name. A module is no definition: there it is
/// nothing (imported.cpp).
std::vector<Symbol> resolve_imported(Asked& ask, const Cursor& cursor);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_ASKED_HPP
