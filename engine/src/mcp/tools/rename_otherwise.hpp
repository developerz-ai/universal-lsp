// The uses that name a renamed symbol by a rule of its framework and not by its name: Rails'
// `belongs_to :customer` of `Customer`, whose file an autoloader finds by the name as well, and
// `SyncJob.perform_later(1)` of its `perform`; or that name something else by the same word. An
// edge proves them, and a rename cannot write them: it stops until `keep` says that they are edited
// in the same change.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OTHERWISE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OTHERWISE_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/render/text_frame.hpp"
#include "mcp/tools/write_plan.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

/// Whether the word at `begin` of `file` is another one that runs `name`, or the name of two things
/// (`shared`): no edit of it does what the rename means.
bool spells_another(const indexer::IndexSnapshot& snap, indexer::SharedWords& shared,
                    std::uint32_t file, std::uint32_t begin, std::string_view name);

/// Refuses in `f` where the name of `row` is the language's (indexer::fixed_name), and says what
/// can be renamed; false for an ordinary one.
bool refuse_unnamed(const indexer::IndexSnapshot& snap, analysis::index::Row row, render::Frame& f);

/// Where they are, and what to do with them; "" for none.
std::string otherwise_lines(const indexer::IndexSnapshot& snap,
                            const std::vector<indexer::NameUse>& otherwise,
                            std::string_view new_name);

/// Why `count` of them stop a rename, for its summary.
std::string otherwise_reason(std::size_t count);

/// That the file of `row` has to be renamed too (indexer::loaded_by_its_file); "" where it need
/// not.
std::string own_file_line(const indexer::IndexSnapshot& snap, analysis::index::Row row);

/// What nobody looked at for uses of the name, and that `keep` does not list, for a summary. ""
/// for nothing. allow_heuristic does not pass it.
std::string not_read_reason(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses,
                            const Keep& keep);

/// All of that, and how to go on.
std::string not_read_lines(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses,
                           const Keep& keep);

/// What a rename leaves as it is by its rules: the strings that spell the name, the names that
/// imports give it, and what was not read and does not stop it. "" for none.
std::string left_lines(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_RENAME_OTHERWISE_HPP
