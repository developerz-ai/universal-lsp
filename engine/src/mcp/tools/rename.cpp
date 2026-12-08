// `rename` (write): renames a symbol at its definition and at every
// reference the resolver proved points at it. A reference it only guessed
// (a candidate edge, a heuristic receiver, a caller that also uses another
// symbol of the same name) makes the rename refuse, listing those sites —
// unless `include_candidates` says to rename them too (GitNexus's rule:
// never silently rename what cannot be proven).
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/write_plan.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace ulsp::mcp {
namespace {

using analysis::extract::kNone;
using analysis::extract::RefContext;

struct RenameParams {
    std::string spec;
    std::string new_name;
    bool apply = false;
    bool include_candidates = false;
};

bool identifier(std::string_view s) {
    if (s.empty() || (std::isdigit(static_cast<unsigned char>(s.front())) != 0)) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalnum(u) != 0 || c == '_' || c == '$' || u >= 0x80U;
    });
}

struct Site {
    std::uint32_t file = 0;
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    bool certain = true;
    std::uint32_t source = 0; // the referencing node, for the candidate list
};

/// References named `name` inside `source` (a definition, or a file's top level).
void sites_in(const indexer::IndexSnapshot& snap, std::uint32_t source, std::string_view name,
              bool certain, std::vector<Site>& out) {
    const auto& ref = snap.graph().ref(source);
    const auto& facts = snap.files()[ref.file]->extracted->facts;
    const std::uint32_t scope = ref.row == indexer::kNoIndex ? kNone : snap.row_def(ref.row);
    for (std::size_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.str(facts.refs.name[i]) != name ||
            (facts.refs.enclosing[i] != scope && facts.refs.context[i] != RefContext::import)) {
            continue;
        }
        const auto span = facts.refs.range[i].bytes;
        out.push_back({ref.file, span.begin, span.end, certain, source});
    }
}

render::Frame rename(const ToolEnv& env, const RenameParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    const auto row = detail::one_symbol(snap, p.spec, "rename", f, true);
    if (!row) {
        return f;
    }
    const auto& t = snap.symbols();
    const std::string old_name(t.name(*row));
    if (!identifier(p.new_name) || p.new_name == old_name) {
        throw BadArgument("rename", "new_name \"" + p.new_name + "\" is not a new identifier",
                          "pass a valid identifier different from \"" + old_name + "\"");
    }
    const auto node = snap.row_node(*row);
    const auto file = snap.row_file(*row);
    const auto& facts = snap.files()[file]->extracted->facts;
    const auto name_span = facts.defs.name_range[snap.row_def(*row)].bytes;
    std::vector<Site> sites{{file, name_span.begin, name_span.end, true, node}};
    std::set<std::uint32_t> sources;
    for (const auto& e : snap.graph().in(node)) {
        if (!detail::dependency(e.kind) || !sources.insert(e.node).second) {
            continue;
        }
        // A source that also reaches another symbol of this name cannot say which one a site means.
        std::size_t same_name_targets = 0;
        for (const auto& o : snap.graph().out(e.node)) {
            const auto& oref = snap.graph().ref(o.node);
            same_name_targets +=
                oref.row != indexer::kNoIndex && t.name(oref.row) == old_name && o.node != node
                    ? 1U
                    : 0U;
        }
        const bool certain = detail::provenance(e).empty() && same_name_targets == 0;
        sites_in(snap, e.node, old_name, certain, sites);
    }
    std::sort(sites.begin(), sites.end(), [](const Site& a, const Site& b) {
        return std::tie(a.file, a.begin) < std::tie(b.file, b.begin);
    });
    sites.erase(std::unique(sites.begin(), sites.end(),
                            [](const Site& a, const Site& b) {
                                return a.file == b.file && a.begin == b.begin;
                            }),
                sites.end());
    std::vector<Site> candidates;
    for (const auto& s : sites) {
        if (!s.certain) {
            candidates.push_back(s);
        }
    }
    const auto v = indexer::view(snap, node);
    const std::string target = old_name + " → " + p.new_name + " " +
                               indexer::symbol_handle(snap, *row) + " (" + v.path + ":" +
                               std::to_string(v.line) + ")";
    if (!candidates.empty() && !p.include_candidates) {
        f.status = "refused";
        f.summary = target + ": " + std::to_string(candidates.size()) +
                    " references are not proven to mean this symbol; nothing was written";
        f.body = "certain sites: " + std::to_string(sites.size() - candidates.size()) +
                 "\ncandidate sites (would need include_candidates:true):\n";
        for (const auto& c : candidates) {
            const auto src = render::SourceFile::read(env.root, *snap.files()[c.file]);
            const std::string_view before =
                std::string_view(src.text())
                    .substr(0, std::min<std::size_t>(c.begin, src.text().size()));
            const auto line =
                static_cast<std::uint32_t>(std::count(before.begin(), before.end(), '\n') + 1);
            f.body += "- " + snap.files()[c.file]->path + ":" + std::to_string(line) + "  in " +
                      detail::node_line(snap, c.source) + "\n";
        }
        f.next.push_back(
            "rename " +
            detail::json_args({{"handle", render::quote(indexer::symbol_handle(snap, *row))},
                               {"new_name", render::quote(p.new_name)},
                               {"include_candidates", "true"}}));
        if (env.host != nullptr) {
            env.host->audit(
                "tool=rename target=" + target + " apply=" + (p.apply ? "true" : "false") +
                " result=refused_candidates candidates=" + std::to_string(candidates.size()));
        }
        return f;
    }
    std::map<std::uint32_t, detail::FilePlan> plans;
    for (const auto& s : sites) {
        auto& plan = plans[s.file];
        if (plan.edits.empty()) {
            const auto text = detail::fresh_text(env, s.file, f);
            if (!text) {
                return f;
            }
            plan.file = s.file;
            plan.before = *text;
        }
        if (std::string_view(plan.before).substr(s.begin, s.end - s.begin) == old_name) {
            plan.edits.push_back({s.begin, s.end, p.new_name});
        }
    }
    detail::WriteRequest request;
    request.tool = "rename";
    request.target = target;
    for (auto& [idx, plan] : plans) {
        if (!plan.edits.empty()) {
            request.files.push_back(std::move(plan));
        }
    }
    request.apply = p.apply;
    request.apply_call =
        "rename " +
        detail::json_args({{"handle", render::quote(indexer::symbol_handle(snap, *row))},
                           {"new_name", render::quote(p.new_name)},
                           {"include_candidates", p.include_candidates ? "true" : "false"},
                           {"apply", "true"}});
    return detail::commit(env, request);
}

} // namespace

ToolSpec rename_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "rename",
        .description =
            "Renames a symbol (by #handle) at its definition and every reference the index "
            "proved points at it. When some references are only candidates, it refuses and "
            "lists them; include_candidates:true renames those too. Without apply:true it "
            "returns the diff and writes nothing; an edit adding parse errors is refused.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("handle":{"type":"string"},)j"
            R"j("new_name":{"type":"string","maxLength":256},)j"
            R"j("include_candidates":{"type":"boolean","description":"Also rename unproven references (default false)"},)j"
            R"j("apply":{"type":"boolean","description":"Write the change (default false: preview only)"},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["handle","new_name"],"additionalProperties":false})j",
        .read_only = false,
        .destructive = true,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "rename",
                                        {"handle", "new_name", "include_candidates", "apply"});
                    RenameParams p;
                    p.spec = args.require_string("handle", 1000);
                    p.new_name = args.require_string("new_name", 256);
                    p.include_candidates = args.boolean("include_candidates", false);
                    p.apply = args.boolean("apply", false);
                    return rename(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
