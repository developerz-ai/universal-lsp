#include "engine/index/architecture.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
namespace flags = analysis::index::symbol_flags;

/// Edges a change propagates along (not structure, not history).
bool dependency(EdgeKind kind) noexcept {
    return kind != EdgeKind::contains && kind != EdgeKind::co_changes && kind != EdgeKind::defines;
}

/// Definition kinds a reader would delete; members of a type, modules and
/// sections are reached through their container.
bool reportable(NodeKind kind) noexcept {
    switch (kind) {
    case NodeKind::class_:
    case NodeKind::struct_:
    case NodeKind::interface:
    case NodeKind::trait:
    case NodeKind::enum_:
    case NodeKind::function:
    case NodeKind::method:
    case NodeKind::constant:
    case NodeKind::type_alias:
    case NodeKind::type:
    case NodeKind::macro:
        return true;
    default:
        return false;
    }
}

bool special_name(std::string_view name) {
    return (name.size() > 4 && name.starts_with("__") && name.ends_with("__")) ||
           name == "constructor" || name == "initialize" || name == "init";
}

std::tuple<std::string, std::uint32_t, std::string> order_key(const IndexSnapshot& snap,
                                                              std::uint32_t node) {
    const auto v = view(snap, node);
    return {v.path, v.line, v.name};
}

/// Per language id: its plugin's entrypoint file globs, compiled once.
class Entrypoints {
public:
    explicit Entrypoints(const analysis::parse::LanguageRegistry& languages)
        : languages_(languages) {}

    bool covers(std::string_view language, std::string_view path, std::string_view name) {
        const auto& rules = of(language);
        return std::any_of(
                   rules.files.begin(), rules.files.end(),
                   [&](const workspace::PathPattern& p) { return p.matches(path, false); }) ||
               std::find(rules.functions.begin(), rules.functions.end(), name) !=
                   rules.functions.end();
    }

private:
    struct Rules {
        std::vector<workspace::PathPattern> files;
        std::vector<std::string> functions;
    };

    const Rules& of(std::string_view language) {
        if (const auto it = cache_.find(language); it != cache_.end()) {
            return it->second;
        }
        Rules rules;
        if (const auto* lang = languages_.find_by_name(language)) {
            for (const auto& glob : lang->spec().entrypoints.files) {
                if (auto p = workspace::PathPattern::parse(glob, "")) {
                    rules.files.push_back(std::move(*p));
                }
            }
            rules.functions = lang->spec().entrypoints.functions;
        }
        return cache_.emplace(std::string(language), std::move(rules)).first->second;
    }

    const analysis::parse::LanguageRegistry& languages_;
    std::map<std::string, Rules, std::less<>> cache_;
};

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
            if (!dependency(e.kind) || !certain(e) || g.ref(e.node).file == kNoIndex) {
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
    // Any incoming dependency counts, certain or not (unlike impact and
    // relations, which follow certain edges by default): a heuristic
    // reference means "maybe used", and a dead-code list must not guess.
    std::vector<bool> used(g.size(), false);
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        const auto in = g.in(v);
        if (std::any_of(in.begin(), in.end(),
                        [](const QueryEdge& e) { return dependency(e.kind); })) {
            used[g.canonical(v)] = true;
        }
    }
    std::vector<Row> out;
    for (Row r = 0; r < t.size(); ++r) {
        if (!t.live(r) || !reportable(t.kind[r]) ||
            (t.flags[r] & (flags::test | flags::vendored)) != 0 ||
            (!options.include_exported && (t.flags[r] & flags::exported) != 0) ||
            special_name(t.name(r))) {
            continue;
        }
        const std::string_view path = t.path(r);
        if (!options.paths.empty() &&
            std::none_of(options.paths.begin(), options.paths.end(), [&](std::string_view given) {
                // `./pkg/` and `pkg` are the same scope.
                std::string p = std::filesystem::path(given).lexically_normal().generic_string();
                while (p.ends_with('/')) {
                    p.pop_back();
                }
                return p.empty() || p == "." || path == p ||
                       (path.starts_with(p) && path[p.size()] == '/');
            })) {
            continue;
        }
        const std::uint32_t node = snap.row_node(r);
        if (node == kNoIndex) {
            continue;
        }
        if (used[g.canonical(node)]) {
            continue;
        }
        const auto outgoing = g.out(node);
        if (std::any_of(outgoing.begin(), outgoing.end(), [](const QueryEdge& e) {
                return e.kind == EdgeKind::overrides || e.kind == EdgeKind::implements;
            })) {
            continue;
        }
        if (entrypoints.covers(t.language(r), path, t.name(r))) {
            continue;
        }
        out.push_back(r);
    }
    std::sort(out.begin(), out.end(), [&](Row a, Row b) {
        return std::tuple(t.path(a), t.start_line[a], t.qualified_name(a)) <
               std::tuple(t.path(b), t.start_line[b], t.qualified_name(b));
    });
    return out;
}

} // namespace ulsp::indexer
