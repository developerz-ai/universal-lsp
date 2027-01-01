// The sites of an editor's rename beside the index: which of them stand in an indexed file, and
// what the text there says of those that an edge gave.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_SITES_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_SITES_HPP

#include "engine/index/name_uses.hpp"
#include "lsp/navigation.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// What the scopes of its document say is at `begin` of `uri`, when that is `own`. No
/// text has to be read for it: the parameter of `constructor(private store: Store)` is a
/// local to whoever reads `store.trim()` alone, and it is the property too.
const analysis::parse::LocalNames::Use* own_use(const std::optional<Local>& own,
                                                std::string_view uri, std::uint32_t begin);

/// The indexed files by the URI a site in them has; none for a symbol the index has not. One
/// serves a whole rename: it costs a look at every file.
using FilesByUri = std::map<std::string, std::uint32_t, std::less<>>;

FilesByUri files_by_uri(Service& service, const Symbol& symbol);

struct Edit;

std::string source_path(std::string_view uri);

/// Checks the actual replacements against the current text and expands escaped spans.
/// A Rust local gets its edition from the open document's owning index, if known.
void validate_rename_edits(Service& service, const Symbol& symbol, const FilesByUri& indexed,
                           std::vector<Edit>& edits, const std::stop_token& stop);

/// The sites in indexed files, as the index reads a place in them.
struct IndexedPlaces {
    std::vector<indexer::SitePlace> places;
    std::vector<std::size_t> site; // of each place, into the sites
};

IndexedPlaces indexed_places(const FilesByUri& files, const Symbol& symbol,
                             const std::vector<Site>& sites);

/// An edge speaks for a whole function: reads each of `sites`, a list for each of `symbols`, to
/// tell `io.load` from the `json.load` beside it (indexer::site_meanings), and drops what is
/// another's, or another name of it (indexer::by_another_name). `own` is the first symbol; the
/// others are of its snapshot.
void settle_sites(Service& service, const FilesByUri& files, const std::vector<Symbol>& symbols,
                  const std::optional<Local>& own, std::vector<std::vector<Site>>& sites,
                  const std::stop_token& stop);

/// Drops of `sites`, all that the rename writes, those that the index proves to mean a definition
/// that is none of them, whatever they were found by (index/proven_elsewhere.hpp). What the scopes
/// say of `own` stays.
void leave_proven_elsewhere(const FilesByUri& files, const Symbol& symbol,
                            const std::optional<Local>& own, std::vector<Site>& sites);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_SITES_HPP
