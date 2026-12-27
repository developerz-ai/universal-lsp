#include "engine/index/architecture.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/index/beside_code.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/entrypoints.hpp"
#include "index/program_starts.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <filesystem>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
namespace flags = analysis::index::symbol_flags;

/// Definition kinds a reader would delete; what a type's own use reaches (a field, an
/// enum's member), modules and sections are not.
bool reportable(NodeKind kind) noexcept {
    switch (kind) {
    case NodeKind::class_:
    case NodeKind::struct_:
    case NodeKind::interface:
    case NodeKind::enum_:
    case NodeKind::type:
    case NodeKind::function:
    case NodeKind::method:
    case NodeKind::constant:
    case NodeKind::macro:
        return true;
    case NodeKind::file:
    case NodeKind::module:
    case NodeKind::enum_member:
    case NodeKind::variable:
    case NodeKind::field:
    case NodeKind::section:
    case NodeKind::route:
        return false;
    }
    return false;
}

bool special_name(std::string_view name) {
    return (name.size() > 4 && name.starts_with("__") && name.ends_with("__")) ||
           name == "constructor" || name == "initialize" || name == "init";
}

bool cpp_operator(const analysis::index::SymbolTable& t, Row r) {
    const auto kind = analysis::graph::def_kind(t.kind[r]);
    if (!kind || !analysis::extract::callable(*kind) || t.language(r) != "cpp") {
        return false;
    }
    constexpr std::string_view keyword = "operator";
    const auto name = t.name(r);
    return name.size() > keyword.size() && name.starts_with(keyword) &&
           !analysis::extract::name_byte(name[keyword.size()]);
}

std::tuple<std::string, std::uint32_t, std::string> order_key(const IndexSnapshot& snap,
                                                              std::uint32_t node) {
    const auto v = view(snap, node);
    return {v.path, v.line, v.name};
}

} // namespace

std::vector<LayerViolation> layer_violations(const IndexSnapshot& snap,
                                             const workspace::Config& config,
                                             std::optional<std::uint32_t> only_file) {
    std::vector<LayerViolation> out;
    if (config.layers().empty()) {
        return out;
    }
    std::vector<const workspace::Layer*> layer_of_file(snap.files().size());
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        layer_of_file[f] = config.layer_of(snap.files()[f]->path);
    }
    const auto& g = snap.graph();
    std::vector<std::uint32_t> sources;
    if (only_file) {
        sources.push_back(snap.file_node(*only_file));
        for (const auto r : snap.rows_of_file(*only_file)) {
            sources.push_back(snap.row_node(r));
        }
    } else {
        sources.resize(g.size());
        std::iota(sources.begin(), sources.end(), 0U);
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
    for (const std::uint32_t v : sources) {
        if (v == kNoIndex || !g.live(v) || g.ref(v).file == kNoIndex) {
            continue;
        }
        const auto* from = layer_of_file[g.ref(v).file];
        if (from == nullptr) {
            continue;
        }
        for (const auto& e : g.out(v)) {
            if (!is_dependency(e.kind) || !certain(e) || g.ref(e.node).file == kNoIndex) {
                continue;
            }
            const auto* to = layer_of_file[g.ref(e.node).file];
            if (to == nullptr || to == from ||
                std::find(from->may_use.begin(), from->may_use.end(), to->name) !=
                    from->may_use.end() ||
                !seen.emplace(v, e.node).second) {
                continue;
            }
            out.push_back({v, e.node, e, from->name, to->name});
        }
    }
    std::sort(out.begin(), out.end(), [&](const LayerViolation& a, const LayerViolation& b) {
        return std::tuple(order_key(snap, a.from), order_key(snap, a.to)) <
               std::tuple(order_key(snap, b.from), order_key(snap, b.to));
    });
    return out;
}

std::vector<Row> unreferenced(const IndexSnapshot& snap,
                              const analysis::parse::LanguageRegistry& languages,
                              const UnreferencedOptions& options) {
    const auto& t = snap.symbols();
    const auto& g = snap.graph();
    Entrypoints entrypoints(languages);
    ProgramStarts starts(snap);
    const TestFiles tests(snap);
    // Any incoming dependency counts, certain or not (unlike impact and
    // relations, which follow certain edges by default): a heuristic
    // reference means "maybe used", and a dead-code list must not guess.
    std::vector<bool> used(g.size(), false);
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        const auto in = g.in(v);
        if (std::any_of(in.begin(), in.end(),
                        [](const QueryEdge& e) { return is_dependency(e.kind); })) {
            used[g.canonical(v)] = true;
        }
    }
    const PathScope scope({}, options.paths);
    Constructors constructors(snap);
    std::vector<Row> out;
    // An operator can be invoked without spelling its name; no edge is not evidence of disuse.
    for (Row r = 0; r < t.size(); ++r) {
        if (!t.live(r) || !reportable(t.kind[r]) ||
            (t.flags[r] & (flags::test | flags::vendored)) != 0 ||
            tests.by_path(snap.row_file(r)) ||    // `tests.py`, as Python's plugin says
            analysis::index::in_document(t, r) || // an example is there to be read
            (!options.include_exported && (t.flags[r] & flags::exported) != 0) ||
            special_name(t.name(r)) || cpp_operator(t, r)) {
            continue;
        }
        const std::string_view path = t.path(r);
        if (!scope.covers(path)) {
            continue;
        }
        const std::uint32_t node = snap.row_node(r);
        if (node == kNoIndex) {
            continue;
        }
        if (used[g.canonical(node)]) {
            continue;
        }
        if (std::ranges::any_of(types_made_by(snap, node, constructors),
                                [&](std::uint32_t type) { return used[g.canonical(type)]; })) {
            continue; // what uses the class may run its constructor
        }
        const auto outgoing = g.out(node);
        if (std::any_of(outgoing.begin(), outgoing.end(), [](const QueryEdge& e) {
                return e.kind == EdgeKind::overrides || e.kind == EdgeKind::implements;
            })) {
            continue;
        }
        if (!overridden_beside(snap, node).empty()) {
            continue; // a mixin's, that runs where the other is called
        }
        if (entrypoints.covers(t.language(r), path, t.name(r))) {
            continue;
        }
        if (starts.decorated(r)) {
            continue;
        }
        out.push_back(r);
    }
    const auto place = [&](Row r) {
        return std::tuple(analysis::index::is_style_sheet(t.language(r)), t.path(r),
                          t.start_line[r], t.qualified_name(r));
    };
    std::ranges::sort(out, {}, place);
    return out;
}

} // namespace ulsp::indexer
