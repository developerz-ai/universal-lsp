// CLI parity for the MCP read tools that have no older verb: `ulsp explore`,
// `ulsp map`, `ulsp sg`, `ulsp trace`, `ulsp changes`, and `ulsp path --k`. Same answer functions
// as the MCP tools (ADR 0012: subagents may not inherit MCP; the text must be the same), over the
// session's snapshot, without session memory.
#include "cli/verbs.hpp"
#include "engine/mcp/code_tools.hpp"

#include <chrono>
#include <initializer_list>
#include <utility>

namespace ulsp::cli {
namespace {

std::string joined(const std::vector<std::string>& words, std::size_t from = 0) {
    std::string out;
    for (std::size_t i = from; i < words.size(); ++i) {
        out += (out.empty() ? "" : " ") + words[i];
    }
    return out;
}

template <class F>
Answer answer(Session& s, F&& fn, std::chrono::milliseconds deadline = mcp::default_deadline) {
    auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const mcp::ToolEnv env{snap,    s.root(), mcp::Deadline(s.env().clock, deadline),
                           nullptr, nullptr,  s.cache_dir()};
    render::Frame frame = fn(env);
    frame.freshness = render::freshness(snap->status());
    Answer a;
    a.summary = frame.summary;
    a.text = render::render(frame);
    a.exit = frame.status == "not_found" ? Exit::verdict_false : Exit::ok;
    s.doc().set(s.data(), "text", s.doc().string(a.text));
    return a;
}

std::optional<std::size_t> optional_number(const Session& s, std::string_view flag) {
    if (!s.args().has(flag)) {
        return std::nullopt;
    }
    return s.args().number(flag, 0);
}

/// `--inside` / `--has` / `--not-inside` / `--not-has`: the MCP tool's `rules`.
indexer::StructuralRuleSpec relational_rules(const Session& s) {
    indexer::StructuralRuleSpec rules;
    for (const auto& [flag, rule] :
         std::initializer_list<std::pair<std::string_view, std::string*>>{
             {"--inside", &rules.inside},
             {"--has", &rules.has},
             {"--not-inside", &rules.not_inside},
             {"--not-has", &rules.not_has}}) {
        if (const auto pattern = s.args().value(flag)) {
            if (pattern->empty()) {
                throw UsageError(std::string(flag) + " is an empty pattern",
                                 "pass a pattern, or drop the flag");
            }
            *rule = *pattern;
        }
    }
    return rules;
}

} // namespace

Answer path_alternatives(Session& s) {
    mcp::PathParams p;
    p.from = s.args().positional[0];
    p.to = s.args().positional[1];
    p.k = s.args().number("--k", p.k);
    if (p.k > mcp::PathParams::max_k) {
        throw UsageError("--k is at most " + std::to_string(mcp::PathParams::max_k) + ", got " +
                             std::to_string(p.k),
                         "name a symbol between the two to see routes through it");
    }
    p.allow_heuristic = s.args().has("--allow-heuristic");
    // Exit 1 is "no path", a proven verdict: the search gets a day, and one
    // that still found nothing by then is neither a 1 nor a 0.
    return answer(
        s,
        [&](const mcp::ToolEnv& env) {
            render::Frame frame = mcp::path(env, p);
            if (frame.status == "partial" && frame.body.empty()) {
                throw VerbFailure(Exit::internal, frame.summary, "name a symbol between the two");
            }
            return frame;
        },
        std::chrono::hours(24));
}

Answer verb_explore(Session& s) {
    mcp::ExploreParams p;
    p.query = joined(s.args().positional);
    p.max_files = optional_number(s, "--max-files");
    p.budget_chars = optional_number(s, "--budget");
    return answer(s, [&](const mcp::ToolEnv& env) { return mcp::explore(env, p); });
}

Answer verb_map(Session& s) {
    mcp::MapParams p;
    p.mode = s.args().value("--mode").value_or("repo_map");
    if (p.mode != "repo_map" && p.mode != "architecture" && p.mode != "file_tree" &&
        p.mode != "unreferenced") {
        throw UsageError("--mode is \"" + p.mode + "\"",
                         "use repo_map, architecture, file_tree or unreferenced");
    }
    p.focus = s.args().positional;
    p.budget_chars = optional_number(s, "--budget");
    return answer(s, [&](const mcp::ToolEnv& env) { return mcp::map(env, p); });
}

Answer verb_sg(Session& s) {
    const auto relational = relational_rules(s);
    if (const auto rules = s.args().value("--rules")) {
        if (!s.args().positional.empty() || s.args().has("--rewrite") || !relational.empty()) {
            throw UsageError("`sg --rules` takes no pattern, no --rewrite and no relational flag",
                             "run `ulsp sg --rules <file>` alone");
        }
        return sg_rules(s, *rules);
    }
    if (s.args().positional.empty()) {
        throw UsageError("`sg` needs a pattern", "run `ulsp sg 'foo($X)' --lang typescript`");
    }
    mcp::StructuralParams p;
    p.pattern = s.args().positional.front();
    p.lang = s.args().value("--lang").value_or("");
    if (p.lang.empty()) {
        throw UsageError("`sg` needs --lang", "pass --lang typescript (or python, go, ...)");
    }
    p.paths.assign(s.args().positional.begin() + 1, s.args().positional.end());
    p.limit = s.args().number("--limit", p.limit);
    p.rules = relational;
    if (const auto replacement = s.args().value("--rewrite")) {
        if (s.args().has("--limit")) {
            throw UsageError("--limit with --rewrite",
                             "a rewrite replaces every match; narrow it with path prefixes");
        }
        if (!p.rules.empty()) {
            throw UsageError("--inside / --has / --not-inside / --not-has with --rewrite",
                             "a rewrite replaces every match; narrow it with path prefixes");
        }
        return sg_rewrite(s, p, *replacement);
    }
    if (s.args().has("--dry-run")) {
        throw UsageError("--dry-run without --rewrite", "add --rewrite '<template>'");
    }
    try {
        return answer(s, [&](const mcp::ToolEnv& env) { return mcp::structural_search(env, p); });
    } catch (const indexer::PatternError& e) {
        throw UsageError(e.problem(), e.fix());
    } catch (const mcp::BadArgument& e) { // an unknown --lang
        throw UsageError(e.problem(), e.fix());
    }
}

Answer verb_trace(Session& s) {
    const std::string input = s.args().positional.empty() ? "-" : s.args().positional.front();
    const std::string trace = s.read_input(input);
    return answer(s, [&](const mcp::ToolEnv& env) { return mcp::trace_to_symbols(env, trace); });
}

Answer verb_changes(Session& s) {
    const auto since = s.args().value("--since");
    if (!since) {
        throw UsageError("`changes` needs --since <dir>",
                         "take a baseline first: `ulsp index snapshot <dir>`");
    }
    const auto baseline = s.open_baseline(*since);
    const auto before = baseline->snapshot();
    return answer(s, [&](const mcp::ToolEnv& env) {
        return mcp::symbol_changes(env, indexer::symbol_diff(*before, *env.snap), *since, {});
    });
}

} // namespace ulsp::cli
