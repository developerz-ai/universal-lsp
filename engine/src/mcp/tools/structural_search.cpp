// `structural_search`: code-shaped pattern search over the indexed files of
// one language, each match with its enclosing symbol's handle.
#include "engine/index/structural.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>

namespace ulsp::mcp {
namespace {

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

} // namespace

render::Frame structural_search(const ToolEnv& env, const StructuralParams& params) {
    const auto& snap = *env.snap;
    const auto owned = env.host != nullptr ? env.host->language_registry() : nullptr;
    const auto& registry = owned ? *owned : analysis::parse::LanguageRegistry::builtin();
    const auto* language = registry.find_by_name(params.lang);
    if (language == nullptr) {
        throw BadArgument("structural_search", "no language named \"" + params.lang + "\"",
                          "pass a language id such as typescript, python, go, rust, cpp");
    }
    const indexer::StructuralPattern pattern(*language, params.pattern);
    const indexer::StructuralRules rules(*language, params.rules);
    render::Frame f;
    f.cap = render::resolve_budget(std::nullopt, env.tier());
    std::string body = "query: " + pattern.query_source() + "\n";
    if (!rules.describe().empty()) {
        body += "rules: " + rules.describe() + "\n";
    }
    std::size_t matches = 0;
    std::size_t files = 0;
    std::size_t scanned = 0;
    bool partial = false;
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& rec = *snap.files()[file];
        if (!rec.extracted || rec.extracted->summary().language != language->id() ||
            (!params.paths.empty() &&
             std::none_of(params.paths.begin(), params.paths.end(),
                          [&](const std::string& p) { return rec.path.starts_with(p); }))) {
            continue;
        }
        if (matches >= params.limit) {
            break;
        }
        if (env.deadline.passed()) {
            partial = true;
            break;
        }
        ++scanned;
        const auto src = render::SourceFile::read(env.root, rec);
        if (src.state() == render::SourceFile::State::missing) {
            continue;
        }
        const auto found =
            rules.find(pattern, src.text(), params.limit - matches, env.deadline.stop());
        if (env.deadline.stop().stop_requested()) {
            // Cut mid-file: a rule query that did not finish proves no absence,
            // so this file's matches are not answered.
            partial = true;
            break;
        }
        if (found.empty()) {
            continue;
        }
        ++files;
        body += "\n" + rec.path + "\n";
        for (const auto& m : found) {
            ++matches;
            body += "  " + std::to_string(m.start_line + 1) + "\t" +
                    std::string(src.line(m.start_line + 1)) + "\n";
            if (src.state() == render::SourceFile::State::fresh) {
                if (const auto row = enclosing(snap, file, m.start_line)) {
                    body += "     in " + detail::node_line(snap, snap.row_node(*row)) + "\n";
                }
            }
            for (const auto& b : m.bindings) {
                constexpr std::size_t shown = 80;
                std::string text = b.text.substr(0, b.text.find('\n'));
                if (text.size() > shown) {
                    text = text.substr(0, shown) + "...";
                }
                body += "     $" + b.name + " = " + text + "\n";
            }
        }
    }
    f.body = std::move(body);
    f.status = partial ? "partial" : "ok";
    if (partial) {
        f.retry_after_s = 1;
    }
    f.summary = std::to_string(matches) + " matches in " + std::to_string(files) + " of " +
                std::to_string(scanned) + " " + std::string(language->id()) + " files" +
                (matches >= params.limit ? " (limit reached)" : "") +
                (partial ? " (deadline reached; narrow with paths)" : "");
    if (matches == 0) {
        f.next.push_back("search " + detail::json_args({{"query", render::quote(params.pattern)}}));
    }
    return f;
}

ToolSpec structural_search_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "structural_search",
        .description = "Finds code by shape: a code pattern in the target language where $X "
                       "matches any one node (a repeated name binds equal text) and $$$ any "
                       "run of nodes, e.g. `fetch($URL, $$$)`. Returns each match's line, its "
                       "enclosing symbol handle and the metavariable bindings, plus the "
                       "tree-sitter query the pattern became. rules keeps only the matches "
                       "inside / having / not inside / not having a match of another pattern.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("pattern":{"type":"string","maxLength":4000},)j"
            R"j("lang":{"type":"string","description":"Language id or alias: typescript, tsx, python, go, rust, cpp ..."},)j"
            R"j("paths":{"type":"array","items":{"type":"string"},"maxItems":50,"description":"Path prefixes to search"},)j"
            R"j("limit":{"type":"integer","minimum":1,"maximum":500},)j"
            R"j("rules":{"type":"object","description":"Keep a match only when every rule holds. Each rule is a pattern with its own metavariables","properties":{)j"
            R"j("inside":{"type":"string","description":"The match lies within a match of this pattern"},)j"
            R"j("has":{"type":"string","description":"A match of this pattern lies within the match"},)j"
            R"j("not":{"type":"object","description":"The same two, negated","properties":{"inside":{"type":"string"},"has":{"type":"string"}},"additionalProperties":false}},)j"
            R"j("additionalProperties":false},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["pattern","lang"],"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "structural_search",
                                        {"pattern", "lang", "paths", "limit", "rules"});
                    StructuralParams p;
                    p.pattern = args.require_string("pattern", 4000);
                    p.lang = args.require_string("lang", 64);
                    p.paths = args.strings("paths", 50, 4096);
                    p.limit = static_cast<std::size_t>(args.integer("limit", 1, 500).value_or(50));
                    if (const auto rules = args.object("rules", {"inside", "has", "not"})) {
                        p.rules.inside = rules->string("inside", 4000).value_or("");
                        p.rules.has = rules->string("has", 4000).value_or("");
                        if (const auto no = rules->object("not", {"inside", "has"})) {
                            p.rules.not_inside = no->string("inside", 4000).value_or("");
                            p.rules.not_has = no->string("has", 4000).value_or("");
                        }
                        if (p.rules.empty()) {
                            args.fail("'rules' names no rule",
                                      "pass inside, has, or not: {inside, has}; or drop 'rules'");
                        }
                    }
                    return structural_search(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
