// The CLI's answers as text and as JSON, from one function per answer shape, so
// the two can never drift. The MCP tools lay their frames out themselves
// (mcp/tools/) and share the parts both print: `provenance`, `other_matches`,
// signatures (render/source_block.hpp), what a zero is worth (render/uses.hpp)
// and the risk class (index/queries.hpp). Positions are
// 1-based lines for people and agents reading paths (`src/a.ts:12`) — this is
// not the LSP wire, which converts at its own boundary.
#ifndef ULSP_ENGINE_RENDER_ANSWERS_HPP
#define ULSP_ENGINE_RENDER_ANSWERS_HPP

#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/queries.hpp"
#include "engine/rpc/json.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::render {

struct Rendered {
    /// One line: what the answer says.
    std::string summary;
    /// The full text answer, newline-terminated.
    std::string text;
};

/// Where to fill JSON: `data` is an object of `doc`.
struct JsonOut {
    rpc::MutDoc& doc;
    rpc::MutVal data;
};

/// What an edge is short of proven by, ` (candidate 1 of 3)` or ` (heuristic)`; whole_set() of one
/// that is proven by a whole set; empty for a resolved one.
std::string provenance(const indexer::QueryEdge& edge);

/// ` (any of its 3)` after a use that is proven because all it can mean was asked about
/// (index/whole_sets.hpp); "" for 0.
std::string whole_set(std::size_t candidates);

/// Whether `e` is proven for that: it can mean several definitions, all asked about.
bool by_whole_set(const indexer::QueryEdge& e);

/// What the words above mean, for an answer about one of several definitions.
inline constexpr std::string_view whole_group_note =
    "any of its N: the use can mean each of the N definitions of the name, and nothing else\n";

/// The line that says what that means, "" where no dependent is proven so.
std::string whole_set_note(const indexer::Impact& impact);

/// The symbols beside the first of `rows` that `spec` names as well, a line each
/// under a line that says so; empty when it names one symbol. An answer about one
/// of several says which others it is not about: none of `places`, which it is.
std::string other_matches(const indexer::IndexSnapshot& snap, std::string_view spec,
                          const std::vector<indexer::Row>& rows,
                          std::span<const indexer::Row> places = {});

/// A node as JSON: {path, kind, name, line, end_line, handle}.
rpc::MutVal node_json(rpc::MutDoc& doc, const indexer::IndexSnapshot& snap, std::uint32_t node);
/// The same of a node seen before, `handle` being its symbol's.
rpc::MutVal node_json(rpc::MutDoc& doc, const indexer::NodeView& view, std::string_view handle);

/// The node at the other end of `edge`, with what the edge is: {edge, provenance, candidates}, and
/// `proven_by` where a whole set proves it.
rpc::MutVal edge_json(rpc::MutDoc& doc, const indexer::IndexSnapshot& snap, std::uint32_t node,
                      const indexer::QueryEdge& edge);

/// The first `limit` of `hits`; the total is said when that cuts them.
Rendered search(const indexer::IndexSnapshot& snap, std::string_view query,
                const std::vector<indexer::SearchHit>& hits, std::size_t limit, JsonOut out);

/// The first `limit` of `rows`, the total said when that cuts them.
/// `root` is read for signatures when the file is unchanged since indexing.
/// `history` (may be null): piped-in blame, profile and co-change lines. `places`: every one of
/// the container `rows` are places of, or none.
Rendered symbols(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                 std::string_view spec, std::vector<indexer::Row> rows, std::size_t limit,
                 JsonOut out, const indexer::History* history = nullptr,
                 std::span<const indexer::Row> places = {});

/// `  at lines 9, 14; uncertain at line 20`: where the user of a listed edge uses the other end
/// (indexer::use_lines), in the user's file, which `of_the_subject` is the subject's; "" for none.
std::string use_lines(const indexer::UseLines& use, bool of_the_subject);

/// At most `limit` edges each way; the totals count every one. `places`: all of the
/// subject's, where several files open it.
Rendered relations(const indexer::IndexSnapshot& snap, const indexer::Relations& rel,
                   std::size_t limit, JsonOut out, std::span<const indexer::Row> places = {});

/// The first `limit` dependents; the total, the files and the tests are of them all.
Rendered impact(const indexer::IndexSnapshot& snap, const indexer::Impact& impact,
                const indexer::TestEvidence& tests, std::uint32_t depth, std::size_t limit,
                JsonOut out);

/// One route: every hop with the edge it took and that edge's provenance, a line
/// each. `out.data` becomes the route's own object.
std::string route(const indexer::IndexSnapshot& snap, const indexer::DependencyPath& path,
                  JsonOut out);

Rendered cycles(const std::vector<std::vector<std::string>>& cycles, JsonOut out);

/// Paths one per line (affected tests, impacted files).
Rendered path_list(std::string_view what, const std::vector<std::string>& paths, std::size_t limit,
                   JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_ANSWERS_HPP
