// The questions every front-end asks of a snapshot — symbol lookup, search,
// relations, impact (what breaks if this changes), paths, affected tests,
// import cycles — as pure functions over one IndexSnapshot. The CLI and the
// MCP tools call these and render the results with engine/render; neither
// holds query logic of its own.
#ifndef ULSP_ENGINE_INDEX_QUERIES_HPP
#define ULSP_ENGINE_INDEX_QUERIES_HPP

#include "engine/index/gone.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::index::Row;

/// The wire handle of a row (ADR 0009, index/handles.hpp): it names no other symbol of `snap`.
std::string symbol_handle(const IndexSnapshot& snap, Row row);

/// The handle of the definition of `path` whose SymbolKey is `key` (its canonical form);
/// "" when `snap` has none.
std::string symbol_handle(const IndexSnapshot& snap, std::string_view path, std::string_view key);

/// How a bare name of a spec has to be spelled. Forgiven: where nothing has the name, what has it
/// but for case and separators (`orderTotal` for `order_total`) is meant. Exact: nothing is, for a
/// call that writes: a delete that is sent twice would go on from `load` to `Load`.
enum class Spelling : std::uint8_t { forgiven, exact };

/// Rows a user-typed spec names, best first:
///   `#a1b2c3`              a handle (prefix match)
///   `name`                 an exact name anywhere, or by `spelling`
///   `A.b` `A::b` `A#b`     a qualified name anywhere, as stored or with other separators;
///                          in Ruby `A#b` is an instance's method and the others the class's
///                          own, where it has both
///   `N\A::b` `A:b`         (PHP, Lua); else what ends in it (`app.A.b`); else `b` in the
///                          module or package `A` (`store.New`, `app.Repo`)
///   `A.b/2`                of these the functions that take 2 arguments, in a language where
///                          that is part of the name (Elixir)
///   `path/to/file.ts:A.b`  any of these in one file, or in the files whose path ends so
/// Every row of the best of those that fits, so more than one is an ambiguous spec
/// (a C/C++ declaration and its definition are two rows of one symbol). Empty when
/// nothing matches: a lookup never guesses (use `search` for that).
std::vector<Row> resolve_symbol(const IndexSnapshot& snap, std::string_view spec,
                                Spelling spelling = Spelling::forgiven);

/// Whether `spec` is written as what the method `row` is not, in a language whose notation tells
/// the two apart: Ruby's `Publish.call` is the class's own method, `Publish#call` an instance's.
/// resolve_symbol then found none that it says, and `row` is the other one: an answer says so,
/// and a write asks.
bool other_side(const IndexSnapshot& snap, std::string_view spec, Row row);

/// Method `row` as that notation has it: `Publish#call`.
std::string method_notation(const IndexSnapshot& snap, Row row);

/// The functions among `rows` with how many arguments each takes, `Path.join/2`, in the order of
/// `rows`: where that is part of the name, several under one name are several functions.
std::vector<std::string> arities(const IndexSnapshot& snap, std::span<const Row> rows);

/// The rows of `resolve_symbol` as the symbols they are, best ranked first, each with
/// its rows best first. One symbol: the overloads of a name in one file (whatever that
/// file declares under one qualified name), a C/C++ declaration and its definition, a
/// type and its constructors, a container that several files of a package open (a Ruby class,
/// a C++ namespace: plugin.lua `reopened`). More than one: the spec is ambiguous. A question
/// about one symbol then names them all and answers for none; a walk may start from every one.
/// Of a container these are the places the spec names: one for a handle or a path.
std::vector<std::vector<Row>> named_symbols(const IndexSnapshot& snap, std::string_view spec,
                                            Spelling spelling = Spelling::forgiven);
/// Delete lookup, spelled as it is: an explicit symbolic qualifier must match in full after
/// separator normalization, without suffix, module or directory fallback. File and handle selectors
/// remain.
std::vector<std::vector<Row>> exactly_qualified_symbols(const IndexSnapshot& snap,
                                                        std::string_view spec);

/// `symbol`, one of named_symbols, and behind it every other place of its container: what uses
/// a class uses it wherever it is opened, so a question about that is about them all, whichever
/// place was named. Any other symbol as it is.
std::vector<Row> whole_symbol(const IndexSnapshot& snap, std::vector<Row> symbol);

/// The places among the rows of `symbol` that open its container, in their order; empty where
/// that is one, or it is none. An answer is about them all, and lists them.
std::vector<Row> places_of(const IndexSnapshot& snap, const std::vector<Row>& symbol);

/// Their dense nodes.
std::vector<std::uint32_t> nodes_of(const IndexSnapshot& snap, std::span<const Row> rows);

/// What a question about one symbol is about.
struct Meant {
    /// Its rows, best first; empty when the spec names none, or several that may be meant. All
    /// of it (whole_symbol): the first `named` are those the spec names, and to be shown.
    std::vector<Row> rows;
    std::size_t named = 0;
    /// The other symbols of the spec, each as its rows. Beside `rows`, the ones passed over:
    /// every one is in a test, or is a heading or a key of a data file. Without, all there are
    /// to choose from, the program's own first.
    std::vector<std::vector<Row>> others;
};

/// The one symbol `spec` names; of several, the only one of the program itself. An answer has
/// to name the others, for a test's own helper may have been meant. It is none:
///   - for a handle that two symbols share: whoever gives one has chosen;
///   - when the one left is vendored or generated, for then the helper is this repository's;
///   - for a call that writes, which asks (named_symbols).
Meant meant_symbol(const IndexSnapshot& snap, std::string_view spec);

/// For a `spec` that names nothing: what it was probably meant to name, at most `limit`, best
/// first. The symbols whose name is a slip or two away (`Flsk`, `dispatch_reqest`,
/// `Stroe.open`), one row for each qualified name; when there are none, what a search for the
/// words finds. Empty: nothing here is like it.
std::vector<Row> nearest_symbols(const IndexSnapshot& snap, std::string_view spec,
                                 std::size_t limit);

/// resolve_symbol for a bare `name`, over a symbol table alone (a scan, no
/// name index): what `ulsp hook` answers from the cache without decoding facts.
std::vector<Row> rows_named(const analysis::index::SymbolTable& table, std::string_view name);

struct SearchHit {
    Row row = 0;
    float score = 0;
};

std::vector<SearchHit> search(const IndexSnapshot& snap, std::string_view query, std::size_t limit);

/// Which files `index.rank_lower` names, as every search of `snap` takes it.
analysis::search::RankedLower ranked_lower(const IndexSnapshot& snap);

/// Everything that matches among the rows `only` takes, best first: what a list is cut
/// from, and what its total counts.
std::vector<SearchHit> every_match(
    const IndexSnapshot& snap, std::string_view query,
    const std::function<bool(Row)>& only = [](Row /*row*/) { return true; });

/// Where one symbol uses another, in the file of the one that does (use_lines.hpp).
struct UseLines {
    std::vector<std::uint32_t> lines;
    /// Of a proven use: those that write the name as well and are not proven to mean it.
    std::vector<std::uint32_t> open;
};

/// One edge of a node, seen from that node.
struct Related {
    std::uint32_t node = 0; // dense, the other end
    QueryEdge edge;
    UseLines use{}; // empty where not asked
};

struct Relations {
    std::uint32_t subject = 0; // dense
    std::vector<Related> incoming;
    std::vector<Related> outgoing;
    /// Edges that are not `certain` left out (allow_heuristic false), per direction.
    std::size_t uncertain_incoming = 0;
    std::size_t uncertain_outgoing = 0;
};

/// Whether `user`, in no test file, would be using what a test file defines. A guess that says so
/// is the last to list: a name is all it rests on, and code seldom depends on its tests.
bool app_uses_test(const IndexSnapshot& snap, std::uint32_t user, std::uint32_t used);

/// Every non-`contains` edge of `node`, both directions, sorted by kind, then what is likely
/// (app_uses_test), then the other end's path and line. Edges that are not `certain` are counted,
/// not listed, unless `allow_heuristic` (ADR 0010).
Relations relations(const IndexSnapshot& snap, std::uint32_t node, bool allow_heuristic);

/// The same of a container and all its places together (places_of): `nodes`, not empty, the
/// first of them the subject. No edge is listed for each place, nor one between two of them.
/// `group`: the definitions that the question names together, `nodes` among them; a use that can
/// mean each of them and nothing else is certain (whole_sets.hpp).
Relations relations(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                    bool allow_heuristic, std::span<const std::uint32_t> group = {});

struct ImpactItem {
    std::uint32_t node = 0;
    std::uint32_t depth = 0;
    /// The edge that reached it (from the item toward the change).
    analysis::graph::EdgeKind via = analysis::graph::EdgeKind::calls;
    /// No route of `certain` edges reaches it within the depth (only with
    /// allow_heuristic: otherwise such a node is not an item).
    bool heuristic = false;
    /// How many definitions the reference that proves it can mean, every one of them changed
    /// or a dependent itself (whole_sets.hpp); 0 where the reference means one.
    std::uint16_t whole_set = 0;
};

struct Impact {
    std::vector<std::uint32_t> seeds;
    std::vector<ImpactItem> items; // by depth, then path, then line
    /// Files of seeds and items, sorted.
    std::vector<std::string> files;
    /// Impacted files that are tests, sorted: by their path, or with a test in them that is an
    /// item (Rust's `mod tests`). None is no proof that there is none (test_evidence.hpp).
    std::vector<std::string> tests;
    /// Of those, the ones that proven edges alone reach: all, but for allow_heuristic. The nearest
    /// first, then by path: who lists a few lists the ones to run first.
    std::vector<std::string> proven_tests;
    /// The dependents that only an uncertain edge reaches: with allow_heuristic the items marked
    /// so, else those that `uncertain` counts, which were not followed.
    std::vector<std::uint32_t> guesses;
    /// Where the name of what the change takes away is still written.
    std::vector<GoneUse> written;
    /// Those names, qualified.
    std::vector<std::string> gone;
    /// More depend on it, further away than the depth asked for.
    bool deeper = false;
    /// Dependents only an edge that is not `certain` reaches, not followed
    /// (allow_heuristic false): the `+K` an answer reports.
    std::size_t uncertain = 0;
    /// `stop` fired first: all of the above is of what was reached until then.
    bool cut = false;
};

/// Reverse dependency walk from `seeds`: who calls, references, imports,
/// extends ... them, transitively, up to `depth` hops. Over `certain` edges only,
/// unless `allow_heuristic` (ADR 0010): a guessed caller must not widen a blast radius
/// by default. There is no limit on how many: the counts, the files and the tests are
/// of all of them, and who prints a list cuts that list. `stop` is polled at each
/// dependent (null never stops). `gone`: what the change takes away; who still writes the name of
/// that is a dependent by a guess, one hop away.
Impact impact(const IndexSnapshot& snap, std::vector<std::uint32_t> seeds, std::uint32_t depth,
              bool allow_heuristic, const std::function<bool()>& stop = nullptr,
              std::span<const GoneDefinition> gone = {});

struct TestsReached {
    /// Sorted. Those with a test in them that no path calls one (Rust's `mod tests`) are here
    /// where proven edges reach it.
    std::vector<std::string> files;
    std::vector<std::string> proven; // of those, the ones that proven edges alone reach
    bool cut = false;                // `stop` fired first: there may be more
};

/// The test files within `depth` hops of each of `nodes`, over guessed edges too:
/// Impact::tests of symbols that may be the whole program's, with no list of what is
/// between. Two walks for all, the second over proven edges alone: what the symbols of an answer
/// have in common, which a few hops away is most of a program, is walked once.
std::vector<TestsReached> tests_reaching(const IndexSnapshot& snap,
                                         std::span<const std::uint32_t> nodes, std::uint32_t depth,
                                         const std::function<bool()>& stop);

/// How much a change may break: fan-in × public API × no test proven. A test that only may run
/// the change makes it no safer.
struct Risk {
    std::string_view level; // low | medium | high
    std::size_t fan_in = 0; // direct dependents
    bool exported = false;
    std::size_t tests = 0; // tests_told(): 0 is "none found"
    std::string known;     // TestEvidence::describe()

    /// `medium (fan-in 3, public API yes, tests 1 proven)`.
    std::string describe() const;
};

struct TestEvidence;

Risk risk(const IndexSnapshot& snap, const Impact& impact, const TestEvidence& tests);

/// Changed line ranges per path, in the text that was indexed: 1-based, inclusive; {0, 0} is
/// the whole file.
using LineRanges = std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>;

/// Seeds for changed lines: the innermost definition around each, and the file
/// node for a line in none (top-level code). Paths not indexed are skipped
/// and returned in `unknown`.
std::vector<std::uint32_t> seeds_for_changes(const IndexSnapshot& snap, const LineRanges& changes,
                                             std::vector<std::string>& unknown);

/// What a unified diff changes.
struct DiffSeeds {
    std::size_t files = 0; // 0: it is no diff at all
    std::vector<std::uint32_t> nodes;
    /// What it takes away, by path, then line. The index is of the text after it, so none of
    /// `nodes` stands for these.
    Gone gone;
    std::vector<std::string> unknown; // files that are not indexed
    /// Files whose text, as it was indexed, does not have the lines of the diff, or has them in
    /// several places. Which definition changed nobody knows: `nodes` has every one of them.
    std::vector<std::string> taken_whole;
    /// Files where the diff has fewer lines than its header counts (`| head`, an output limit):
    /// what there was of it after that is not among `nodes`, of other files neither.
    std::vector<std::string> cut;
};

/// How far to look for what a diff takes away.
struct DiffAsk {
    std::size_t threads = 1;
    /// Polled before each file; true ends the look. Null: to the end. From each of the threads.
    std::function<bool()> expired{};
};

/// seeds_for_changes() of `git diff` output, by its lines and not by their numbers alone, which may
/// be those of another text (index/diff_lines.hpp). A deleted, renamed or binary file changed
/// whole. `root`: where the files are.
DiffSeeds seeds_for_diff(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::string_view diff, const DiffAsk& ask = {});

/// Seeds for whole files: the file node and every definition in it.
std::vector<std::uint32_t> seeds_for_files(const IndexSnapshot& snap,
                                           const std::vector<std::string>& paths,
                                           std::vector<std::string>& unknown);

/// `seeds`, and every other place of the types among them (whole_symbol): who uses a class uses it
/// wherever it is opened, and a changed line of it is in one place. Not of a module or a namespace:
/// each of its files opens it, and who names it depends on none that changed. Sorted.
std::vector<std::uint32_t> with_every_place(const IndexSnapshot& snap,
                                            std::vector<std::uint32_t> seeds);

/// A resolved edge, or one proven by the name being unique in the workspace.
/// Not certain: a candidate (`*_candidate`), a receiver typed by a lexical hint (heuristic), a
/// convention bridge (synthesized). An edge of a certain kind with `candidates` is one that a
/// whole set of them proves (whole_sets.hpp).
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

/// Where a route may start or end: one node, or each of a symbol that is several, the
/// overloads of a name. A route from any of them to any of the others is a route, so
/// "there is none" is said of them all.
struct RouteEnds {
    RouteEnds(std::uint32_t node) : nodes{node} {}

    /// `rows`: of one symbol (named_symbols).
    RouteEnds(const IndexSnapshot& snap, const std::vector<Row>& rows);

    std::vector<std::uint32_t> nodes;
};

/// The dependency path from `from` to `to` following calls / references /
/// imports / structure forward. Certain edges only, unless
/// `allow_heuristic`: then the path with the fewest uncertain hops, and
/// among those the shortest. A guessed edge never silently routes an answer.
PathResult dependency_path(const IndexSnapshot& snap, const RouteEnds& from, const RouteEnds& to,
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
/// A route holds one node of `from`, its first, and one of `to`, its last.
/// Every walk polls `stop` (null never stops).
PathsResult dependency_paths(const IndexSnapshot& snap, const RouteEnds& from, const RouteEnds& to,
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
