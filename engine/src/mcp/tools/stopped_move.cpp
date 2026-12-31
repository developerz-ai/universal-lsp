#include "mcp/tools/stopped_move.hpp"

#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/carried_files.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

/// Files that a call which was stopped had out of their places are in them again.
render::Frame put_back(const ToolEnv& env, const std::vector<fs::path>& back) {
    render::Frame f;
    f.status = "refused";
    f.summary = "a call that was stopped had " + core::counted(back.size(), "file") +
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

/// The old name of the declarations goes too, whose script is moved: a call that was stopped had
/// both new files in place, and all that names them written, before either old one went. Why it
/// stays; empty: it is gone.
edit::MoveProblem end_declarations(const ToolEnv& env, const fs::path& old, const fs::path& now) {
    const auto text = [&](const fs::path& path) {
        return workspace::read_text_beneath(env.root, path.lexically_relative(env.root));
    };
    const edit::FileMove rest{old, now, text(old), text(now)};
    if (!rest.before || !rest.after) {
        return {core::path_beneath(env.root, rest.before ? now : old) + " is not there",
                "move them by hand"};
    }
    const auto done = edit::move_files(env.root, {&rest, 1}, {});
    if (!done.blocked.empty()) {
        return {done.blocked.front().problem, done.blocked.front().fix};
    }
    if (!done.left.empty()) {
        return {core::path_beneath(env.root, done.left.front().path) + ": " + done.left.front().why,
                "remove the old one when it is not needed any more"};
    }
    return {};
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
    const auto beside = edit::declarations_of(from);
    const auto now = edit::declarations_of(to);
    const bool two = !beside.empty() && !now.empty();
    if (two) {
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
    f.next.push_back({"settle", {}});
    const auto old = env.root / core::path_from_utf8(beside);
    if (two && kind_on_disk(old) != fs::file_type::not_found) {
        const auto left = end_declarations(env, old, env.root / core::path_from_utf8(now));
        if (!left.problem.empty()) {
            f.status = "error";
            f.summary = from + " → " + to + ": a call that was stopped had moved it, but " +
                        beside + ", its declarations, is still there: " + left.problem;
            f.body = "cause: " + left.problem + "\nfix: " + left.fix + "\n";
            return f;
        }
    }
    f.status = "applied";
    f.summary = from + " → " + to +
                ": a call that was stopped had moved it, and the old one is gone now; 0 edits in "
                "0 files";
    return f;
}

} // namespace ulsp::mcp::detail
