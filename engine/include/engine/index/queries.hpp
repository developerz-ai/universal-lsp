// The questions every front-end asks of a snapshot — symbol lookup, search,
// relations, impact (what breaks if this changes), paths, affected tests,
// import cycles — as pure functions over one IndexSnapshot. The CLI and the
// MCP tools call these and render the results with engine/render; neither
// holds query logic of its own.
#ifndef ULSP_ENGINE_INDEX_QUERIES_HPP
#define ULSP_ENGINE_INDEX_QUERIES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::index::Row;

/// The wire handle of a row (ADR 0009): `#` + 6 hex digits of its symbol key.
std::string symbol_handle(const IndexSnapshot& snap, Row row);

/// Rows a user-typed spec names, best first:
///   `#a1b2c3`              a handle (prefix match)
///   `path/to/file.ts:A.b`  a qualified name in one file
///   `A.b` / `A::b`         a qualified name anywhere
///   `name`                 an exact name anywhere (case-insensitive when no exact-case hit)
/// Empty when nothing matches: a lookup never guesses (use `search` for that).
std::vector<Row> resolve_symbol(const IndexSnapshot& snap, std::string_view spec);

/// resolve_symbol for a bare `name`, over a symbol table alone (a scan, no
/// name index): what `ulsp hook` answers from the cache without decoding facts.
std::vector<Row> rows_named(const analysis::index::SymbolTable& table, std::string_view name);

struct SearchHit {
    Row row = 0;
    float score = 0;
};

std::vector<SearchHit> search(const IndexSnapshot& snap, std::string_view query, std::size_t limit);

/// One edge of a node, seen from that node.
struct Related {
    std::uint32_t node = 0; // dense, the other end
    QueryEdge edge;
};

struct Relations {
    std::uint32_t subject = 0; // dense
    std::vector<Related> incoming;
    std::vector<Related> outgoing;
    /// Edges that are not `certain` left out (allow_heuristic false), per direction.
    std::size_t uncertain_incoming = 0;
    std::size_t uncertain_outgoing = 0;
};

/// Every non-`contains` edge of `node`, both directions, sorted by kind then
/// the other end's path and line. Edges that are not `certain` are counted,
/// not listed, unless `allow_heuristic` (ADR 0010).
Relations relations(const IndexSnapshot& snap, std::uint32_t node, bool allow_heuristic);

struct ImpactItem {
    std::uint32_t node = 0;
    std::uint32_t depth = 0;
    /// The edge that reached it (from the item toward the change).
    analysis::graph::EdgeKind via = analysis::graph::EdgeKind::calls;
    /// No route of `certain` edges reaches it within the depth (only with
    /// allow_heuristic: otherwise such a node is not an item).
    bool heuristic = false;
};

struct Impact {
    std::vector<std::uint32_t> seeds;
    std::vector<ImpactItem> items; // by depth, then path, then line
    /// Files of seeds and items, sorted.
    std::vector<std::string> files;
    /// Impacted files that are tests, sorted.
    std::vector<std::string> tests;
    /// A depth or result limit cut the walk short.
    bool truncated = false;
    /// Dependents only an edge that is not `certain` reaches, not followed
    /// (allow_heuristic false): the `+K` an answer reports.
    std::size_t uncertain = 0;
};

/// Reverse dependency walk from `seeds`: who calls, references, imports,
/// extends ... them, transitively, up to `depth` hops and `limit` items.
/// Over `certain` edges only, unless `allow_heuristic` (ADR 0010): a guessed
/// caller must not widen a blast radius by default.
Impact impact(const IndexSnapshot& snap, std::vector<std::uint32_t> seeds, std::uint32_t depth,
              std::size_t limit, bool allow_heuristic);

/// Changed line ranges per path from a unified diff (`git diff` output):
/// new-side 1-based inclusive ranges; a deleted file maps to {0, 0}.
std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>
parse_unified_diff(std::string_view diff);

/// Seeds for changed lines: the innermost definitions overlapping each
/// range, or the file node when none does. Paths not indexed are skipped
/// and returned in `unknown`.
std::vector<std::uint32_t> seeds_for_changes(
    const IndexSnapshot& snap,
    const std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>& changes,
    std::vector<std::string>& unknown);

/// Seeds for whole files: the file node and every definition in it.
std::vector<std::uint32_t> seeds_for_files(const IndexSnapshot& snap,
                                           const std::vector<std::string>& paths,
                                           std::vector<std::string>& unknown);

/// A resolved edge, or one proven by the name being unique in the workspace.
/// Not certain: a candidate (`*_candidate`, or `candidates` > 0), a receiver
/// typed by a lexical hint (heuristic), a convention bridge (synthesized).
/// The one rule impact, relations and path walk by default; the others only
/// with `allow_heuristic` (ADR 0010).
bool certain(const QueryEdge& edge) noexcept;

struct DependencyPath {
    /// Dense nodes, `from` first, `to` last.
    std::vector<std::uint32_t> nodes;
    /// `edges[i]` leads from `nodes[i]` to `nodes[i + 1]`: each hop's kind
    /// and provenance.
    std::vector<QueryEdge> edges;
    /// Hops over edges that are not `certain`.
    std::size_t uncertain = 0;
};

struct PathResult {
    /// The path; nullopt when there is none under the options.
    std::optional<DependencyPath> path;
    /// Certain edges only and none found: whether a path exists through
    /// uncertain edges (what `allow_heuristic` would find).
    bool uncertain_exists = false;
};

/// The dependency path from `from` to `to` following calls / references /
/// imports / structure forward. Certain edges only, unless
/// `allow_heuristic`: then the path with the fewest uncertain hops, and
/// among those the shortest. A guessed edge never silently routes an answer.
PathResult dependency_path(const IndexSnapshot& snap, std::uint32_t from, std::uint32_t to,
                           bool allow_heuristic);

struct PathsResult {
    /// Loopless paths of at most `max_hops` hops with distinct node sequences,
    /// best first: fewest uncertain hops, then fewest hops, then node order.
    /// At most `k`.
    std::vector<DependencyPath> paths;
    /// `paths` is empty and a route exists: the shortest one by hops (then by
    /// uncertain hops), longer than `max_hops`.
    std::optional<DependencyPath> shortest_beyond;
    /// `paths` starts with a route that guesses: the route with the fewest
    /// uncertain hops, when it is longer than `max_hops` (so not in `paths`).
    std::optional<DependencyPath> fewer_guesses_beyond;
    /// As PathResult: no certain path, but one through uncertain edges.
    bool uncertain_exists = false;
    /// `stop` fired before the search for routes finished: `paths` holds what
    /// was proven so far, and an empty `paths` does not mean there is none.
    bool truncated = false;
    /// `stop` fired in a walk beyond the limit, after the routes were settled:
    /// the `*_beyond` fields and `uncertain_exists` are unknown, `paths` is
    /// complete.
    bool unexplained = false;
    /// Search labels queued by the bounded walks: the work they did.
    std::size_t labels = 0;
};

/// The `k` best dependency paths from `from` to `to` of at most `max_hops`
/// hops (Yen's algorithm over dependency_path's rule and order). Two paths
/// differ in at least one node; parallel edges between the same two nodes are
/// one hop. The routes come from walks that stay within `max_hops` of their
/// start; only then, when nothing fits or the best that fits guesses, an
/// unbounded walk fills the `*_beyond` fields / `uncertain_exists`. `k` 1
/// first takes dependency_path's one unbounded walk and answers with it when
/// it fits (on certain edges also when it does not: nothing shorter exists).
/// Every walk polls `stop` (null never stops).
PathsResult dependency_paths(const IndexSnapshot& snap, std::uint32_t from, std::uint32_t to,
                             bool allow_heuristic, std::size_t k, std::uint32_t max_hops,
                             const std::function<bool()>& stop);

/// Import cycles: strongly connected sets of files over `imports` edges
/// (size > 1, or a file importing itself). Each sorted; the list sorted.
std::vector<std::vector<std::string>> import_cycles(const IndexSnapshot& snap);

/// Display data for a dense node.
struct NodeView {
    std::string path;
    std::string name;       // qualified name; "" for a file
    std::string kind;       // "file", "function", ...
    std::uint32_t line = 0; // 1-based start line; 0 for a file
    std::uint32_t end_line = 0;
    std::optional<Row> row;
};

NodeView view(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERIES_HPP
