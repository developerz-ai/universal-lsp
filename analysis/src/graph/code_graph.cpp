#include "analysis/graph/code_graph.hpp"

#include <algorithm>

namespace ulsp::analysis::graph {

void CodeGraph::upsert(std::string_view path, std::shared_ptr<const resolve::FactsSource> facts) {
    const auto id = resolver_.upsert(path, std::move(facts));
    const auto& surface = resolver_.surface(id);

    // tags.scm treats every qualified C++ definition as a method: tree-sitter
    // uses `namespace_identifier` for both class and namespace qualifiers.
    // `void client::notify() {}` is a free function when `client` is a namespace
    // declared in another file. Only the graph's node kind changes: the def
    // kind stays, so the symbol key the node is found by stays stable.
    std::vector<std::uint32_t> function_defs;
    if (surface.language == "cpp") {
        for (std::uint32_t d = 0; d < surface.defs.size(); ++d) {
            if (surface.defs.kind[d] != extract::DefKind::method) {
                continue;
            }
            const auto qualified = surface.str(surface.defs.qualified_name[d]);
            const auto sep = qualified.rfind("::");
            if (sep == std::string_view::npos) {
                continue;
            }
            for (resolve::FileId f = 0; f < resolver_.file_end(); ++f) {
                if (!resolver_.live(f)) {
                    continue;
                }
                const auto& other = resolver_.surface(f);
                bool namespace_owner = false;
                for (std::uint32_t o = 0; o < other.defs.size(); ++o) {
                    if (other.defs.kind[o] == extract::DefKind::module &&
                        other.defs.parent[o] == extract::kNone &&
                        other.str(other.defs.qualified_name[o]) == qualified.substr(0, sep)) {
                        namespace_owner = true;
                        break;
                    }
                }
                if (namespace_owner) {
                    function_defs.push_back(d);
                    break;
                }
            }
        }
    }
    materializer_.sync_nodes(id, path, surface, function_defs);
}

resolve::FileId CodeGraph::restore(std::string_view path,
                                   std::shared_ptr<const resolve::FactsSource> facts,
                                   resolve::FileResolution resolution, GraphId file_node,
                                   std::span<const GraphId> def_nodes) {
    const auto id = resolver_.restore(path, std::move(facts), std::move(resolution));
    materializer_.restore_nodes(id, path, resolver_.surface(id), file_node, def_nodes);
    return id;
}

void CodeGraph::remove(std::string_view path) {
    const auto id = resolver_.find(path);
    if (!id) {
        throw core::InvariantError("graph::CodeGraph::remove",
                                   "'" + std::string(path) + "' was never upserted",
                                   "remove only paths the graph holds");
    }
    materializer_.remove_file(*id);
    resolver_.remove(path);
}

std::vector<resolve::FileId> CodeGraph::settle() {
    for (const auto f : materializer_.take_cut_owners()) {
        resolver_.mark_dirty(f);
    }
    std::vector<resolve::FileId> resolved;
    resolver_.resolve(
        [this, &resolved](resolve::FileId file, std::span<const resolve::ResolvedEdge> edges) {
            materializer_.sync_edges(file, edges);
            resolved.push_back(file);
        });
    return resolved;
}

std::optional<GraphId> CodeGraph::node(std::string_view path,
                                       std::string_view qualified_name) const {
    const auto id = resolver_.find(path);
    if (!id) {
        return std::nullopt;
    }
    const auto& facts = resolver_.surface(*id);
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.qualified_name[d]) == qualified_name) {
            return materializer_.node({*id, d});
        }
    }
    return std::nullopt;
}

std::string CodeGraph::describe(GraphId node) const {
    const auto ref = materializer_.symbol_of(node);
    if (!ref) {
        return "?" + std::to_string(node);
    }
    std::string out(resolver_.path(ref->file));
    if (ref->def != extract::kNone) {
        const auto& facts = resolver_.surface(ref->file);
        out += ':';
        out += facts.str(facts.defs.qualified_name[ref->def]);
    }
    return out;
}

std::vector<std::string> CodeGraph::dump_edges() const {
    std::vector<std::string> lines;
    for (resolve::FileId f = 0; f < resolver_.file_end(); ++f) {
        if (!resolver_.live(f)) {
            continue;
        }
        const auto& facts = resolver_.surface(f);
        std::vector<GraphId> nodes{materializer_.node({f, extract::kNone})};
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            nodes.push_back(materializer_.node({f, d}));
        }
        for (const auto n : nodes) {
            for (const auto e : sink_.incident_edges(n)) {
                const auto ends = sink_.edge(e);
                if (ends.from != n) {
                    continue;
                }
                std::string line = describe(ends.from) + " -" + std::string(to_string(ends.kind)) +
                                   "[" + std::string(to_string(ends.provenance));
                if (ends.candidates != 0) {
                    line += " of " + std::to_string(ends.candidates);
                }
                line += "]-> " + describe(ends.to);
                lines.push_back(std::move(line));
            }
        }
    }
    std::ranges::sort(lines);
    return lines;
}

} // namespace ulsp::analysis::graph
