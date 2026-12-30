#include "mcp/tools/rename_otherwise.hpp"

#include "engine/index/reference_sites.hpp"
#include "engine/render/uses.hpp"

#include <ranges>

namespace ulsp::mcp::detail {

bool spells_another(const indexer::IndexSnapshot& snap, indexer::SharedWords& shared,
                    std::uint32_t file, std::uint32_t begin, std::string_view name,
                    std::string_view text) {
    if (name.find('.') != std::string_view::npos && !text.substr(begin).starts_with(name)) {
        return true;
    }
    return !snap.files()[file]->is_config() &&
           (shared.runs(file, begin, name) || shared.has(file, begin));
}

bool refuse_unnamed(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                    render::Frame& f) {
    if (!indexer::runs_unnamed(snap, row)) {
        return false;
    }
    f.status = "refused";
    f.summary = std::string(snap.symbols().name(row)) +
                " is run by code that does not write its name (as `a == b` does), "
                "and that is not looked for; nothing was written";
    f.body = "fix: write a function of the new name beside it, and edit the uses you know\n";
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

std::string own_file_line(const indexer::IndexSnapshot& snap, analysis::index::Row row) {
    return indexer::loaded_by_its_file(snap, row)
               ? "its file is found by its name: rename " + snap.files()[snap.row_file(row)]->path +
                     " in the same change\n"
               : std::string();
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
    if (!uses.passed_over.empty()) {
        out += "not read, and may use the name, not renamed (" +
               std::to_string(uses.passed_over.size()) + "):\n";
        for (const auto& file : uses.passed_over | std::views::take(listed)) {
            out += "- " + file.path + ": " + file.reason + "\n";
        }
    }
    return out;
}

} // namespace ulsp::mcp::detail
