#include "index/shape_kin.hpp"

#include "index/file_text.hpp"
#include "index/named_files.hpp"
#include "index/shapes.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>

namespace ulsp::indexer {

using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

/// Whether `row` is what a type declares, in a language that goes by shapes.
bool has_a_shape(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    return row != kNoIndex && (is_script(t.language(row)) || t.language(row) == "python") &&
           (t.kind[row] == NodeKind::method || t.kind[row] == NodeKind::field) &&
           t.parent[row] != SymbolTable::kNoRow;
}

} // namespace

void ask_by_shape(const IndexSnapshot& snap, std::span<const std::uint32_t> family,
                  const NameScan& scan, NameUses& uses) {
    const auto& t = snap.symbols();
    const auto row_of = [&](std::uint32_t node) { return snap.graph().ref(node).row; };
    if (family.empty() || !has_a_shape(snap, row_of(family.front()))) {
        return;
    }
    ScanTime time(scan);
    Shapes shapes(snap, scan, time);
    const std::set<std::uint32_t> ours(family.begin(), family.end());
    std::set<std::uint32_t> found;
    bool cut = false;
    const auto fits = [&](std::uint32_t node) {
        const auto all = shapes.fits(node);
        cut = cut || !all;
        return all.value_or(std::vector<std::uint32_t>{});
    };
    for (const auto node : family) {
        const auto wanted = fits(node);
        found.insert(wanted.begin(), wanted.end());
    }
    const auto name = t.name(row_of(family.front()));
    for (const Row row : snap.exact(name)) {
        const auto node = snap.row_node(row);
        if (t.name(row) != name || ours.contains(node) || !has_a_shape(snap, row)) {
            continue;
        }
        const auto wanted = fits(node);
        if (std::ranges::any_of(wanted, [&](std::uint32_t each) { return ours.contains(each); })) {
            found.insert(node);
        }
    }
    std::map<std::uint32_t, std::set<std::uint32_t>> places; // by file
    for (const auto node : found) {
        if (!ours.contains(node)) {
            const auto row = row_of(node);
            const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
            places[snap.row_file(row)].insert(defs.name_range[snap.row_def(row)].bytes.begin);
        }
    }
    for (const auto& [file, at] : places) {
        const FileText text(scan, snap.files()[file]->path);
        Lines lines(text.view());
        for (const auto begin : at) {
            const auto end = begin + name.size();
            if (end <= text.view().size() && text.view().substr(begin, name.size()) == name) {
                uses.unexplained.push_back(lines.use(file, begin, name.size()));
            }
        }
    }
    if (cut) {
        uses.complete = false;
        uses.left = false;
        ++uses.unread;
    }
}

} // namespace ulsp::indexer
