#include "index/module_file.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "index/indexed_rust.hpp"

#include <algorithm>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::index::Row;

namespace {

/// `type` of `mod r#type;`, whose file is type.rs.
std::string_view without_escape(std::string_view name) {
    name.remove_prefix(name.starts_with("r#") ? 2 : 0);
    return name;
}

bool is_module(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    return t.kind[row] == analysis::graph::NodeKind::module && t.language(row) == "rust";
}

const analysis::extract::Defs& defs_of(const IndexSnapshot& snap, Row row) {
    return snap.files()[snap.row_file(row)]->extracted->surface().defs;
}

/// Whether module `row` says by a `#[path]` which file it is.
bool relocated(const IndexSnapshot& snap, Row row) {
    return (defs_of(snap, row).modifiers[snap.row_def(row)] &
            analysis::extract::modifier::relocated) != 0;
}

/// The files that module `row` may be; none where it has its items in braces.
std::vector<std::uint32_t> files_of(const IndexSnapshot& snap, Row row) {
    std::vector<std::uint32_t> out;
    const auto& defs = defs_of(snap, row);
    const auto def = snap.row_def(row);
    const auto found = snap.rust().reached(snap, snap.row_file(row), defs.parent[def],
                                           defs.name_range[def].bytes.begin,
                                           "self::" + std::string(snap.symbols().name(row)));
    for (const auto& space : found.spaces) {
        if (space.def == kNone) {
            out.push_back(space.file);
        }
    }
    return out;
}

/// Whether `file` has a `mod row;`, whose file the compiler looks for in the folder that is called
/// after this one, indexed or not. A `#[path]` that stands in no other module is of a file beside.
bool has_modules_below(const IndexSnapshot& snap, std::uint32_t file) {
    const auto& defs = snap.files()[file]->extracted->surface().defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.kind[d] == analysis::extract::DefKind::module &&
            defs.signature[d].end == defs.range[d].bytes.end &&
            ((defs.modifiers[d] & analysis::extract::modifier::relocated) == 0 ||
             defs.parent[d] != kNone)) {
            return true;
        }
    }
    return false;
}

/// Whether a module other than `row` is `file` too: one of its name, or one that a `#[path]` ties
/// to it, `#[path = "title.rs"] mod other;`.
bool declared_again(const IndexSnapshot& snap, Row row, std::uint32_t file) {
    const auto& t = snap.symbols();
    for (Row other = 0; other < t.size(); ++other) {
        if (other == row || !is_module(snap, other) ||
            (without_escape(t.name(other)) != without_escape(t.name(row)) &&
             !relocated(snap, other))) {
            continue;
        }
        const auto its = files_of(snap, other);
        if (std::ranges::find(its, file) != its.end()) {
            return true;
        }
    }
    return false;
}

} // namespace

std::optional<ModuleFile> module_file(const IndexSnapshot& snap, Row row) {
    if (!is_module(snap, row) || relocated(snap, row)) {
        return std::nullopt;
    }
    const auto files = files_of(snap, row);
    if (files.empty()) {
        const auto& defs = defs_of(snap, row);
        const auto def = snap.row_def(row);
        // Up to its `;`, the statement is all that the module has here.
        return defs.signature[def].end == defs.range[def].bytes.end ? std::optional(ModuleFile{})
                                                                    : std::nullopt;
    }
    const std::string name(without_escape(snap.symbols().name(row)));
    const std::string& path = snap.files()[files.front()]->path;
    const auto folder = path.substr(0, path.rfind('/') + 1); // npos + 1 is 0
    const auto below = folder + name + "/";
    const bool with_more =
        files.size() > 1 || path != folder + name + ".rs" ||
        std::ranges::any_of(snap.files(),
                            [&](const auto& each) { return each->path.starts_with(below); }) ||
        has_modules_below(snap, files.front()) || declared_again(snap, row, files.front());
    return ModuleFile{files.front(), !with_more};
}

std::string module_path(const std::string& file, std::string_view new_name) {
    return file.substr(0, file.rfind('/') + 1).append(without_escape(new_name)).append(".rs");
}

} // namespace ulsp::indexer
