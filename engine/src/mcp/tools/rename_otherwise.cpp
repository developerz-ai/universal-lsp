#include "mcp/tools/rename_otherwise.hpp"

#include "engine/core/count.hpp"
#include "engine/index/fixed_names.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/render/uses.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/unreadable.hpp"

#include <cstddef>
#include <string_view>

namespace ulsp::mcp::detail {
namespace {

constexpr std::string_view may_use_it = "use the name";

} // namespace

bool spells_another(const indexer::IndexSnapshot& snap, indexer::SharedWords& shared,
                    std::uint32_t file, std::uint32_t begin, std::string_view name) {
    return !snap.files()[file]->is_config() &&
           (shared.runs(file, begin, name) || shared.has(file, begin));
}

bool refuse_unnamed(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                    render::Frame& f) {
    const auto fixed = indexer::fixed_name(snap, row);
    if (!fixed) {
        return false;
    }
    f.status = "refused";
    f.summary = std::string(snap.symbols().name(row)) + " " + fixed->why + "; nothing was written";
    f.body = fixed->type == analysis::index::SymbolTable::kNoRow
                 ? "fix: write a function of the new name beside it, and edit the uses you know\n"
                 : "fix: to rename the type: " + node_line(snap, snap.row_node(fixed->type)) + "\n";
    return true;
}

std::string otherwise_lines(const indexer::IndexSnapshot& snap,
                            const std::vector<indexer::NameUse>& otherwise,
                            std::string_view new_name) {
    constexpr std::size_t listed = 60;
    return otherwise.empty()
               ? std::string()
               : "named there in another spelling, which no rename writes (" +
                     std::to_string(otherwise.size()) + "):\n" +
                     render::use_lines(snap, otherwise, listed) + "fix: edit those lines to mean " +
                     std::string(new_name) + " in the same change, and list them in keep\n";
}

std::string otherwise_reason(std::size_t count) {
    return std::to_string(count) + (count == 1 ? " use names" : " uses name") +
           " it in another spelling";
}

std::string not_read_reason(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses,
                            const Keep& keep) {
    const auto shut = not_kept(uses.unreadable, keep); // asks `keep` of each, whatever else
    if (const std::size_t pending = snap.status().pending; pending != 0) {
        return std::to_string(pending) + " files are not indexed yet";
    }
    if (uses.only_beside_unknown()) {
        return "what else it runs instead of was not worked out";
    }
    if (!uses.complete || uses.more) {
        return "the search for other uses of the name did not finish";
    }
    return unreadable_reason(shut, may_use_it);
}

std::string not_read_lines(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses,
                           const Keep& keep) {
    std::string out;
    if (const std::size_t pending = snap.status().pending; pending != 0) {
        out += std::to_string(pending) + " files are not indexed yet and may use the name\n" +
               "fix: settle, then ask again\n";
    }
    if (uses.more) {
        out += "the search for other uses stopped early: there may be more\n"
               "fix: with keep or allow_heuristic it goes to the end\n";
    }
    if (uses.only_beside_unknown()) {
        out += "a class beside its own, which a subclass joins to it, has the name more than once: "
               "which "
               "of these it runs instead of was not worked out\n"
               "fix: to ask again changes nothing: rename it by hand, with those\n";
    } else if (!uses.complete) {
        out += "the search for other uses stopped early: " + core::counted(uses.unread, "file") +
               " not read to the end\nfix: ask again: the search goes on where it stopped\n";
    }
    return out + unreadable_lines(not_kept(uses.unreadable, keep), may_use_it);
}

std::string left_lines(const indexer::IndexSnapshot& snap, const indexer::NameUses& uses) {
    constexpr std::size_t listed = 5;
    std::string out;
    if (!uses.quoted.empty()) {
        out += "strings that spell the name, not renamed (" + std::to_string(uses.quoted.size()) +
               "):\n" + render::use_lines(snap, uses.quoted, listed);
    }
    if (!uses.aliases.empty()) {
        out += "imported under another name, which stays (" + std::to_string(uses.aliases.size()) +
               "):\n" + render::use_lines(snap, uses.aliases, listed);
    }
    return out + path_lines(uses.passed_over, "not read, and may use the name, not renamed");
}

} // namespace ulsp::mcp::detail
