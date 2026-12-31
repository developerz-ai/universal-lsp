// `structural_search`: code-shaped pattern search over the indexed files of
// one language, each match with its enclosing symbol's handle.
#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/index/structural.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/unreadable.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ulsp::mcp {
namespace {

/// Characters of a pattern, a rule's too.
constexpr std::size_t max_pattern = 4000;

/// The innermost definition of `file` containing 0-based `line`.
std::optional<indexer::Row> enclosing(const indexer::IndexSnapshot& snap, std::uint32_t file,
                                      std::uint32_t line) {
    const auto& t = snap.symbols();
    std::optional<indexer::Row> best;
    for (const auto r : snap.rows_of_file(file)) {
        if (t.start_line[r] <= line && line <= t.end_line[r] &&
            (!best || t.start_line[r] >= t.start_line[*best])) {
            best = r;
        }
    }
    return best;
}

/// Why the text of the file at `path`, which is indexed, was not searched; "" for one that is gone
/// since, in which nothing matches.
std::string why_not_searched(const std::filesystem::path& path, render::SourceFile::State state) {
    if (state == render::SourceFile::State::outgrown) {
        return "it grew over the size limit of the index";
    }
    std::error_code failed;
    return std::filesystem::exists(path, failed) || failed ? "it cannot be read" : "";
}

/// The files of `scope` in `language` that the index has not, for they could not be read or are too
/// large. What is in a directory that could not be nobody knows: each answer counts those
/// (render::freshness).
std::vector<indexer::UnreadFile> never_read(const indexer::IndexSnapshot& snap,
                                            const indexer::PathScope& scope,
                                            std::string_view language) {
    std::vector<indexer::UnreadFile> out;
    for (const auto& all : {snap.status().unreadable, snap.status().too_large}) {
        if (all == nullptr) {
            continue;
        }
        std::ranges::copy_if(*all, std::back_inserter(out), [&](const indexer::UnreadFile& each) {
            return each.language == language && scope.covers(each.path) &&
                   !snap.file_index(each.path);
        });
    }
    return out;
}

/// `text` as far as `most` characters of it go.
std::string cut_at(std::string_view text, std::size_t most) {
    const auto shown = core::utf8::head(text, most);
    return std::string(shown) + (shown.size() < text.size() ? "..." : "");
}

/// A match as the answer lists it: its line, the definition it is in, what each $X matched.
std::string match_text(const indexer::IndexSnapshot& snap, std::uint32_t file,
                       const render::SourceFile& src,
                       const indexer::StructuralPattern::Match& match) {
    constexpr std::size_t line_chars = 500; // a line of minified code is no answer
    constexpr std::size_t binding_chars = 80;
    const std::uint32_t line = match.start_line + 1;
    std::string out = "  " + std::to_string(line) + "\t" +
                      core::visible(cut_at(src.line(line), line_chars)) + "\n";
    if (src.state() == render::SourceFile::State::fresh) {
        if (const auto row = enclosing(snap, file, match.start_line)) {
            out += "     in " + detail::node_line(snap, snap.row_node(*row)) + "\n";
        }
    }
    for (const auto& b : match.bindings) {
        const auto first_line = std::string_view(b.text).substr(0, b.text.find('\n'));
        out += "     $" + b.name + " = " + core::one_line(cut_at(first_line, binding_chars)) + "\n";
    }
    return out;
}

} // namespace

StructuralAnswer structural_search(const ToolEnv& env, const StructuralParams& params) {
    const auto& snap = *env.snap;
    const auto* language =
        snap.languages().find_by_name(detail::language_id(snap, "structural_search", params.lang));
    const indexer::StructuralPattern pattern(*language, params.pattern);
    const indexer::StructuralRules rules(*language, params.rules);
    const indexer::PathScope scope(env.root, params.paths);
    if (!env.cut_short) { // else the index may lack what is there
        scope.require_files(snap);
    }
    render::Frame f;
    f.cap = params.capped ? render::resolve_budget(std::nullopt, env.tier()) : SIZE_MAX;
    f.body = "query: " + pattern.query_source() + "\n";
    if (!rules.describe().empty()) {
        f.body += "rules: " + rules.describe() + "\n";
    }
    std::vector<std::uint32_t> asked;
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& rec = *snap.files()[file];
        if (rec.extracted && rec.extracted->summary().language == language->id() &&
            scope.covers(rec.path)) {
            asked.push_back(file);
        }
    }
    std::size_t matches = 0;
    std::size_t files = 0;
    std::size_t scanned = 0;
    auto unsearched = never_read(snap, scope, language->id());
    bool partial = false;
    bool cut = false;  // by the limit
    bool full = false; // the answer has no room for another match
    for (const std::uint32_t file : asked) {
        const auto& rec = *snap.files()[file];
        if (cut || full) {
            break;
        }
        if (env.deadline.passed()) {
            partial = true;
            break;
        }
        ++scanned;
        const auto src = render::SourceFile::read(env.root, rec);
        if (src.state() == render::SourceFile::State::missing ||
            src.state() == render::SourceFile::State::outgrown) {
            if (auto why = why_not_searched(env.root / core::path_from_utf8(rec.path), src.state());
                !why.empty()) {
                unsearched.push_back({rec.path, std::move(why)});
            }
            continue;
        }
        // One more than is listed: only then is it known that the limit cut something.
        const std::size_t room = params.limit - matches;
        auto found = rules.find(pattern, src.text(), room == SIZE_MAX ? room : room + 1,
                                env.deadline.stop());
        if (env.deadline.stop().stop_requested()) {
            // Cut mid-file: a rule query that did not finish proves no absence,
            // so this file's matches are not answered.
            partial = true;
            break;
        }
        cut = found.size() > room;
        if (cut) {
            found.pop_back();
        }
        if (found.empty()) {
            continue;
        }
        std::string heading = "\n" + rec.path + "\n";
        for (const auto& m : found) {
            const std::string text = heading + match_text(snap, file, src, m);
            // What the size cap cut would be counted and not shown.
            full = matches != 0 && !detail::fits(f, text);
            if (full) {
                break;
            }
            files += heading.empty() ? 0U : 1U;
            heading.clear();
            ++matches;
            f.body += text;
        }
    }
    f.status = partial || !unsearched.empty() ? "partial" : "ok";
    if (partial) {
        f.retry_after_s = 1;
    }
    const bool stopped = cut || full || partial;
    // Never "3 matches in 2 of 5 files" for a search that stopped at the fifth of 634.
    const std::string of_asked = " of " + std::to_string(asked.size()) + " " +
                                 std::string(language->id()) + core::plural(asked.size(), " file");
    f.summary = core::counted(matches, "match", "matches") + (full ? " listed" : "") + " in " +
                (stopped ? core::counted(files, "file") +
                               (partial ? " (deadline reached"
                                : full  ? " (the answer is full"
                                        : " (limit reached") +
                               " after " + std::to_string(scanned) + of_asked +
                               (partial || full ? "; narrow with paths)" : ")")
                         : std::to_string(files) + of_asked);
    if (!unsearched.empty()) {
        f.summary += "; " + core::counted(unsearched.size(), "file") +
                     (unsearched.size() == 1 ? " was" : " were") + " not searched";
        f.body += "\n" + detail::path_lines(unsearched, "not searched");
    }
    if (matches == 0) {
        f.next.push_back({"search", {{"query", render::quote(params.pattern)}}});
    }
    return {std::move(f), stopped};
}

ToolSpec structural_search_tool(const ToolContext& ctx) {
    const auto inside_and_has = [](std::string inside, std::string has) {
        return Arguments{arg::text("inside", std::move(inside), max_pattern),
                         arg::text("has", std::move(has), max_pattern)};
    };
    Arguments rules =
        inside_and_has("The match lies within a match of this", "A match of this lies within it");
    rules.push_back(arg::object("not", inside_and_has({}, {}), "The same two, negated"));
    return ToolSpec{
        .name = "structural_search",
        .description =
            "Finds code by its shape. The pattern is code in `lang`: $X matches one node (the same "
            "name twice: the same text), $$$ any run of nodes, as in `fetch($URL, $$$)`. Returns "
            "each match's line, enclosing symbol and what each $X matched.",
        .arguments = {arg::required(arg::text("pattern", {}, max_pattern)),
                      arg::required(arg::text("lang", "Language id or alias")),
                      arg::list("paths", 50, "Files or directories"),
                      detail::limit_argument(500, 50),
                      arg::object("rules", std::move(rules),
                                  "Keeps a match if every rule holds; each is a pattern")},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    StructuralParams p;
                    p.pattern = args.text("pattern");
                    p.lang = args.text("lang");
                    p.paths = args.list("paths");
                    p.limit = args.count("limit");
                    const ToolArgs keep = args.object("rules");
                    const ToolArgs drop = keep.object("not");
                    p.rules = {.inside = keep.text("inside"),
                               .has = keep.text("has"),
                               .not_inside = drop.text("inside"),
                               .not_has = drop.text("has")};
                    if (args.has("rules") && p.rules.empty()) {
                        args.fail("'rules' names no rule",
                                  "pass inside, has, or not: {inside, has}; or drop 'rules'");
                    }
                    return structural_search(env, p).frame;
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
