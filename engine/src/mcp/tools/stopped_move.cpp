#include "mcp/tools/stopped_move.hpp"

#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/carried_files.hpp"
#include "mcp/tools/write_plan.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <system_error>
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
std::string end_declarations(const ToolEnv& env, const fs::path& old, const fs::path& now) {
    const auto text = [&](const fs::path& path) {
        return workspace::read_text_beneath(env.root, path.lexically_relative(env.root));
    };
    const edit::FileMove rest{old, now, text(old), text(now)};
    if (!rest.before || !rest.after) {
        return core::path_beneath(env.root, rest.before ? now : old) + " is not there";
    }
    const auto done = edit::move_files(env.root, {&rest, 1}, {});
    if (!done.blocked.empty()) {
        return done.blocked.front().problem;
    }
    if (!done.left.empty()) {
        return core::path_beneath(env.root, done.left.front().path) + ": " + done.left.front().why;
    }
    return {};
}

} // namespace

std::optional<render::Frame> end_stopped_call(const ToolEnv& env, const std::string& from,
                                              const std::string& to) {
    std::vector<fs::path> back;
    std::vector<fs::path> pending;
    const auto end = [&](const std::string& old, const std::string& now) {
        auto resumed = edit::finish_move(env.root, env.root / core::path_from_utf8(old),
                                         env.root / core::path_from_utf8(now));
        std::ranges::move(resumed.back, std::back_inserter(back));
        std::ranges::move(resumed.pending, std::back_inserter(pending));
        return resumed.finished;
    };
    const auto finished = end(from, to);
    const auto beside = edit::declarations_of(from);
    const auto now = edit::declarations_of(to);
    const bool two = !beside.empty() && !now.empty();
    if (two) {
        // The declaration receipt can report pending cleanup, but cannot prove the script moved.
        end(beside, now);
    }
    if (!pending.empty()) {
        auto f = back.empty() ? render::Frame{} : put_back(env, back);
        f.status = "error";
        f.summary = from + " → " + to + ": recovery cleanup is incomplete";
        f.body += first_of(pending.size(), [&](std::size_t i) {
            return "- " + core::path_beneath(env.root, pending[i]) + "\n";
        });
        f.body += "retry: check the retained paths, settle, then make the same call\n";
        if (back.empty()) {
            f.next.push_back({"settle", {}});
        }
        return f;
    }
    if (!back.empty()) {
        return put_back(env, back);
    }
    // The declarations go before the script, so with them alone on their way that was at its old
    // place still. If it is not, somebody else took it, and what is at the new one may be anything.
    if (finished == 0 ||
        kind_on_disk(env.root / core::path_from_utf8(from)) != fs::file_type::not_found ||
        kind_on_disk(env.root / core::path_from_utf8(to)) == fs::file_type::not_found) {
        return std::nullopt;
    }
    render::Frame f;
    f.next.push_back({"settle", {}});
    const auto old = env.root / core::path_from_utf8(beside);
    if (two && kind_on_disk(old) != fs::file_type::not_found) {
        const auto left = end_declarations(env, old, env.root / core::path_from_utf8(now));
        if (!left.empty()) {
            f.status = "error";
            f.summary = from + " → " + to + ": a call that was stopped had moved it, but " +
                        beside + ", its declarations, is still there: " + left;
            f.body = "cause: " + left + "\nfix: see to that and settle, then move " + beside +
                     " to " + now +
                     " by itself: the script is at its new place, so the same call finds none\n";
            return f;
        }
    }
    f.status = "applied";
    f.summary = from + " → " + to +
                ": a call that was stopped had moved it, and the old one is gone now; 0 edits in "
                "0 files";
    return f;
}

std::optional<render::Frame> end_stopped_writes(const ToolEnv& env, const std::string& tool,
                                                const std::string& target) {
    const auto stopped = edit::put_back_stopped(env.root, [&env] { return env.deadline.passed(); });
    if (stopped.back.empty() && stopped.stuck.empty()) {
        return std::nullopt;
    }
    WriteRequest request;
    request.tool = tool;
    request.target = target;
    request.apply = true;
    audit(env, request,
          "refused_stopped back=" + std::to_string(stopped.back.size()) +
              " stuck=" + std::to_string(stopped.stuck.size()));
    if (stopped.stuck.empty()) {
        return put_back(env, stopped.back);
    }
    const auto& staging = stopped.stuck.front();
    const auto place = edit::out_of_its_place(staging);
    return move_refused(
        (place ? core::path_beneath(env.root, *place) : "a file") +
            " is out of its place: a call " +
            (edit::is_made_elsewhere(staging) ? "in another container" : "that was stopped") +
            " has it in " + core::path_beneath(env.root, staging) + "/",
        "see that no call is at work there, move it back by hand and settle, then make the same "
        "call");
}

void LeftStagings::add(std::string_view path) {
    found_.insert(env_.root / core::path_from_utf8(path));
}

void LeftStagings::look_beside(std::string_view path) {
    const auto at = env_.root / core::path_from_utf8(path);
    for (const auto& dir : {at.parent_path(), at}) {
        std::error_code ec; // nothing to be seen is nothing to tell
        for (fs::directory_iterator each(dir, ec), end; !ec && each != end; each.increment(ec)) {
            if (edit::is_staging(each->path().filename())) {
                found_.insert(each->path());
            }
        }
    }
}

std::optional<render::Frame> LeftStagings::refusal_of(std::string_view path) const {
    const auto at = env_.root / core::path_from_utf8(path);
    const auto it = std::ranges::find_if(
        found_, [&](const fs::path& each) { return edit::out_of_its_place(each) == at; });
    if (it == found_.end()) {
        return std::nullopt;
    }
    const auto name = std::string(path);
    const auto aside = core::path_beneath(env_.root, *it) + "/";
    if (edit::is_made_elsewhere(*it)) {
        return move_refused(name + " is out of its place: a call in another container has it in " +
                                aside + ", and whether that is at work is not seen from here",
                            "if none is, move it back by hand and settle, then make the same call");
    }
    return move_refused(name + " is out of its place: a call that was stopped has it in " + aside,
                        "the same call with apply goes on from there, or puts it back");
}

void LeftStagings::tell(render::Frame& f) const {
    const std::vector<fs::path> all(found_.begin(), found_.end());
    const auto left = f.status == "applied" ? edit::clear_stopped(env_.root, all)
                                            : edit::left_by_stopped(env_.root, all);
    if (left.empty()) {
        return;
    }
    const auto lines = first_of(left.size(), [&](std::size_t i) {
        const auto place = edit::out_of_its_place(left[i]);
        return "- " + core::path_beneath(env_.root, left[i]) + "/" +
               (place ? "  the file of it belongs to " + core::path_beneath(env_.root, *place)
                      : "") +
               (edit::is_made_elsewhere(left[i]) ? "  made in another container, or before this "
                                                   "one was started again: see that no call is at "
                                                   "work there"
                                                 : "") +
               "\n";
    });
    // Right behind what is to be done, or first: a long answer is cut at its end.
    const auto fix = f.body.starts_with("fix: ") ? 0 : f.body.find("\nfix: ");
    const auto at = fix == std::string::npos ? 0 : f.body.find('\n', fix + 1) + 1;
    f.body.insert(at, "left by a call that was stopped: look what is in it, then remove it (" +
                          std::to_string(left.size()) + "):\n" + lines);
}

} // namespace ulsp::mcp::detail
