// Tier 3's effect on resolution, measured: resolve a project twice — with
// the type engine's receiver and definition types, and with them stripped
// (Tier 2 alone) — and classify every certain edge that differs.
#ifndef ULSP_TESTS_ANALYSIS_TYPES_PRECISION_HPP
#define ULSP_TESTS_ANALYSIS_TYPES_PRECISION_HPP

#include "../project.hpp"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>

namespace ulsp::analysis::test {

struct Precision {
    /// A candidate edge in Tier 2 is a certain one now.
    std::size_t candidate_to_certain = 0;
    /// Tier 2 had no edge at all; there is a certain one now.
    std::size_t unresolved_to_certain = 0;
    /// Same certain edge, provenance upgraded (`heuristic` -> `resolved`).
    std::size_t heuristic_to_resolved = 0;
    /// A Tier 2 certain edge that is gone: a wrong edge from one side.
    std::size_t lost_certain = 0;
    std::uint64_t typed_receivers = 0;
    std::size_t certain_before = 0;
    std::size_t certain_after = 0;
    /// A few new certain edges per kind of upgrade, for a person to check.
    std::vector<std::string> samples;

    std::string report() const {
        return "candidate->certain " + std::to_string(candidate_to_certain) +
               ", unresolved->certain " + std::to_string(unresolved_to_certain) +
               ", heuristic->resolved " + std::to_string(heuristic_to_resolved) +
               ", lost certain " + std::to_string(lost_certain) + ", certain edges " +
               std::to_string(certain_before) + " -> " + std::to_string(certain_after);
    }
};

struct EdgeLine {
    std::string from;
    std::string kind;
    std::string provenance;
    std::string to;
};

inline EdgeLine parse_edge(const std::string& line) {
    const auto dash = line.find(" -");
    const auto open = line.find('[', dash);
    const auto close = line.find("]-> ", open);
    auto prov = line.substr(open + 1, close - open - 1);
    prov = prov.substr(0, prov.find(' '));
    return {.from = line.substr(0, dash),
            .kind = line.substr(dash + 2, open - dash - 2),
            .provenance = prov,
            .to = line.substr(close + 4)};
}

/// Tier 2 alone: the Tier 3 columns cleared.
inline extract::FileFacts without_types(extract::FileFacts facts) {
    for (auto& via : facts.refs.receiver_via) {
        via = extract::TypeVia::none;
    }
    for (auto& t : facts.defs.type) {
        t = {};
    }
    return facts;
}

inline std::vector<std::string> resolve_edges(const std::map<std::string, std::string>& files,
                                              const std::string& root, bool typed,
                                              std::uint64_t* typed_receivers) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), root);
    for (const auto& [path, text] : files) {
        if (resolve::Resolver::is_config(path)) {
            (void)g.set_config(path, text).value();
        }
    }
    for (const auto& [path, text] : files) {
        if (resolve::Resolver::is_config(path)) {
            continue;
        }
        if (const auto* lang = detect(path, text)) {
            auto facts = extract(lang->id(), text);
            g.upsert(path, resolve::in_memory(std::make_shared<const extract::FileFacts>(
                               typed ? std::move(facts) : without_types(std::move(facts)))));
        }
    }
    g.settle();
    if (typed_receivers != nullptr) {
        *typed_receivers = g.resolver().stats().typed_receivers;
    }
    std::vector<std::string> out;
    for (const auto& line : g.dump_edges()) {
        if (line.find(" -contains[") == std::string::npos) {
            out.push_back(line);
        }
    }
    return out;
}

inline Precision measure(const std::map<std::string, std::string>& files,
                         const std::string& root = kFixtureRoot) {
    Precision p;
    using Key = std::tuple<std::string, std::string, std::string>; // from, kind, to
    std::map<Key, std::string> before_certain;
    std::set<Key> before_candidates;
    for (const auto& line : resolve_edges(files, root, false, nullptr)) {
        const auto e = parse_edge(line);
        if (e.kind.ends_with("_candidate")) {
            before_candidates.insert({e.from, e.kind.substr(0, e.kind.size() - 10), e.to});
        } else {
            before_certain[{e.from, e.kind, e.to}] = e.provenance;
        }
    }
    std::set<Key> after_certain;
    for (const auto& line : resolve_edges(files, root, true, &p.typed_receivers)) {
        const auto e = parse_edge(line);
        if (e.kind.ends_with("_candidate")) {
            continue;
        }
        const Key key{e.from, e.kind, e.to};
        after_certain.insert(key);
        if (const auto it = before_certain.find(key); it != before_certain.end()) {
            if (it->second == "heuristic" && e.provenance == "resolved") {
                ++p.heuristic_to_resolved;
            }
        } else if (before_candidates.contains(key)) {
            if (++p.candidate_to_certain <= 15) {
                p.samples.push_back("candidate->certain " + line);
            }
        } else if (++p.unresolved_to_certain <= 15) {
            p.samples.push_back("unresolved->certain " + line);
        }
    }
    for (const auto& [key, prov] : before_certain) {
        if (!after_certain.contains(key)) {
            ++p.lost_certain;
        }
    }
    p.certain_before = before_certain.size();
    p.certain_after = after_certain.size();
    return p;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_TYPES_PRECISION_HPP
