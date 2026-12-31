#include "mcp/tools/refuse_unseen.hpp"

#include "index/mutation_safety.hpp"
#include "mcp/tools/common.hpp"

namespace ulsp::mcp::detail {

std::optional<render::Frame> refuse_unseen(const ToolEnv& env, const WriteRequest& request,
                                           std::span<const std::uint32_t> family,
                                           std::optional<std::string_view> new_name) {
    const auto scan = name_scan_to_write(env, 0);
    const auto blocker = indexer::mutation_blocker(*env.snap, family, new_name, scan);
    if (!blocker) {
        return std::nullopt;
    }
    render::Frame f;
    f.status = "refused";
    f.summary = request.target + ": " + blocker->message() + "; nothing was written";
    f.body =
        env.deadline.passed()
            ? "fix: ask again: the search for it took all the time of this answer\n"
            : "fix: neither keep nor allow_heuristic passes this: edit the definition by hand, "
              "together with what goes by its name there\n";
    audit(env, request, "refused_unseen at=" + blocker->path);
    return f;
}

} // namespace ulsp::mcp::detail
