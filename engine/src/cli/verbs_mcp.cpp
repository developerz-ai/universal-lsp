// The verbs that print an MCP tool's own answer: `ulsp explore`, `ulsp map`, `ulsp sg`,
// `ulsp trace` and `ulsp changes`. Same answer functions as the tools (ADR 0012: a
// subagent may not inherit MCP), over the session's snapshot, without session memory.
#include "cli/shell_commands.hpp"
#include "cli/verbs.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/mcp/code_tools.hpp"

#include <chrono>
#include <initializer_list>
#include <utility>
#include <vector>

namespace ulsp::cli {
namespace {

std::string joined(const std::vector<std::string>& words, std::size_t from = 0) {
    std::string out;
    for (std::size_t i = from; i < words.size(); ++i) {
        out += (out.empty() ? "" : " ") + words[i];
    }
    return out;
}

/// `fn()`. A pattern, a language or a path the command line gave and that is wrong is the
/// caller's to put right.
template <class F>
render::Frame as_given(F&& fn) {
    try {
        return fn();
    } catch (const indexer::PatternError& e) {
        throw UsageError(e.problem(), e.fix());
    } catch (const indexer::PathScopeError& e) {
        throw UsageError(e.problem(), e.fix());
    } catch (const mcp::BadArgument& e) {
        throw UsageError(e.problem(), e.fix());
    }
}

/// The calls of `frame` as commands. Everything on disk is in an answer with nothing pending:
/// to sync, or to ask the same again, would show no more.
std::vector<std::string> next_commands(const Session& s, render::Frame& frame,
                                       const render::Call& asked, std::size_t pending) {
    if (pending == 0) {
        std::erase(frame.next, render::Call{"settle", {}});
        std::erase(frame.next, asked);
        if (frame.next.empty() && frame.status == "not_found") {
            frame.next.push_back({"status", {}}); // which languages it has, and what it leaves out
        }
    }
    std::vector<std::string> out;
    out.reserve(frame.next.size());
    for (const auto& call : frame.next) {
        out.push_back(shell_command(call, s.args().value("--root")));
    }
    return out;
}

/// `asked`: the question, as a call of the tool that answers it; `about`, what it names.
template <class F>
Answer answer(Session& s, const render::Call& asked, const session::Demand& about, F&& fn) {
    auto snap = s.open_for_question(about).snapshot();
    s.attach_index(*snap);
    const mcp::ToolEnv env{snap,    s.root(), mcp::Deadline(s.env().clock, mcp::default_deadline),
                           nullptr, nullptr,  s.cache_dir()};
    render::Frame frame = as_given([&] { return fn(env); });
    frame.freshness = render::freshness(snap->status());
    const bool found = frame.status != "not_found";
    mcp::mark_behind(frame, snap->status());
    Answer a;
    a.summary = frame.summary;
    a.next = next_commands(s, frame, asked, snap->status().pending);
    a.text = render::render(frame, a.next);
    a.exit = found ? Exit::ok : Exit::verdict_false;
    s.doc().set(s.data(), "text", s.doc().string(a.text));
    return a;
}

/// The question is in the command's operands.
template <class F>
Answer answer(Session& s, const render::Call& asked, F&& fn) {
    return answer(s, asked, s.operands(), std::forward<F>(fn));
}

std::optional<std::size_t> optional_number(const Session& s, std::string_view flag) {
    return s.args().has(flag) ? std::optional(s.args().number(flag)) : std::nullopt;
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

/// A `map` operand as the tool takes it: a path from where the command runs or, for a repo
/// map, a symbol that is no path there.
std::string focus(const Session& s, const indexer::IndexSnapshot& snap, const std::string& given,
                  bool symbols) {
    const std::string path = s.workspace_path(given);
    const auto below = indexer::path_below(s.root(), path);
    const bool symbol =
        symbols && (given.starts_with('#') || (!(below && indexer::has_files(snap, *below)) &&
                                               !indexer::resolve_symbol(snap, given).empty()));
    return symbol ? given : path;
}

} // namespace

Answer verb_explore(Session& s) {
    mcp::ExploreParams p;
    p.query = joined(s.args().positional);
    p.max_files = optional_number(s, "--max-files");
    p.budget_chars = optional_number(s, "--budget");
    return answer(s, {"explore", {{"query", render::quote(p.query)}}},
                  [&](const mcp::ToolEnv& env) { return mcp::explore(env, p); });
}

Answer verb_map(Session& s) {
    mcp::MapParams p;
    p.mode = s.args().text("--mode");
    p.budget_chars = optional_number(s, "--budget");
    return answer(s, {"map", {}}, [&](const mcp::ToolEnv& env) {
        for (const auto& given : s.args().positional) {
            p.focus.push_back(focus(s, *env.snap, given, p.mode == "repo_map"));
        }
        return mcp::map(env, p);
    });
}

Answer verb_sg(Session& s) {
    const auto relational = relational_rules(s);
    if (const auto rules = s.args().value("--rules")) {
        if (!s.args().positional.empty()) {
            throw UsageError("a pattern with --rules", "the rules file has the patterns");
        }
        for (const auto& [flag, values] : s.args().flags) {
            if (flag != "--rules" && flag != "--root" && flag != "--json") {
                throw UsageError(flag + " with --rules",
                                 "a rule has its own lang, pattern and paths, and every match "
                                 "counts: run `ulsp sg --rules <file>`");
            }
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
    for (std::size_t i = 1; i < s.args().positional.size(); ++i) {
        p.paths.push_back(s.workspace_path(s.args().positional[i]));
    }
    p.limit = s.args().number("--limit");
    p.capped = false;
    p.rules = relational;
    if (const auto replacement = s.args().value("--rewrite")) {
        if (s.args().has("--limit")) {
            throw UsageError("--limit with --rewrite",
                             "a rewrite replaces every match; narrow it with paths");
        }
        if (!p.rules.empty()) {
            throw UsageError("--inside / --has / --not-inside / --not-has with --rewrite",
                             "a rewrite replaces every match; narrow it with paths");
        }
        return sg_rewrite(s, p, *replacement);
    }
    if (s.args().has("--dry-run")) {
        throw UsageError("--dry-run without --rewrite", "add --rewrite '<template>'");
    }
    return answer(s, {"structural_search", {}}, [&](const mcp::ToolEnv& env) {
        auto found = mcp::structural_search(env, p);
        s.doc().set(s.data(), "truncated", s.doc().boolean(found.truncated));
        return std::move(found.frame);
    });
}

Answer verb_trace(Session& s) {
    const std::string input = s.args().positional.empty() ? "-" : s.args().positional.front();
    const std::string trace = s.read_input(input);
    return answer(s, {"trace_to_symbols", {}}, {.paths = {}, .query = {}, .trace = trace},
                  [&](const mcp::ToolEnv& env) { return mcp::trace_to_symbols(env, trace); });
}

Answer verb_changes(Session& s) {
    const std::string since = s.args().text("--since");
    const auto baseline = s.open_baseline(since);
    const auto before = baseline->snapshot();
    return answer(s, {"changes_since", {}}, [&](const mcp::ToolEnv& env) {
        return mcp::symbol_changes(env, indexer::symbol_diff(*before, *env.snap), since, {});
    });
}

} // namespace ulsp::cli
