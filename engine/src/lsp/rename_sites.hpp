// The sites of an editor's rename beside the index: which of them stand in an indexed file, and
// what the text there says of those that an edge gave.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_SITES_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_SITES_HPP

#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "lsp/navigation.hpp"
#include "lsp/unsaved_documents.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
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

/// Refuses where one of `edits` leaves no name in its place, or one that means something else to
/// the language there: a reserved word (indexer::rename_targets). An escape that stands before a
/// name,
/// `@class`, is of the edit then. A local of Rust gets its edition from the index that the open
/// document belongs to.
void refuse_broken(Service& service, const Symbol& symbol, const FilesByUri& indexed,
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
/// another's, or another name of it (indexer::by_another_name). What the text of a buffer has
/// proven (Site::by_text) stays so. `own` is the first symbol; the others are of its snapshot, but
/// for those at the end that only documents have, whose sites stay as they are.
void settle_sites(Service& service, const FilesByUri& files, const std::vector<Symbol>& symbols,
                  const std::optional<Local>& own, std::vector<std::vector<Site>>& sites,
                  const std::stop_token& stop);

/// Adds to `sites` the uses that an edge is certain of and a rename is not
/// (index/trusted_sites.hpp), and takes the proof from those that are there. Of a buffer that is
/// not what was indexed the place is where it stood then.
void add_trusted(Places& places, const FilesByUri& files, const Symbol& symbol,
                 std::vector<Site>& sites);

/// Drops of `sites`, all that the rename writes, those that the index proves to mean a definition
/// that is none of them, whatever they were found by (index/proven_elsewhere.hpp). What the scopes
/// say of `own` stays.
void leave_proven_elsewhere(const FilesByUri& files, const Symbol& symbol,
                            const std::optional<Local>& own, std::vector<Site>& sites);

/// What is called by the new name already where the old one is used.
struct NameTaken {
    std::set<std::string> lines;   // `file:///till.py:4`
    std::vector<Symbol> elsewhere; // that no text there declares, and that is seen all the same
};

/// That of `symbol` and of what is renamed with it, `family`, whose names stand at `sites`: by the
/// index where a file is as it was read (index/taken_names.hpp), and by its own text in each of
/// `documents`, those that are not saved, and for a symbol that the index has not.
NameTaken taken_at_sites(Service& service, Places& places, const Symbol& symbol,
                         const indexer::NameFamily& family, const FilesByUri& files,
                         const std::vector<Site>& sites, const std::vector<Unsaved>& documents,
                         const std::string& new_name, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_SITES_HPP
