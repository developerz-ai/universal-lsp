// The places of a `rename`: what is known of each, how the answer lists those that are not proven,
// and the edit of one.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_SITES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_SITES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "mcp/tools/rename_symbol.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {

/// One place the name stands, and what is known of it.
struct RenameSite {
    std::uint32_t file = 0;
    std::uint32_t begin = 0;
    std::uint32_t line = 0; // 1-based
    /// `trusted`: indexer::trusted_sites().
    enum class Kind : std::uint8_t { proven, candidate, trusted, unexplained, definition };
    Kind kind = Kind::proven;
    std::string code;
    /// What stands there where that is not the name: `Audit` of C#'s `[Audit]`, `Till` below
    /// `alias Shop.Desk.Till`.
    std::string as = {};
    /// What is written there then, where that is not what is short for the new name.
    std::string now = {};
};

/// Those that are not proven, and not kept: by file, then offset.
using OpenSites = std::vector<const RenameSite*>;

/// By file and offset.
using SitesByPlace = std::map<std::pair<std::uint32_t, std::uint32_t>, RenameSite>;

/// How many sites `keep` leaves as they are. The proven ones are listed, by their `code`: they say
/// `name`, which nothing has then. "" for none.
std::string kept_lines(const indexer::IndexSnapshot& snap, std::string_view name,
                       const SitesByPlace& kept);

/// The lines of `open` and of the uses in `proven`, `path:line` as `keep` takes it, each once.
std::vector<std::string>
places_to_keep(const indexer::IndexSnapshot& snap, const OpenSites& open,
               std::initializer_list<const std::vector<indexer::NameUse>*> proven);

/// `3 uses are not proven to mean this symbol and 1 place is of another definition ...`, for a
/// summary; `more`: there may be more uses. "" for none.
std::string open_reason(const OpenSites& open, bool more);

/// The answer where the search for the uses of `name` took all the time there was, and left
/// `unread` files: `again` goes on with it.
render::Frame search_was_cut(const std::string& target, std::string_view name, std::size_t unread,
                             render::Call again);

/// How much there is to do, for a preview whose search left no time to do it: to make the edits of
/// a name in thousands of files, and to look for what stops them, takes longer than an answer has.
/// Once for a symbol and its new name, whatever it is asked with: `again` makes them. `sites`: by
/// file; `open`: the lines of what is not proven. nullopt: there is time, or they are few.
std::optional<render::Frame> before_the_edits(const ToolEnv& env, const RenameParams& params,
                                              const render::Call& again, const std::string& target,
                                              const std::vector<RenameSite>& sites,
                                              const std::function<std::string()>& open);

/// Each kind of them under its title, a line of the code once, the first sixty, and what to do
/// with them; "" for none.
std::string open_site_lines(const indexer::IndexSnapshot& snap, const OpenSites& open);

/// Takes out of `sites` those that the index proves to mean a definition which is not renamed,
/// whatever they were found by (index/proven_elsewhere.hpp).
std::vector<RenameSite> leave_proven_elsewhere(const indexer::IndexSnapshot& snap,
                                               std::string_view name,
                                               std::vector<RenameSite>& sites);

/// What the answer says of them, by `path:line`; "" for none.
std::string elsewhere_lines(const indexer::IndexSnapshot& snap,
                            const std::vector<RenameSite>& sites);

/// The lines of `uses` (NameUses::presumed), a file each, that are none of `sites` nor `elsewhere`:
/// nobody else tells of those. "" for none.
std::string presumed_lines(const indexer::IndexSnapshot& snap,
                           const std::vector<indexer::NameUse>& uses,
                           const std::vector<RenameSite>& sites,
                           const std::vector<RenameSite>& elsewhere);

/// The edit that puts `text` in the place of `name` at `begin` of the file `path`, which holds
/// `before`. Throws InvariantError where something else stands: whatever a site was proven by, no
/// other word is ever written over.
edit::TextEdit name_edit(std::string_view path, std::string_view before, std::uint32_t begin,
                         std::string_view name, std::string text);

/// What symbol `row` is called at byte `begin` of `text`: `class` where the escape of `@class`
/// stands before that.
std::string_view name_at(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                         std::string_view text, std::uint32_t begin);

/// Adds to `edits` what keeps the old `name` beside one that is `spelled` so
/// (indexer::RenamedSpelling::kept): before all others, for one may begin there.
void keep_projected(std::vector<edit::TextEdit>& edits, const indexer::RenamedSpelling& spelled,
                    std::string_view name);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_SITES_HPP
