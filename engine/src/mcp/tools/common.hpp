// Shared by the tool sources: the arguments they have in common, how a symbol is
// named on a line (always with its handle), how an uncertain edge says so, and the
// "not found" answer that offers the nearest matches instead of failing.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_COMMON_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_COMMON_HPP

#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/mcp/tool_args.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/answers.hpp"
#include "engine/render/source_block.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/render/uses.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {

// Arguments several tools take: one spelling, one default, one meaning.

/// The symbol a call is about.
Argument handle_argument(std::string name = "handle");
/// Uncertain edges (ADR 0010) are counted always, and followed only when asked.
Argument heuristic_argument(std::string about = "Also follow guessed edges");
/// Uses a write may leave naming what it takes away (write_plan.hpp's `Keep`).
Argument keep_argument();
Argument limit_argument(std::int64_t max, std::int64_t fallback);
Argument cursor_argument();
Argument budget_argument();
Argument apply_argument();

/// `kind name (path:line) #handle`; a file node is `file path`.
std::string node_line(const indexer::IndexSnapshot& snap, std::uint32_t node);

/// A list longer than this is told by file: a hub's names each path dozens of times.
inline constexpr std::size_t by_file_from = 20;

/// node_line() under the path of its file: `kind name :line #handle`, or `file`.
std::string node_in_file(const indexer::IndexSnapshot& snap, std::uint32_t node);

/// `path:line`, or the path alone for a file node.
std::string location(const indexer::IndexSnapshot& snap, std::uint32_t node);

bool is_test_path(std::string_view path);

/// Says when the half of what is left now has gone: what a step may take that others follow.
std::function<bool()> half_the_time(const ToolEnv& env);

/// How far an answer over `env` looks for uses of a name (index/name_uses.hpp):
/// the workspace on disk, until the deadline; asked again in the session, it goes on from
/// there. `env` outlives the scan.
indexer::NameScan name_scan(const ToolEnv& env, std::size_t limit);
/// The same for a step of the answer that others follow: it has half of the time that is left, and
/// `cut` is set once that has ended it, from any thread of the scan. `cut` outlives that.
indexer::NameScan name_scan_step(const ToolEnv& env, std::size_t limit, std::atomic<bool>& cut);
/// The same for what is asked of the places a search found, whatever time it took: each that is not
/// judged would count as one that may mean the symbol. Only a stop ends it.
indexer::NameScan name_scan_to_the_end(const ToolEnv& env, std::size_t limit);
/// The same for a call that writes on the strength of it: every file is read as it is on
/// disk, whatever the index says of its words.
indexer::NameScan name_scan_to_write(const ToolEnv& env, std::size_t limit);

/// The rows a `handle | name [file]` spec names, best first; empty: not found.
std::vector<indexer::Row> lookup(const indexer::IndexSnapshot& snap, std::string_view spec,
                                 indexer::Spelling spelling = indexer::Spelling::forgiven);

/// How many near misses an answer lists.
inline constexpr std::size_t nearest_shown = 8;

/// Each of indexer::nearest_symbols on a line.
std::string nearest_lines(const indexer::IndexSnapshot& snap,
                          const std::vector<indexer::Row>& nearest);

/// The indexed file that `spec` names where a symbol was to be, as the index spells it; nullopt: it
/// names none.
std::optional<std::string> file_named(const ToolEnv& env, std::string_view spec);

/// The answer for a spec that names nothing: the nearest matches, and next `again` with
/// the first of them as its `argument`. A normal result, not an error (ADR 0012).
render::Frame not_found(const indexer::IndexSnapshot& snap, std::string_view spec,
                        const render::Call& again, std::string_view argument = "handle");

/// The symbols a `handle | name | [file:]name` spec names, best first, each as its rows
/// (indexer::named_symbols); empty: not found.
std::vector<std::vector<indexer::Row>>
named(const indexer::IndexSnapshot& snap, std::string_view spec,
      indexer::Spelling spelling = indexer::Spelling::forgiven);

/// indexer::meant_symbol of a spec as an agent copies it out of prose or code.
indexer::Meant meant(const indexer::IndexSnapshot& snap, std::string_view spec);

/// The symbol a question's spec means, or one without rows after filling `frame`: with
/// not_found, or with the symbols to choose from when several may be meant, for an answer about
/// one of them would read as the answer about the one that was. `spec` is the call's `argument`.
/// Symbols passed over open the frame's body, then every place of a container that several files
/// open (indexer::places_of): the answer goes on from there, about them all.
indexer::Meant one_symbol(const ToolEnv& env, std::string_view spec, render::Frame& frame,
                          std::string_view argument);

/// Whether `spec`, as it is written, says another method than `rows` (indexer::other_side), which
/// an answer may be about and a write may not: `frame` then asks.
bool asks_for_other_side(const ToolEnv& env, std::string_view spec,
                         const std::vector<indexer::Row>& rows, render::Frame& frame);

/// The one definition a call that writes is about, its `handle`. It takes nothing for
/// granted: a second symbol of the name, a test's too, or an overload has it ask, and a name
/// in another spelling is none (indexer::Spelling).
std::optional<indexer::Row> one_to_write(const ToolEnv& env, std::string_view spec,
                                         render::Frame& frame, bool qualified_exact = false);

/// Whether `spec` names `row` by all of its name, by one word or by a handle, and not by the end of
/// a longer name or by what it is in.
bool is_named_whole(const indexer::IndexSnapshot& snap, std::string_view spec, indexer::Row row);

/// `impact` of these handles.
render::Call impact_of(const std::vector<std::string>& handles);

/// The id of the language `name` names (an alias is fine). Fails the call for any other,
/// with the ones there are: it would find nothing, and read as "there is none".
std::string language_id(const indexer::IndexSnapshot& snap, std::string_view tool,
                        std::string_view name);

/// The fence language for a file: its index language id.
std::string fence_language(const indexer::IndexSnapshot& snap, std::uint32_t file);

/// What a session remembers a definition's source by (render::ShownSource): one key in
/// `explore` and `symbol`, so each can say what the other has sent.
std::string source_key(const indexer::IndexSnapshot& snap, indexer::Row row);

/// Files read once per answer, by snapshot file index.
class SourceCache {
public:
    SourceCache(const indexer::IndexSnapshot& snap, std::filesystem::path root)
        : snap_(snap), root_(std::move(root)) {}

    const render::SourceFile& get(std::uint32_t file);

    /// A definition's signature (one line, whitespace folded, ≤ 200 chars)
    /// from a fresh file; nullopt when the file drifted or has none.
    std::optional<std::string> signature(indexer::Row row);

private:
    const indexer::IndexSnapshot& snap_;
    std::filesystem::path root_;
    std::map<std::uint32_t, render::SourceFile> files_;
};

/// What the lines of one list say of their symbols: a line that says the same as the last one that
/// said anything reads `as above`. One for each list, for a budget may cut the list before it.
class AsAbove {
public:
    std::string operator()(std::string text) {
        if (text == last_) {
            return "as above";
        }
        last_ = std::move(text);
        return last_;
    }

private:
    std::string last_;
};

/// Whether the size cap leaves room for `text` at the end of `frame`'s body.
bool fits(const render::Frame& frame, std::string_view text, std::size_t after = 0);

/// Paging: items [offset, offset + limit), or as many of them as the answer has room for,
/// and the `next` cursor when more remain.
struct Page {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::optional<std::string> next_cursor;
    /// The bytes the answer has to say after its list.
    std::size_t after = 0;

    /// Whether the line of item `at` still fits `frame`, with what comes `after`. If not, the
    /// page ends before it: one that the size cap cut would be on no page.
    bool takes(std::size_t at, const render::Frame& frame, std::string_view line);
};

Page page(std::size_t total, std::size_t offset, std::size_t limit);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_COMMON_HPP
