// `settle`: wait until the index has caught up with the disk — the agent's
// "my writes are visible now" barrier (docs/engine/filesystem-changes.md).
// Bounded by `timeout_ms`; past it the answer says so with a retry_after.
#include "engine/index/symbol_diff.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"

#include <string>
#include <vector>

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
    Delta d;
    std::vector<std::string> removed;
    for (const auto& file : indexer::changed_files(before, after)) {
        if (!file.after) {
            if (file.before) {
                removed.push_back(before.files()[*file.before]->path + " (removed)");
            }
            continue;
        }
        const indexer::FileRecord& now = *after.files()[*file.after];
        const bool had_errors = file.before && has_errors(*before.files()[*file.before]);
        d.changed.push_back(now.path);
        if (has_errors(now) && !had_errors) {
            d.new_errors.push_back(now.path);
        } else if (!has_errors(now) && had_errors) {
            d.fixed.push_back(now.path);
        }
    }
    d.changed.insert(d.changed.end(), removed.begin(), removed.end());
    return d;
}

} // namespace

ToolSpec settle_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "settle",
        .description =
            "Waits until the index has every change on disk, files written outside an editor too. "
            "Returns the new epoch, the files that changed and which gained or lost parse errors.",
        .arguments = {arg::integer("epoch", 0, INT64_MAX, std::nullopt,
                                   "Answers at once if the index is at it, nothing pending"),
                      arg::integer("timeout_ms", 0, 8000, 5000)},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                const auto timeout = std::chrono::milliseconds{args.integer("timeout_ms")};
                const auto wait = [&](session::WorkspaceHost& host) {
                    return host.settle(request.stop(), timeout);
                };
                return run_tool(ctx, args, request, wait, [&](const ToolEnv& env) {
                    render::Frame f;
                    const auto now = env.snap->status().epoch;
                    if (env.cut_short) {
                        f.summary = "not settled after " + std::to_string(timeout.count()) + " ms";
                        return f;
                    }
                    const auto epoch = args.optional_integer("epoch");
                    if (epoch && env.before && env.before->status().epoch == now &&
                        now >= static_cast<std::uint64_t>(*epoch)) {
                        f.summary = "already at epoch " + std::to_string(now);
                        return f;
                    }
                    const auto d = delta(env.before ? *env.before : *env.snap, *env.snap);
                    f.summary = "epoch " + std::to_string(now) + ", " +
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
