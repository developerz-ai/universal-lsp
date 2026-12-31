#include "index/type_scopes.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "index/base_names.hpp"
#include "index/name_subject.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <set>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::Span;
using analysis::graph::EdgeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

/// How many bases of a type are looked for.
constexpr std::size_t kMostBases = 64;

bool is_base(EdgeKind kind) {
    return kind == EdgeKind::extends || kind == EdgeKind::implements;
}

analysis::extract::DefKind kind_of(const IndexSnapshot& snap, Row row) {
    return snap.files()[snap.row_file(row)]->extracted->surface().defs.kind[snap.row_def(row)];
}

bool is_space(analysis::extract::DefKind kind) {
    return analysis::extract::owns_members(kind) && !analysis::extract::names_type(kind);
}

} // namespace

bool shares_packages(std::string_view language) {
    constexpr std::array<std::string_view, 5> those{"go", "java", "kotlin", "scala", "csharp"};
    return std::ranges::find(those, language) != those.end();
}

std::string_view directory_of(std::string_view path) {
    return path.substr(0, path.rfind('/') + 1); // npos + 1 is 0
}

Row container_of(const IndexSnapshot& snap, Row row) {
    const Row type = type_of_member(snap, row);
    const Row up = snap.symbols().parent[row];
    return type == SymbolTable::kNoRow && up != SymbolTable::kNoRow && is_space(kind_of(snap, up))
               ? up
               : type;
}

const TypeScopes::Types& TypeScopes::above(std::uint32_t node) {
    const auto [known, fresh] = above_.try_emplace(node);
    Types& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& g = snap_.graph();
    std::vector<std::uint32_t> open{node};
    const auto walk = [&](bool proven, const auto& bases_of) {
        while (!open.empty() && out.size() < kMostBases) {
            const auto at = open.back();
            open.pop_back();
            for (const auto base : bases_of(at)) {
                const auto its = g.canonical(base);
                if (its != node && g.ref(its).row != kNoIndex &&
                    out.try_emplace(its, proven).second) {
                    open.push_back(its);
                }
            }
        }
    };
    walk(true, [&](std::uint32_t at) {
        std::vector<std::uint32_t> bases;
        for (const QueryEdge& e : g.entity_out(at)) {
            if (is_base(e.kind)) {
                bases.push_back(e.node);
            }
        }
        return bases;
    });
    open.assign(1, node);
    std::ranges::transform(out, std::back_inserter(open), [](const auto& b) { return b.first; });
    walk(false, [&](std::uint32_t at) { return snap_.base_names().of(snap_, at); });
    return out;
}

std::vector<std::uint32_t> TypeScopes::below(std::uint32_t node) const {
    constexpr std::size_t most = 4096;
    const auto& g = snap_.graph();
    std::set<std::uint32_t> known{node};
    std::vector<std::uint32_t> out;
    for (std::size_t next = 0; next <= out.size() && out.size() < most; ++next) {
        for (const QueryEdge& e : g.entity_in(next == 0 ? node : out[next - 1])) {
            const auto its = is_base(e.kind) ? g.canonical(e.node) : node;
            if (known.insert(its).second) {
                out.push_back(its);
            }
        }
    }
    return out;
}

bool TypeScopes::open_ended(std::uint32_t node) {
    auto& names = snap_.base_names();
    const Types& bases = above(node);
    return bases.size() >= kMostBases || names.open_ended(snap_, node) ||
           std::ranges::any_of(
               bases, [&](const auto& base) { return names.open_ended(snap_, base.first); });
}

std::string TypeScopes::key(Row row) const {
    const auto& t = snap_.symbols();
    const auto& defs = snap_.files()[snap_.row_file(row)]->extracted->surface().defs;
    const auto def = snap_.row_def(row);
    const auto node = snap_.row_node(row);
    const bool opened_again = is_space(defs.kind[def]) || t.language(row) == "ruby" ||
                              (defs.modifiers[def] & analysis::extract::modifier::partial) != 0;
    return opened_again
               ? std::string(speech(t.language(row))) + ' ' + std::string(t.qualified_name(row))
               : '#' + std::to_string(node == kNoIndex ? node : snap_.graph().canonical(node));
}

void TypeScopes::add(Row row, const Span& within, std::vector<Around>& out) const {
    if (snap_.row_node(row) == kNoIndex) {
        return;
    }
    const auto kind = kind_of(snap_, row);
    out.push_back({key(row), row, within, analysis::extract::names_type(kind)});
    if (snap_.symbols().language(row) != "csharp" || !is_space(kind)) {
        return;
    }
    // The code of `namespace Shop.Desk` is in `Shop` too.
    std::string rest = out.back().key;
    for (auto dot = rest.rfind('.'); dot != std::string::npos; dot = rest.rfind('.')) {
        rest.resize(dot);
        out.push_back({rest, SymbolTable::kNoRow, within, false});
    }
}

std::vector<TypeScopes::Around> TypeScopes::around(std::uint32_t file, const FileFacts& facts,
                                                   std::uint32_t at) const {
    using analysis::extract::names_type;
    const auto& t = snap_.symbols();
    const auto& defs = facts.defs;
    const auto rows = snap_.rows_of_file(file);
    auto inner = kNone;
    for (std::uint32_t d = 0; d < defs.size() && defs.range[d].bytes.begin <= at; ++d) {
        inner = at < defs.range[d].bytes.end ? d : inner; // in document order
    }
    std::vector<Around> out;
    for (auto d = inner; d != kNone && d < rows.size(); d = defs.parent[d]) {
        const auto& whole = defs.range[d].bytes;
        const auto& name = defs.name_range[d].bytes;
        const auto up = defs.parent[d];
        if (name.begin <= at && at < name.end) {
            continue; // what it is called says the scope around it
        }
        if (analysis::extract::owns_members(defs.kind[d])) {
            add(rows[d], whole, out);
        } else if (analysis::extract::callable(defs.kind[d]) &&
                   (up == kNone || !names_type(defs.kind[up])) &&
                   snap_.row_node(rows[d]) != kNoIndex) {
            for (Row type = type_of_member(snap_, rows[d]); type != SymbolTable::kNoRow;
                 type = t.parent[type]) {
                if (analysis::extract::owns_members(kind_of(snap_, type))) {
                    add(type, whole, out);
                }
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
