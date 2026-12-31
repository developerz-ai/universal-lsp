// The saved files whose imports lead through a text that is not saved. `from till import open` was
// proven to mean the `open` of `till.py`; since that function was moved to `desk.py`, and `till.py`
// imports it from there, it means the one of `desk.py`, and the index says of the file that was not
// touched what it said before.
#ifndef ULSP_ENGINE_SRC_LSP_LED_FILES_HPP
#define ULSP_ENGINE_SRC_LSP_LED_FILES_HPP

#include "lsp/unsaved_documents.hpp"

#include <compare>
#include <cstdint>
#include <set>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// The files of `snap` of which it cannot say any more whether they mean `symbol`: a document has
/// the name of it, or of the type that it is a member of, from another place than it had, or no
/// longer. Never the file of the symbol. Costs next to nothing while no document says so.
std::set<std::uint32_t> led_files(Service& service, const Symbol& symbol,
                                  const indexer::SnapshotPtr& snap, const std::stop_token& stop);

/// A name that a file has from the module of an import: what that calls it, and what the file does.
struct Handed {
    std::string_view module;
    std::string_view name;
    std::string_view as;

    friend auto operator<=>(const Handed&, const Handed&) = default;
};

/// Where a file has a name from that it hands on to who imports it, or kItself, which is no module.
using From = std::set<Handed>;

inline constexpr Handed kItself{};

/// That of `name`, whatever the file calls it. `all`: whatever it imports it hands on.
From handed_on(const FileFacts& facts, std::string_view name, bool all);

/// Those `files`, each to be asked as a text that the index has never seen: by what its own text
/// and those that it imports say now.
std::vector<Unsaved> as_new(Service& service, const FolderPtr& folder,
                            const indexer::SnapshotPtr& snap, const std::set<std::uint32_t>& files);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_LED_FILES_HPP
