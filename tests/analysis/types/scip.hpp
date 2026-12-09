// Resolution precision against SCIP ground truth (plan 101 slices 10, 20):
// a compiler-backed indexer's reference -> definition pairs
// (scripts/fixtures/scip-truth.ts) lifted to the graph's granularity — the
// definition enclosing the reference -> the definition it names — and
// compared with the certain edges resolution produced, with and without the
// Tier 3 type columns.
#ifndef ULSP_TESTS_ANALYSIS_TYPES_SCIP_HPP
#define ULSP_TESTS_ANALYSIS_TYPES_SCIP_HPP

#include "precision.hpp"

#include <set>
#include <sstream>

namespace ulsp::analysis::test {

struct ScipScore {
    /// Certain reference edges (calls, references, reads, writes, extends,
    /// implements, instantiates) and how many SCIP confirms.
    std::size_t certain = 0;
    std::size_t confirmed = 0;
    /// The ground truth's edges, and how many resolution found.
    std::size_t truth = 0;
    std::size_t found = 0;

    double precision() const { return certain == 0 ? 1.0 : double(confirmed) / double(certain); }

    double recall() const { return truth == 0 ? 1.0 : double(found) / double(truth); }
};

struct ScipReport {
    ScipScore tier2;
    ScipScore tier3;
    /// Certain edges Tier 3 added (Tier 2 had none, or only candidates), and
    /// how many SCIP confirms: the precision of what receiver typing gives.
    std::size_t gained = 0;
    std::size_t gained_confirmed = 0;
    /// Edges Tier 3 added that SCIP does not confirm, for a person to read.
    std::vector<std::string> wrong;
    /// A sample of every certain edge SCIP does not confirm.
    std::vector<std::string> unconfirmed;

    std::string report() const {
        auto pct = [](double v) {
            std::ostringstream s;
            s.precision(4);
            s << v * 100 << "%";
            return s.str();
        };
        return "tier2 precision " + pct(tier2.precision()) + " (" +
               std::to_string(tier2.confirmed) + "/" + std::to_string(tier2.certain) +
               ") recall " + pct(tier2.recall()) + "; tier3 precision " +
               pct(tier3.precision()) + " (" + std::to_string(tier3.confirmed) + "/" +
               std::to_string(tier3.certain) + ") recall " + pct(tier3.recall()) +
               "; tier3 gained " + std::to_string(gained) + ", confirmed " +
               std::to_string(gained_confirmed);
    }
};

using EdgeKey = std::pair<std::string, std::string>; // from, to as dump_edges spells them

/// `truth`: scip-truth.ts output. Lines naming a definition the extractor
/// has no def for (a module, a local) are not edges of the graph: skipped.
inline std::set<EdgeKey> scip_edges(const std::map<std::string, std::string>& files,
                                    const std::string& truth) {
    struct Defs {
        extract::FileFacts facts;
    };
    std::map<std::string, Defs> by_path;
    for (const auto& [path, text] : files) {
        if (const auto* lang = detect(path, text); lang != nullptr && !resolve::Resolver::is_config(path)) {
            by_path.emplace(path, Defs{extract(lang->id(), text)});
        }
    }
    auto enclosing = [&](const std::string& path, std::uint32_t line, std::uint32_t col) {
        const auto it = by_path.find(path);
        if (it == by_path.end()) {
            return std::optional<std::string>{};
        }
        const auto& d = it->second.facts.defs;
        std::uint32_t best = extract::kNone;
        for (std::uint32_t i = 0; i < d.size(); ++i) {
            const auto& r = d.range[i];
            const bool after = line > r.start_line || (line == r.start_line && col >= r.start_col);
            const bool before = line < r.end_line || (line == r.end_line && col < r.end_col);
            if (after && before &&
                (best == extract::kNone || d.range[best].bytes.begin <= r.bytes.begin)) {
                best = i;
            }
        }
        return std::optional<std::string>(
            best == extract::kNone ? path
                                   : path + ":" + std::string(it->second.facts.str(
                                                      d.qualified_name[best])));
    };
    auto defined = [&](const std::string& path, std::uint32_t line, std::uint32_t col) {
        const auto it = by_path.find(path);
        if (it == by_path.end()) {
            return std::optional<std::string>{};
        }
        const auto& d = it->second.facts.defs;
        for (std::uint32_t i = 0; i < d.size(); ++i) {
            if (d.name_range[i].start_line == line && d.name_range[i].start_col == col) {
                return std::optional<std::string>(
                    path + ":" + std::string(it->second.facts.str(d.qualified_name[i])));
            }
        }
        return std::optional<std::string>{};
    };
    std::set<EdgeKey> out;
    std::istringstream in(truth);
    for (std::string line; std::getline(in, line);) {
        std::istringstream row(line);
        std::string ref_path;
        std::string def_path;
        std::uint32_t rl = 0;
        std::uint32_t rc = 0;
        std::uint32_t dl = 0;
        std::uint32_t dc = 0;
        if (!(row >> ref_path >> rl >> rc >> def_path >> dl >> dc)) {
            throw core::InvariantError("test::scip_edges", "malformed truth line: " + line,
                                       "regenerate it with scripts/fixtures/scip-truth.ts");
        }
        const auto from = enclosing(ref_path, rl, rc);
        const auto to = defined(def_path, dl, dc);
        if (from && to && *from != *to) {
            out.emplace(*from, *to);
        }
    }
    return out;
}

inline bool reference_kind(const std::string& kind) {
    static const std::set<std::string> kinds{"calls",   "references", "reads",       "writes",
                                             "extends", "implements", "instantiates"};
    return kinds.contains(kind);
}

inline ScipScore score(const std::set<EdgeKey>& certain, const std::set<EdgeKey>& truth) {
    ScipScore s;
    s.certain = certain.size();
    s.truth = truth.size();
    for (const auto& e : certain) {
        s.confirmed += truth.contains(e) ? 1U : 0U;
    }
    for (const auto& e : truth) {
        s.found += certain.contains(e) ? 1U : 0U;
    }
    return s;
}

inline ScipReport scip_measure(const std::map<std::string, std::string>& files,
                               const std::string& truth, const std::string& root = kFixtureRoot) {
    const auto expected = scip_edges(files, truth);
    // Only files the indexer read are scored: a file outside its tsconfig has
    // no truth, which says nothing about our edges from it.
    std::set<std::string> indexed;
    std::istringstream rows(truth);
    for (std::string line; std::getline(rows, line);) {
        indexed.insert(line.substr(0, line.find('\t')));
    }
    auto certain = [&](bool typed) {
        std::set<EdgeKey> out;
        for (const auto& line : resolve_edges(files, root, typed, nullptr)) {
            const auto e = parse_edge(line);
            if (reference_kind(e.kind) && indexed.contains(e.from.substr(0, e.from.find(':')))) {
                out.emplace(e.from, e.to);
            }
        }
        return out;
    };
    const auto before = certain(false);
    const auto after = certain(true);
    ScipReport r;
    r.tier2 = score(before, expected);
    r.tier3 = score(after, expected);
    for (const auto& e : after) {
        if (!expected.contains(e) && r.unconfirmed.size() < 15) {
            r.unconfirmed.push_back(e.first + " -> " + e.second);
        }
        if (before.contains(e)) {
            continue;
        }
        ++r.gained;
        if (expected.contains(e)) {
            ++r.gained_confirmed;
        } else if (r.wrong.size() < 15) {
            r.wrong.push_back(e.first + " -> " + e.second);
        }
    }
    return r;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_TYPES_SCIP_HPP
