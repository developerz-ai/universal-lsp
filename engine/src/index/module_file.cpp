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

/// The files that `mod title;`, definition `row`, may be; none where it is no such one.
std::vector<std::uint32_t> files_of(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    std::vector<std::uint32_t> out;
    if (t.language(row) != "rust" || t.kind[row] != analysis::graph::NodeKind::module) {
        return out;
    }
    const auto file = snap.row_file(row);
    const auto def = snap.row_def(row);
    const auto& defs = snap.files()[file]->extracted->surface().defs;
    if ((defs.modifiers[def] & analysis::extract::modifier::relocated) != 0) {
        return out;
    }
    const auto found =
        snap.rust().reached(snap, file, defs.parent[def], defs.name_range[def].bytes.begin,
                            "self::" + std::string(t.name(row)));
    for (const auto& space : found.spaces) {
        if (space.def == kNone) { // else the module has its items in braces
            out.push_back(space.file);
        }
    }
    return out;
}

} // namespace

std::optional<ModuleFile> module_file(const IndexSnapshot& snap, Row row) {
    const auto files = files_of(snap, row);
    if (files.empty()) {
        return std::nullopt;
    }
    const auto& t = snap.symbols();
    const std::string name(t.name(row));
    const std::string& path = snap.files()[files.front()]->path;
    const auto folder = path.substr(0, path.rfind('/') + 1); // npos + 1 is 0
    const auto below = folder + name + "/";
    const bool with_more =
        files.size() > 1 || path != folder + name + ".rs" ||
        std::ranges::any_of(snap.files(),
                            [&](const auto& each) { return each->path.starts_with(below); }) ||
        std::ranges::any_of(snap.exact(name), [&](Row other) {
            if (other == row || t.name(other) != name) {
                return false;
            }
            const auto its = files_of(snap, other);
            return std::ranges::find(its, files.front()) != its.end();
        });
    return ModuleFile{files.front(), !with_more};
}

std::string module_path(const std::string& file, std::string_view new_name) {
    new_name.remove_prefix(new_name.starts_with("r#") ? 2 : 0); // `mod r#type;` is type.rs
    return file.substr(0, file.rfind('/') + 1).append(new_name).append(".rs");
}

} // namespace ulsp::indexer
