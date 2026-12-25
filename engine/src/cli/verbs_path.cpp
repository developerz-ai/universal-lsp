// `ulsp path`: how one symbol reaches another. One route by default and up to five with
// --k; the JSON is `paths[]` either way.
#include "cli/verbs.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/answers.hpp"
#include "engine/render/choices.hpp"

#include <chrono>

namespace ulsp::cli {
namespace {

/// The longest route of several when --max-hops does not say: the MCP tool's default.
constexpr std::size_t hops_of_several = 6;

std::string hops(std::size_t n) {
    return std::to_string(n) + (n == 1 ? " hop" : " hops");
}

std::string guesses(const indexer::DependencyPath& path) {
    return path.uncertain == 0 ? ""
                               : " (" + std::to_string(path.uncertain) + " over heuristic edges)";
}

struct Asked {
    std::string from;
    std::string to;
    std::size_t k = 1;
    std::optional<std::size_t> max_hops;
    bool allow_heuristic = false;

    std::string ends() const { return " from " + from + " to " + to; }
};

indexer::PathsResult find(const indexer::IndexSnapshot& snap, const Asked& asked, const Session& s,
                          const indexer::Meant& first, const indexer::Meant& last) {
    // From every overload of the one name to every overload of the other.
    const indexer::RouteEnds from(snap, first.rows);
    const indexer::RouteEnds to(snap, last.rows);
    if (asked.k == 1 && !asked.max_hops) {
        auto one = indexer::dependency_path(snap, from, to, asked.allow_heuristic);
        indexer::PathsResult out;
        out.uncertain_exists = one.uncertain_exists;
        if (one.path) {
            out.paths.push_back(std::move(*one.path));
        }
        return out;
    }
    // Exit 1 is "no path", a proven verdict: the search gets a day, and one that still
    // found nothing by then is neither a 1 nor a 0.
    const mcp::Deadline deadline(s.env().clock, std::chrono::hours(24));
    auto found = indexer::dependency_paths(
        snap, from, to, asked.allow_heuristic, asked.k,
        static_cast<std::uint32_t>(asked.max_hops.value_or(hops_of_several)),
        [&] { return deadline.passed(); });
    if (found.truncated && found.paths.empty()) {
        throw VerbFailure(Exit::internal,
                          "no path" + asked.ends() + " was found or ruled out in a day",
                          "name a symbol between the two");
    }
    return found;
}

/// Why there is none: what a wider question would find.
std::string none(const indexer::PathsResult& found, const Asked& asked) {
    if (const auto& beyond = found.shortest_beyond) {
        return "the shortest path" + asked.ends() + " is " + hops(beyond->edges.size()) +
               ", over --max-hops " + std::to_string(asked.max_hops.value_or(hops_of_several));
    }
    return "no " + std::string(asked.allow_heuristic ? "" : "certain ") + "dependency path" +
           asked.ends() +
           (found.uncertain_exists
                ? "; one exists through heuristic edges (--allow-heuristic shows it)"
                : "");
}

} // namespace

Answer verb_path(Session& s) {
    const auto& args = s.args();
    Asked asked{args.positional[0], args.positional[1], args.number("--k"), std::nullopt,
                args.has("--allow-heuristic")};
    if (args.has("--max-hops")) {
        asked.max_hops = args.number("--max-hops");
    }
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const auto from = one_symbol(s, *snap, 0);
    const auto to = one_symbol(s, *snap, 1);
    const auto found = find(*snap, asked, s, from, to);
    const auto from_places = indexer::places_of(*snap, from.rows);
    const auto to_places = indexer::places_of(*snap, to.rows);
    const std::string beside = render::other_side(*snap, asked.from, from.rows) +
                               render::other_side(*snap, asked.to, to.rows) +
                               render::passed_over(*snap, asked.from, from.others) +
                               render::passed_over(*snap, asked.to, to.others) +
                               render::place_lines(*snap, from_places) +
                               render::place_lines(*snap, to_places);
    auto others = from.others;
    others.insert(others.end(), to.others.begin(), to.others.end());

    auto& d = s.doc();
    const auto list = d.array();
    std::string text;
    std::string lengths;
    for (std::size_t i = 0; i < found.paths.size(); ++i) {
        const auto& path = found.paths[i];
        const auto item = d.object();
        if (asked.k > 1) {
            text += "path " + std::to_string(i + 1) + ": " + hops(path.edges.size()) +
                    guesses(path) + "\n";
        }
        text += render::route(*snap, path, {d, item});
        lengths += (i == 0 ? "" : ", ") + std::to_string(path.edges.size());
        d.push(list, item);
    }
    d.set(s.data(), "found", d.boolean(!found.paths.empty()));
    d.set(s.data(), "uncertain_exists", d.boolean(found.uncertain_exists));
    d.set(s.data(), "paths", list);
    d.set(s.data(), "passed_over", render::symbols_json(d, *snap, others));
    set_read_as(s, *snap, asked.from, from.rows, "from_read_as");
    set_read_as(s, *snap, asked.to, to.rows, "to_read_as");
    d.set(s.data(), "from_places", render::places_json(d, *snap, from_places));
    d.set(s.data(), "to_places", render::places_json(d, *snap, to_places));

    Answer a;
    if (found.paths.empty()) {
        a.exit = Exit::verdict_false;
        a.summary = none(found, asked);
        a.text = beside.empty() ? "" : beside + a.summary + "\n";
        return a;
    }
    if (asked.k == 1) {
        a.summary = hops(found.paths[0].edges.size()) + asked.ends() + guesses(found.paths[0]);
    } else {
        a.summary = std::to_string(found.paths.size()) +
                    (found.paths.size() == 1 ? " path" : " paths") + asked.ends() + " (" + lengths +
                    " hops)" +
                    (found.paths.size() < asked.k
                         ? "; no other within " + hops(asked.max_hops.value_or(hops_of_several))
                         : "");
    }
    a.text = beside + a.summary + "\n" + text;
    return a;
}

} // namespace ulsp::cli
