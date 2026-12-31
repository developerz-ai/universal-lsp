#include "index/base_names.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

bool is_base(EdgeKind kind) {
    return kind == EdgeKind::extends || kind == EdgeKind::extends_candidate ||
           kind == EdgeKind::implements;
}

/// `type Base = ..`, `const Kind = ..`: what may be another name of a type. Go's `type ID int` is a
/// type of its own.
bool may_stand_for(const SymbolTable& t, Row row) {
    const auto kind = t.kind[row];
    return kind == NodeKind::constant || kind == NodeKind::variable ||
           (kind == NodeKind::type && t.language(row) != "go");
}

const FileFacts& surface(const IndexSnapshot& snap, std::uint32_t file) {
    return snap.files()[file]->extracted->surface();
}

bool binds(const FileFacts& facts, std::string_view name) {
    return std::ranges::any_of(facts.imports.bound_names,
                               [&](const auto& bound) { return facts.str(bound) == name; });
}

/// The types that code of the file outside every definition uses.
std::vector<std::uint32_t> types_at_top(const IndexSnapshot& snap, std::uint32_t file) {
    const auto& g = snap.graph();
    std::vector<std::uint32_t> out;
    for (const QueryEdge& e : g.out(snap.file_node(file))) {
        const Row to = g.ref(e.node).row;
        if (to != kNoIndex && is_dependency(e.kind) &&
            analysis::graph::names_type(snap.symbols().kind[to])) {
            out.push_back(e.node);
        }
    }
    return out;
}

/// Those of `types` that stand on a line of the file that assigns `name`.
std::vector<std::uint32_t> assigned_to(const IndexSnapshot& snap, std::uint32_t file,
                                       std::string_view name,
                                       const std::vector<std::uint32_t>& types) {
    const auto& facts = snap.files()[file]->extracted->facts();
    const auto& refs = facts.refs;
    std::set<std::uint32_t> lines;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] == RefContext::write && facts.str(refs.name[r]) == name) {
            lines.insert(refs.range[r].start_line);
        }
    }
    std::set<std::string_view> beside;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (lines.contains(refs.range[r].start_line)) {
            beside.insert(facts.str(refs.name[r]));
        }
    }
    std::vector<std::uint32_t> out;
    std::ranges::copy_if(types, std::back_inserter(out), [&](std::uint32_t type) {
        return beside.contains(snap.symbols().name(snap.graph().ref(type).row));
    });
    return out;
}

} // namespace

WrittenBases written_bases(const FileFacts& facts) {
    const auto& refs = facts.refs;
    WrittenBases out;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != RefContext::inherit) {
            continue;
        }
        const auto name = facts.str(refs.name[r]);
        const auto last = name.find_last_of(".:\\");
        const auto word = last == std::string_view::npos ? name : name.substr(last + 1);
        auto& its = out[refs.enclosing[r]];
        const auto same = [&](std::uint32_t other) {
            return refs.context[other] == RefContext::inherit &&
                   refs.enclosing[other] == refs.enclosing[r] &&
                   facts.str(refs.name[other]) == name &&
                   facts.str(refs.receiver[other]) == facts.str(refs.receiver[r]);
        };
        if (std::ranges::find(its, word) == its.end() ||
            std::ranges::none_of(std::views::iota(0U, r), same)) {
            its.push_back(word);
        }
    }
    return out;
}

std::vector<std::string_view> not_linked(std::span<const std::string_view> written,
                                         std::multiset<std::string_view> linked) {
    std::vector<std::string_view> out;
    for (const auto name : written) {
        if (const auto its = linked.find(name); its != linked.end()) {
            linked.erase(its);
        } else {
            out.push_back(name);
        }
    }
    return out;
}

BaseNames::File& BaseNames::file(const IndexSnapshot& snap, std::uint32_t index) {
    const auto [known, fresh] = files_.try_emplace(index);
    if (fresh) {
        known->second.bases = written_bases(surface(snap, index));
    }
    return known->second;
}

std::vector<std::string_view> BaseNames::unlinked(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    const Row row = g.ref(node).row;
    const auto& bases = file(snap, snap.row_file(row)).bases;
    const auto written = bases.find(snap.row_def(row));
    if (written == bases.end()) {
        return {};
    }
    std::set<Row> bases_here;
    std::multiset<std::string_view> linked;
    for (const QueryEdge& e : g.out(node)) {
        if (const Row to = g.ref(e.node).row;
            is_base(e.kind) && to != kNoIndex && bases_here.insert(to).second) {
            linked.insert(snap.symbols().name(to));
        }
    }
    return not_linked(written->second, std::move(linked));
}

void BaseNames::add_named(const IndexSnapshot& snap, std::uint32_t index, std::string_view name,
                          Nodes& out) {
    const auto& t = snap.symbols();
    const auto& facts = surface(snap, index);
    std::optional<bool> bound;
    bool defined = false;
    for (const Row row : snap.exact(name)) {
        if (t.name(row) != name || !may_stand_for(t, row) ||
            speech(t.language(row)) != speech(snap.files()[index]->language())) {
            continue;
        }
        const bool here = snap.row_file(row) == index;
        if (!here && !bound) {
            bound = binds(facts, name);
        }
        if (here || *bound) {
            out.push_back(snap.row_node(row));
            defined = true;
        }
    }
    if (defined || snap.files()[index]->language() != "python" || binds(facts, name)) {
        return;
    }
    const auto [known, fresh] = file(snap, index).assigned.try_emplace(name);
    if (fresh) {
        if (const auto types = types_at_top(snap, index); !types.empty()) {
            known->second = assigned_to(snap, index, name, types);
        }
    }
    out.insert(out.end(), known->second.begin(), known->second.end());
}

std::vector<std::uint32_t> BaseNames::of(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    const auto& t = snap.symbols();
    const Row row = g.ref(node).row;
    std::vector<std::uint32_t> out;
    if (row == kNoIndex) {
        return out;
    }
    const auto& edges = g.out(node);
    // `type Row = { till: Till }` has members, and is no other name of what they are of.
    const bool stands = may_stand_for(t, row) && std::ranges::none_of(edges, [](const auto& e) {
                            return e.kind == EdgeKind::contains;
                        });
    for (const QueryEdge& e : edges) {
        const Row to = g.ref(e.node).row;
        const bool named = stands && to != kNoIndex && is_dependency(e.kind) &&
                           (analysis::graph::names_type(t.kind[to]) || may_stand_for(t, to));
        if (is_base(e.kind) || named) {
            out.push_back(e.node);
        }
    }
    if (analysis::graph::names_type(t.kind[row])) {
        const std::scoped_lock lock(mutex_);
        for (const auto name : unlinked(snap, node)) {
            add_named(snap, snap.row_file(row), name, out);
        }
    }
    return out;
}

bool BaseNames::names(const IndexSnapshot& snap, std::uint32_t node, std::string_view base) {
    const Row row = snap.graph().ref(node).row;
    const auto index = snap.row_file(row);
    if (!analysis::extract::may_have(snap.files()[index]->extracted->beside().words, base)) {
        return false; // and its facts stay closed
    }
    const std::scoped_lock lock(mutex_);
    const auto& bases = file(snap, index).bases;
    const auto written = bases.find(snap.row_def(row));
    return written != bases.end() &&
           std::ranges::find(written->second, base) != written->second.end();
}

bool BaseNames::open_ended(const IndexSnapshot& snap, std::uint32_t node) {
    const Row row = snap.graph().ref(node).row;
    if (row == kNoIndex || !analysis::graph::names_type(snap.symbols().kind[row])) {
        return false;
    }
    const std::scoped_lock lock(mutex_);
    return !unlinked(snap, node).empty();
}

} // namespace ulsp::indexer
