// Resolution precision against SCIP ground truth (plan 101 slices 10, 20):
// a compiler-backed indexer's reference -> definition pairs
// (scripts/fixtures/scip-truth.ts) lifted to the graph's granularity — the
// definition enclosing the reference -> the definition it names — and
// compared with the certain edges resolution produced, with and without the
// Tier 3 type columns.
#ifndef ULSP_TESTS_ANALYSIS_TYPES_SCIP_HPP
#define ULSP_TESTS_ANALYSIS_TYPES_SCIP_HPP

#include "precision.hpp"

#include <charconv>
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
               std::to_string(tier2.confirmed) + "/" + std::to_string(tier2.certain) + ") recall " +
               pct(tier2.recall()) + "; tier3 precision " + pct(tier3.precision()) + " (" +
               std::to_string(tier3.confirmed) + "/" + std::to_string(tier3.certain) + ") recall " +
               pct(tier3.recall()) + "; tier3 gained " + std::to_string(gained) + ", confirmed " +
               std::to_string(gained_confirmed);
    }
};

using EdgeKey = std::pair<std::string, std::string>; // from, to as dump_edges spells them

/// One truth line: `ref_path ref_line ref_col def_path def_line def_col`,
/// tab-separated (a path may hold a space).
struct TruthRow {
    std::string ref_path;
    std::uint32_t ref_line = 0;
    std::uint32_t ref_col = 0;
    std::string def_path;
    std::uint32_t def_line = 0;
    std::uint32_t def_col = 0;
};

inline TruthRow parse_truth(const std::string& line) {
    std::vector<std::string> cells;
    std::size_t at = 0;
    for (auto tab = line.find('\t'); tab != std::string::npos; tab = line.find('\t', at)) {
        cells.push_back(line.substr(at, tab - at));
        at = tab + 1;
    }
    cells.push_back(line.substr(at));
    auto number = [&](std::size_t i) {
        const auto& c = cells[i];
        std::uint32_t v = 0;
        const auto [end, ec] = std::from_chars(c.data(), c.data() + c.size(), v);
        if (ec != std::errc{} || end != c.data() + c.size()) {
            throw core::InvariantError("test::parse_truth", "malformed truth line: " + line,
                                       "regenerate it with scripts/fixtures/scip-truth.ts");
        }
        return v;
    };
    if (cells.size() != 6) {
        throw core::InvariantError("test::parse_truth",
                                   "a truth line has " + std::to_string(cells.size()) +
                                       " tab-separated cells, not 6: " + line,
                                   "regenerate it with scripts/fixtures/scip-truth.ts");
    }
    return {.ref_path = cells[0],
            .ref_line = number(1),
            .ref_col = number(2),
            .def_path = cells[3],
            .def_line = number(4),
            .def_col = number(5)};
}

/// `truth`: scip-truth.ts output. Lines naming a definition the extractor
/// has no def for (a module, a local) are not edges of the graph: skipped.
/// A truth that yields no edge at all is an error, never a perfect score.
inline std::set<EdgeKey> scip_edges(const std::map<std::string, std::string>& files,
                                    const std::string& truth) {
    struct Defs {
        extract::FileFacts facts;
        /// (line << 32 | column) of a definition's name -> its key.
        std::map<std::uint64_t, std::string> by_start;
    };

    std::map<std::string, Defs> by_path;
    for (const auto& [path, text] : files) {
        if (const auto* lang = detect(path, text);
            lang != nullptr && !resolve::Resolver::is_config(path)) {
            Defs d{.facts = extract(lang->id(), text), .by_start = {}};
            const auto& defs = d.facts.defs;
            for (std::uint32_t i = 0; i < defs.size(); ++i) {
                d.by_start.emplace((std::uint64_t{defs.name_range[i].start_line} << 32U) |
                                       defs.name_range[i].start_col,
                                   path + ":" + std::string(d.facts.str(defs.qualified_name[i])));
            }
            by_path.emplace(path, std::move(d));
        }
    }
    // The innermost definition containing a position: a linear scan of the
    // file's definitions, which a test corpus keeps small.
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
            best == extract::kNone
                ? path
                : path + ":" + std::string(it->second.facts.str(d.qualified_name[best])));
    };
    auto defined = [&](const std::string& path, std::uint32_t line, std::uint32_t col) {
        const auto it = by_path.find(path);
        if (it == by_path.end()) {
            return std::optional<std::string>{};
        }
        const auto found = it->second.by_start.find((std::uint64_t{line} << 32U) | col);
        return found == it->second.by_start.end() ? std::optional<std::string>{}
                                                  : std::optional<std::string>(found->second);
    };
    std::set<EdgeKey> out;
    std::istringstream in(truth);
    for (std::string line; std::getline(in, line);) {
        if (line.empty()) {
            continue;
        }
        const auto row = parse_truth(line);
        const auto from = enclosing(row.ref_path, row.ref_line, row.ref_col);
        const auto to = defined(row.def_path, row.def_line, row.def_col);
        if (from && to && *from != *to) {
            out.emplace(*from, *to);
        }
    }
    if (out.empty()) {
        throw core::InvariantError("test::scip_edges",
                                   "the ground truth names no definition of these files",
                                   "pass the scip-truth.ts output for this same checkout");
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
        if (!line.empty()) {
            indexed.insert(parse_truth(line).ref_path);
        }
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
