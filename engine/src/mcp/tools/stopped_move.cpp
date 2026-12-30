#include "mcp/tools/stopped_move.hpp"

#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/carried_files.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

/// Old files that a call which was stopped had out of their places are in them again.
render::Frame put_back(const ToolEnv& env, const std::vector<fs::path>& back) {
    render::Frame f;
    f.status = "refused";
    f.summary = "a call that was stopped had " + core::counted(back.size(), "old file") +
                " out of place, now put back; nothing else was written";
    f.body =
        first_of(back.size(),
                 [&](std::size_t i) {
                     return "- " + core::path_to_utf8(back[i].lexically_relative(env.root)) + "\n";
                 }) +
        "fix: settle, then the same call goes on from here\n";
    f.next.push_back({"settle", {}});
    return f;
}

} // namespace

std::optional<render::Frame> end_stopped_call(const ToolEnv& env, const std::string& from,
                                              const std::string& to) {
    std::size_t finished = 0;
    std::vector<fs::path> back;
    const auto end = [&](const std::string& old, const std::string& now) {
        auto resumed = edit::finish_move(env.root, env.root / core::path_from_utf8(old),
                                         env.root / core::path_from_utf8(now));
        finished += resumed.finished;
        std::ranges::move(resumed.back, std::back_inserter(back));
    };
    end(from, to);
    if (const auto beside = edit::declarations_of(from), now = edit::declarations_of(to);
        !beside.empty() && !now.empty()) {
        end(beside, now);
    }
    if (!back.empty()) {
        return put_back(env, back);
    }
    if (finished == 0 ||
        kind_on_disk(env.root / core::path_from_utf8(from)) != fs::file_type::not_found) {
        return std::nullopt;
    }
    render::Frame f;
    f.status = "applied";
    f.summary = from + " → " + to +
                ": a call that was stopped had moved it, and the old one is gone now; 0 edits in "
                "0 files";
    f.next.push_back({"settle", {}});
    return f;
}

} // namespace ulsp::mcp::detail
