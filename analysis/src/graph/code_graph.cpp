#include "analysis/graph/code_graph.hpp"

#include <algorithm>

namespace ulsp::analysis::graph {

void CodeGraph::upsert(std::string_view path, extract::FileFacts facts) {
    const auto id = resolver_.upsert(path, std::move(facts));
    materializer_.sync_nodes(id, path, resolver_.facts(id));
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

void CodeGraph::settle() {
    for (const auto f : materializer_.take_cut_owners()) {
        resolver_.mark_dirty(f);
    }
    resolver_.resolve([this](resolve::FileId file, std::span<const resolve::ResolvedEdge> edges) {
        materializer_.sync_edges(file, edges);
    });
}

std::optional<GraphId> CodeGraph::node(std::string_view path,
                                       std::string_view qualified_name) const {
    const auto id = resolver_.find(path);
    if (!id) {
        return std::nullopt;
    }
    const auto& facts = resolver_.facts(*id);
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
        const auto& facts = resolver_.facts(ref->file);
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
        const auto& facts = resolver_.facts(f);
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
                                   "[" + std::string(to_string(sink_.edge_provenance(e)));
                if (const auto c = sink_.edge_candidates(e); c != 0) {
                    line += " of " + std::to_string(c);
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
