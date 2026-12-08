// CLI parity for the MCP read tools that have no older verb: `ulsp explore`,
// `ulsp map`, `ulsp sg`. Same answer functions as the MCP tools (ADR 0012:
// subagents may not inherit MCP; the text must be the same), over the
// session's snapshot, without session memory.
#include "cli/verbs.hpp"
#include "engine/mcp/code_tools.hpp"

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
Answer answer(Session& s, F&& fn) {
    auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const mcp::ToolEnv env{snap, s.root(), mcp::Deadline(s.env().clock, mcp::default_deadline),
                           nullptr, nullptr};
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

} // namespace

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
    if (p.mode != "repo_map" && p.mode != "architecture" && p.mode != "file_tree") {
        throw UsageError("--mode is \"" + p.mode + "\"", "use repo_map, architecture or file_tree");
    }
    p.focus = s.args().positional;
    p.budget_chars = optional_number(s, "--budget");
    return answer(s, [&](const mcp::ToolEnv& env) { return mcp::map(env, p); });
}

Answer verb_sg(Session& s) {
    mcp::StructuralParams p;
    p.pattern = s.args().positional.front();
    p.lang = s.args().value("--lang").value_or("");
    if (p.lang.empty()) {
        throw UsageError("`sg` needs --lang", "pass --lang typescript (or python, go, ...)");
    }
    p.paths.assign(s.args().positional.begin() + 1, s.args().positional.end());
    p.limit = s.args().number("--limit", p.limit);
    return answer(s, [&](const mcp::ToolEnv& env) { return mcp::structural_search(env, p); });
}

} // namespace ulsp::cli
