// `settle`: wait until the index has caught up with the disk — the agent's
// "my writes are visible now" barrier (docs/engine/filesystem-changes.md).
// Bounded by `timeout_ms`; past it the answer says so with a retry_after.
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"

#include <map>

namespace ulsp::mcp {
namespace {

struct Delta {
    std::vector<std::string> changed;
    std::vector<std::string> new_errors;
    std::vector<std::string> fixed;
};

bool has_errors(const indexer::FileRecord& r) {
    return r.extracted && r.extracted->summary().syntax_errors;
}

Delta delta(const indexer::IndexSnapshot& before, const indexer::IndexSnapshot& after) {
    std::map<std::string_view, const indexer::FileRecord*> old;
    for (const auto& r : before.files()) {
        old.emplace(r->path, r.get());
    }
    Delta d;
    for (const auto& r : after.files()) {
        const auto it = old.find(r->path);
        const indexer::FileRecord* prev = it == old.end() ? nullptr : it->second;
        if (prev != nullptr) {
            old.erase(it);
        }
        if (prev != nullptr && prev->content == r->content) {
            continue;
        }
        d.changed.push_back(r->path);
        if (has_errors(*r) && (prev == nullptr || !has_errors(*prev))) {
            d.new_errors.push_back(r->path);
        } else if (!has_errors(*r) && prev != nullptr && has_errors(*prev)) {
            d.fixed.push_back(r->path);
        }
    }
    for (const auto& [path, rec] : old) {
        d.changed.push_back(std::string(path) + " (removed)");
    }
    return d;
}

} // namespace

ToolSpec settle_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "settle",
        .description = "Waits (bounded) until the index reflects every change on disk — "
                       "including files written outside any editor — and returns the new "
                       "epoch, the files that changed and which gained or lost parse errors.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("epoch":{"type":"integer","minimum":0,"description":"Answer at once when the index is already at or past this epoch with nothing pending"},)j"
            R"j("timeout_ms":{"type":"integer","minimum":0,"maximum":8000},)j"
            R"j("projectPath":{"type":"string"}},"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "settle", {"epoch", "timeout_ms"});
                    const auto epoch = args.integer("epoch", 0, INT64_MAX);
                    const auto timeout = std::chrono::milliseconds{
                        args.integer("timeout_ms", 0, 8000).value_or(5000)};
                    render::Frame f;
                    const auto& now = env.snap->status();
                    if (epoch && now.epoch >= static_cast<std::uint64_t>(*epoch) &&
                        now.pending.empty() && now.reconciled) {
                        f.summary = "already at epoch " + std::to_string(now.epoch);
                        return f;
                    }
                    const auto out = env.host->settle(request.stop(), timeout);
                    const auto& after = out.snapshot ? out.snapshot : env.snap;
                    f.freshness = render::freshness(after->status());
                    if (out.timed_out) {
                        f.status = "partial";
                        f.retry_after_s = 1;
                        f.summary =
                            "still integrating after " + std::to_string(timeout.count()) + " ms";
                        f.next.push_back("settle " + detail::json_args({{"timeout_ms", "8000"}}));
                        return f;
                    }
                    const auto d = delta(env.before ? *env.before : *env.snap, *after);
                    f.summary = "epoch " + std::to_string(after->status().epoch) + ", " +
                                std::to_string(d.changed.size()) + " files changed";
                    for (const auto& c : d.changed) {
                        f.body += "changed: " + c + "\n";
                    }
                    for (const auto& c : d.new_errors) {
                        f.body += "parse errors: " + c + "\n";
                    }
                    for (const auto& c : d.fixed) {
                        f.body += "parse errors fixed: " + c + "\n";
                    }
                    return f;
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
