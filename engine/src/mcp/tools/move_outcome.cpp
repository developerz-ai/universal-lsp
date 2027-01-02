#include "mcp/tools/move_outcome.hpp"

#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "mcp/tools/bounded_lists.hpp"

#include <algorithm>
#include <cstddef>
#include <system_error>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

std::string listed(const std::string& what, std::size_t count, const auto& line) {
    return count == 0 ? std::string{}
                      : what + " (" + std::to_string(count) + "):\n" +
                            first_of(count, [&](std::size_t i) { return "- " + line(i) + "\n"; });
}

/// The old names that could not go; of a move that was not made, the new ones.
void say_what_stays(render::Frame& f, const fs::path& root, const edit::MoveOutcome& done) {
    if (!done.left.empty()) {
        if (f.status == "applied") {
            f.status = "error";
        }
        f.body +=
            "retry: check the retained paths, close any holder, settle, then retry the move\n";
        f.summary += "; " + core::counted(done.left.size(), "path") + " could not go";
    }
    f.body += listed("still there", done.left.size(), [&](std::size_t i) {
        return core::path_beneath(root, done.left[i].path) + "  " + done.left[i].why;
    });
}

/// Whether nothing is at `path`, nor behind a link that somebody put there.
bool leads_nowhere(const fs::path& path) {
    std::error_code ignored; // then nothing says that it is gone
    const auto there = fs::symlink_status(path, ignored).type();
    return there == fs::file_type::not_found ||
           (there == fs::file_type::symlink && !fs::exists(path, ignored));
}

/// An old file that stays, or came back, though its new one is there, and is another file than
/// that: two that say different things. Not a directory, nor a file that somebody has open on
/// Windows and that has both names till he is done. Nor where the new one is gone by now: the old
/// one is the only one then.
void say_which_are_two(render::Frame& f, const fs::path& root, const edit::MoveOutcome& done,
                       std::span<const edit::FileMove> moves) {
    for (const auto& left : done.left) {
        const auto move = std::ranges::find(moves, left.path, &edit::FileMove::from);
        std::error_code error;
        if (move != moves.end() &&
            fs::symlink_status(move->to, error).type() == fs::file_type::regular &&
            fs::equivalent(move->from, move->to, error)) {
            f.body += "same file by both names: " + core::path_beneath(root, move->from) + " and " +
                      core::path_beneath(root, move->to) + "\n";
        }
    }
    const auto two = std::ranges::find_if(done.left, [&](const edit::MoveOutcome::Left& left) {
        const auto move = std::ranges::find(moves, left.path, &edit::FileMove::from);
        std::error_code ignored; // then nothing says that it is one
        return move != moves.end() && !leads_nowhere(move->to) &&
               !fs::equivalent(move->from, move->to, ignored) && !ignored;
    });
    if (two == done.left.end()) {
        return;
    }
    f.status = "error";
    f.body +=
        "cause: " + core::path_beneath(root, two->path) + " is still there, beside its new " +
        "file: " + two->why +
        "\nfix: take over into the new one what the old one has of its own, and remove the old "
        "one; what imports it is written for the new one\n";
}

/// Whether the new file is gone by now: also where a link to the old one took its place.
bool is_missing(const edit::FileMove& move) {
    std::error_code ignored;
    return leads_nowhere(move.to) || (fs::is_symlink(fs::symlink_status(move.to, ignored)) &&
                                      fs::equivalent(move.from, move.to, ignored));
}

/// An old file that stays, for its new one is gone by now. What imports it is written for the new
/// place, so that is broken until it is there again.
void say_which_is_missing(render::Frame& f, const fs::path& root, const edit::MoveOutcome& done,
                          std::span<const edit::FileMove> moves) {
    for (const auto& left : done.left) {
        const auto move = std::ranges::find(moves, left.path, &edit::FileMove::from);
        if (move == moves.end() || !is_missing(*move)) {
            continue;
        }
        const auto old = core::path_beneath(root, move->from);
        const auto now = core::path_beneath(root, move->to);
        f.status = "error";
        (f.body += "cause: ") += now;
        (f.body += " is gone since this call put it there, and ") += old;
        (f.body += " is the only one there is of it: ") += left.why;
        (f.body += "\nfix: keep ") += old;
        f.body += ", settle, then make the same call for it again; what imports it is written for ";
        (f.body += now) += "\n";
        return;
    }
}

/// Whether the file is at two places, or not where it was to go.
bool is_conflict(const edit::MoveOutcome::Gone& gone) {
    return gone.new_too || !gone.now.empty();
}

void say_who_else(render::Frame& f, const fs::path& root, const edit::MoveOutcome& done,
                  std::span<const edit::FileMove> moves) {
    if (done.gone.empty()) {
        return;
    }
    const auto name = [&](const fs::path& path) { return core::path_beneath(root, path); };
    f.summary += "; somebody else moved or removed " + core::counted(done.gone.size(), "old file") +
                 " meanwhile";
    if (const auto it = std::ranges::find_if(done.gone, is_conflict); it != done.gone.end()) {
        const auto to = name(moves[it->move].to);
        f.status = "error";
        f.body += "cause: another process moved or removed " + name(moves[it->move].from) +
                  " while this call did\nfix: " +
                  (it->now.empty() ? "find it, and put it back at " + to
                                   : "see which place is wanted, and remove the file at the other "
                                     "one, or move it back") +
                  "; what imports it is written for " + to + "\n";
    }
    f.body +=
        listed("moved or removed by somebody else meanwhile", done.gone.size(), [&](std::size_t i) {
            const auto& gone = done.gone[i];
            const auto to = name(moves[gone.move].to);
            return name(moves[gone.move].from) + "  " +
                   (gone.now.empty() ? "" : "it is at " + name(gone.now) + " now, ") +
                   (gone.new_too       ? "not at " + to
                    : gone.now.empty() ? "it is at " + to + "; whether elsewhere too is not known"
                                       : "and at " + to);
        });
}

} // namespace

void say_of_move(render::Frame& f, const fs::path& root, const edit::MoveOutcome& done,
                 std::span<const edit::FileMove> moves) {
    const auto new_path = [&](std::size_t move) {
        return core::path_beneath(root, moves[move].to);
    };
    say_who_else(f, root, done, moves);
    say_which_are_two(f, root, done, moves);
    say_which_is_missing(f, root, done, moves);
    say_what_stays(f, root, done);
    f.body += listed("there before, with the text it was to have, and the old one is gone",
                     done.there.size(), [&](std::size_t i) { return new_path(done.there[i]); });
    f.body += listed(
        "copied, for it is on another file system there, or can have no second name: a process "
        "that has the old one open goes on writing to that",
        done.copied.size(), [&](std::size_t i) { return new_path(done.copied[i]); });
}

render::Frame unfinished_move(const fs::path& root, const std::string& target,
                              const edit::MoveOutcome& done, std::span<const edit::FileMove> moves,
                              std::span<const std::string> paths) {
    render::Frame f;
    if (const auto& failed = done.failed) {
        f.status = "error";
        f.summary = target + ": stopped half way, and " + core::counted(done.stuck.size(), "file") +
                    " could not be put back: " + failed->problem;
        f.body =
            "cause: " + failed->problem + "\nfix: " + failed->fix +
            "\nretry: after the fix, settle, then the same call goes on from here; until then "
            "the old path and the new one are there, and every import finds one of them\n"
            "written, and not put back (" +
            std::to_string(done.stuck.size()) + "), every other file is as it was:\n" +
            first_of(done.stuck.size(), [&](std::size_t i) {
                const auto& each = done.stuck[i];
                return "- " +
                       (each.file < moves.size() ? core::path_beneath(root, moves[each.file].from)
                                                 : paths[each.file - moves.size()]) +
                       "  " + each.problem + "\n";
            });
    } else {
        const bool drifted =
            std::ranges::all_of(done.blocked, &edit::ReplaceOutcome::Problem::drifted);
        const bool undone = done.left.empty(); // else a new file is there, or is out of its place
        f.status = drifted && undone ? "refused" : "error";
        f.summary =
            target +
            (undone ? ": nothing was written: " : ": not made, and not all of it is undone: ") +
            done.blocked.front().problem;
        f.body = first_of(done.blocked.size(), [&](std::size_t i) {
            return "cause: " + done.blocked[i].problem + "\nfix: " + done.blocked[i].fix + "\n";
        });
        f.body += std::string("retry: after the fix, ") + (undone ? "" : "settle, then the ") +
                  "same call\n";
    }
    say_what_stays(f, root, done);
    f.next.push_back({"settle", {}});
    return f;
}

} // namespace ulsp::mcp::detail
