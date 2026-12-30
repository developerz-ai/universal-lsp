#include "mcp/tools/rename_path.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/carried_files.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/move_notes.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t mentions_shown = 20;

std::string below_root(const ToolEnv& env, const fs::path& path) {
    return core::path_to_utf8(path.lexically_relative(env.root));
}

/// Old files that a call which was stopped had out of their places are in them again.
render::Frame put_back(const ToolEnv& env, const std::vector<fs::path>& back) {
    render::Frame f;
    f.status = "refused";
    f.summary = "a call that was stopped had " + core::counted(back.size(), "old file") +
                " out of place, now put back; nothing else was written";
    f.body = first_of(back.size(),
                      [&](std::size_t i) { return "- " + below_root(env, back[i]) + "\n"; }) +
             "fix: settle, then the same call goes on from here\n";
    f.next.push_back({"settle", {}});
    return f;
}

/// Ends what a call that was stopped had begun: its old files that were out of their places go, or
/// are put back. The answer, if that is all there is to do or something has to be indexed first.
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

/// How the index has the directory `path`, where the disk takes this spelling for it; else empty.
std::string other_spelling(const indexer::IndexSnapshot& snap, std::string_view path) {
    const auto low = [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    std::string found;
    for (const auto& file : snap.files()) {
        const std::string_view its = file->path;
        if (its.size() <= path.size() || its[path.size()] != '/') {
            continue;
        }
        const auto dir = its.substr(0, path.size());
        if (dir == path) {
            return {};
        }
        if (std::ranges::equal(dir, path, {}, low, low)) {
            found = dir;
        }
    }
    return found;
}

class PathMove {
public:
    PathMove(const ToolEnv& env, const PathRename& asked, std::string from, std::string to)
        : env_(env), snap_(*env.snap), asked_(asked), move_{std::move(from), std::move(to)} {
        request_.tool = "rename";
        request_.target = move_.from + " → " + move_.to;
        request_.apply = asked.apply;
        request_.again = env.call.without("apply");
    }

    render::Frame run() {
        render::Frame f;
        if (asked_.apply) {
            if (auto ended = end_stopped_call(env_, move_.from, move_.to)) {
                audit(env_, request_, ended->status);
                return std::move(*ended);
            }
        }
        auto carried = carried_files(env_, move_, f);
        if (carried) {
            carried_ = std::move(*carried);
        }
        if (!carried || !plan(f)) {
            audit(env_, request_, f.status);
            return f;
        }
        const auto pending = snap_.status().pending;
        std::vector<const edit::OpenImport*> open;
        for (const auto& each : plan_.open) {
            if (!asked_.keep.covers(snap_.files()[each.file]->path, each.line)) {
                open.push_back(&each);
            }
        }
        std::string why =
            plan_.unread != 0
                ? core::counted(plan_.unread, "file") + " not read in the time there is"
            : !open.empty() ? core::counted(open.size(), "import") + " cannot be followed"
            : pending != 0  ? core::counted(pending, "file") + " not indexed yet"
                            : std::string{};
        const auto notes = move_notes(snap_, plan_, open);
        if (!why.empty() && asked_.apply) {
            f.status = "refused";
            f.summary = request_.target + ": " + why + "; nothing was written";
            f.body = notes;
            offer(f, open);
            audit(env_, request_, "refused open=" + std::to_string(open.size()));
            return f;
        }
        if (!write(f, notes)) {
            return f;
        }
        if (!why.empty()) {
            f.summary += "; " + why + ", so apply is refused";
            f.next.clear();
            offer(f, open);
        }
        return f;
    }

private:
    fs::path on_disk(std::string_view path) const { return env_.root / core::path_from_utf8(path); }

    bool plan(render::Frame& f) {
        edit::MoveRequest request{
            .moves = carried_.moves, .beside = {}, .mentions = mentions_shown};
        for (const auto& each : carried_.files) {
            if (each.file == indexer::kNoIndex) {
                request.beside.push_back(each.from);
            }
        }
        const edit::MoveSources sources{
            .facts = [&](std::uint32_t file) -> const analysis::extract::FileFacts& {
                return snap_.files()[file]->extracted->surface();
            },
            .text = [&](std::uint32_t file) { return fresh_text(env_, file, f); },
            .expired = [&] { return env_.deadline.passed(); },
            .enough_told = half_the_time(env_)};
        plan_ = edit::plan_move(snap_, env_.root, request, sources);
        if (plan_.drifted) {
            return false; // `f` says so
        }
        if (plan_.refusal) {
            f = move_refused(plan_.refusal->problem, plan_.refusal->fix);
            return false;
        }
        return true;
    }

    /// What gets past a refusal.
    void offer(render::Frame& f, const std::vector<const edit::OpenImport*>& open) const {
        constexpr std::size_t few = 12;
        if (snap_.status().pending != 0) {
            f.next.push_back({"settle", {}});
        }
        if (!open.empty() && open.size() <= few) {
            std::vector<std::string> places;
            places.reserve(open.size());
            for (const auto* each : open) {
                places.push_back(place_of(snap_, *each));
            }
            f.next.push_back(request_.again.with("keep", asked_.keep.json(places)));
        }
    }

    /// Shows the diff, or writes it. False: nothing was, and `f` says why.
    bool write(render::Frame& f, const std::string& notes) {
        std::map<std::uint32_t, const edit::ImportEdits*> edited;
        for (const auto& each : plan_.files) {
            edited.emplace(each.file, &each);
        }
        constexpr std::size_t least = 4000;
        std::vector<std::string> named;
        named.reserve(edited.size());
        for (const auto& [file, its] : edited) {
            named.push_back(snap_.files()[file]->path);
        }
        const auto taken_up = notes.size() + room_for_names(named);
        const auto room = room_beside(f, request_.again);
        BoundedDiff diff(std::max(least, room > taken_up ? room - taken_up : 0));
        std::vector<edit::FileMove> moves; // held for a write alone: a directory is up to 64 MiB
        std::size_t edits = 0;
        const auto text_after = [&](std::uint32_t file,
                                    const edit::ImportEdits& its) -> std::optional<std::string> {
            const FilePlan of_file{file, its.text, its.edits};
            auto after = edit::apply_edits(its.text, its.edits);
            edits += its.edits.size();
            return refuses(env_, request_, of_file, after, f) ? std::nullopt
                                                              : std::optional(std::move(after));
        };
        for (const auto& each : carried_.files) {
            const auto to = edit::path_after(carried_.moves, each.from);
            const auto its = edited.find(each.file);
            edit::FileMove move{on_disk(each.from), on_disk(to), {}, std::nullopt};
            if (its != edited.end()) {
                move.before = its->second->text;
                move.after = text_after(each.file, *its->second);
                if (!move.after) {
                    return false;
                }
                auto shown = edit::unified_diff(each.from, move.before, its->second->edits);
                const auto old_name = "+++ b/" + each.from + "\n";
                if (const auto at = shown.find(old_name); at != std::string::npos) {
                    shown.replace(at, old_name.size(), "+++ b/" + to + "\n");
                }
                diff.add(to, core::visible(shown), its->second->edits.size());
                edited.erase(its);
            } else {
                auto text = each.file == indexer::kNoIndex ? raw_text(each.from, f)
                                                           : fresh_text(env_, each.file, f);
                if (!text) {
                    return false;
                }
                move.before = std::move(*text);
            }
            if (const auto way = edit::in_the_way(env_.root, move)) {
                f = move_refused(way->problem, way->fix);
                audit(env_, request_, "refused");
                return false;
            }
            if (asked_.apply) {
                moves.push_back(std::move(move));
            }
        }
        std::vector<edit::Replacement> replacements;
        std::vector<std::string> paths;
        for (const auto& [file, its] : edited) {
            const auto& path = snap_.files()[file]->path;
            auto after = text_after(file, *its);
            if (!after) {
                return false;
            }
            diff.add(path, core::visible(edit::unified_diff(path, its->text, its->edits)),
                     its->edits.size());
            if (asked_.apply) {
                replacements.push_back({on_disk(path), its->text, std::move(*after)});
            }
            paths.push_back(path);
        }
        const auto what = core::counted(carried_.files.size(), "file") + " moved, " +
                          core::counted(edits, "edit") + " in " +
                          core::counted(plan_.files.size(), "file");
        const auto look = to_look_at(plan_);
        if (!asked_.apply) {
            f.status = "preview";
            f.summary = request_.target + ": " + what + " planned; nothing written";
            offer_apply(f, request_.again);
        } else {
            const auto done = edit::move_files(env_.root, moves, replacements, carried_.directories,
                                               request_.fault);
            if (!done.moved || done.failed) {
                f = unfinished(done, paths, moves.size());
                audit(env_, request_,
                      f.status + " written=" + std::to_string(done.written) + "/" +
                          std::to_string(paths.size()));
                return false;
            }
            f.status = "applied";
            f.summary = request_.target + ": " + what;
            if (!done.left.empty()) {
                f.summary += "; " + core::counted(done.left.size(), "path") + " could not go";
                f.body += "still there (" + std::to_string(done.left.size()) + "):\n" +
                          first_of(done.left.size(), [&](std::size_t i) {
                              return "- " + below_root(env_, done.left[i].path) + "  " +
                                     done.left[i].why + "\n";
                          });
            }
            f.next.push_back({"settle", {}});
        }
        if (look != 0) {
            f.summary += "; " + core::counted(look, "place") + " to look at, listed last";
        }
        f.body += moved() + diff.text() + (notes.empty() ? "" : "\n" + notes);
        audit(env_, request_, f.status + " " + what);
        return true;
    }

    /// A directory by its own name: where each file of it goes follows from that.
    std::string moved() const {
        const bool one = snap_.file_index(move_.from).has_value();
        const std::string_view end = one ? "\n" : "/\n";
        std::string out = "rename from " + move_.from;
        out += end;
        out += "rename to " + move_.to;
        out += end;
        if (!one) {
            const auto loose = static_cast<std::size_t>(
                std::ranges::count(carried_.files, indexer::kNoIndex, &Carried::file));
            out += core::counted(carried_.files.size(), "file") + " in it" +
                   (loose == 0 ? "" : ", " + std::to_string(loose) + " of them not indexed") + "\n";
        } else if (carried_.moves.size() > 1) {
            out += "with it, as its declarations: " + carried_.moves.back().from + "\n";
        }
        return out;
    }

    std::optional<std::string> raw_text(const std::string& path, render::Frame& f) const {
        auto text = workspace::read_text_beneath(env_.root, core::path_from_utf8(path));
        if (!text) {
            f = move_refused(path + " is gone from disk", "ask again");
        }
        return text;
    }

    /// An apply that did not get to its end, with what was and what was not done.
    render::Frame unfinished(const edit::MoveOutcome& done, const std::vector<std::string>& paths,
                             std::size_t moves) const {
        render::Frame f;
        if (const auto& failed = done.failed) {
            f.status = "error";
            f.summary = request_.target + ": the new " + (moves == 1 ? "file is" : "files are") +
                        " there, and " + std::to_string(done.written) + " of " +
                        core::counted(paths.size(), "file") +
                        " that import it written, then: " + failed->problem;
            f.body = "cause: " + failed->problem + "\nfix: " + failed->fix +
                     "\nretry: settle, then the same call goes on from here; until then the old "
                     "path is there too, and every import finds one of them\n";
            f.body += "not written (" + std::to_string(paths.size() - done.written) + "):\n" +
                      first_of(paths.size() - done.written, [&](std::size_t i) {
                          return "- " + paths[done.written + i] + "\n";
                      });
        } else {
            const bool drifted =
                std::ranges::all_of(done.blocked, &edit::ReplaceOutcome::Problem::drifted);
            f.status = drifted ? "refused" : "error";
            f.summary = request_.target + ": nothing was written: " + done.blocked.front().problem;
            f.body = first_of(done.blocked.size(), [&](std::size_t i) {
                return "cause: " + done.blocked[i].problem + "\nfix: " + done.blocked[i].fix + "\n";
            });
            f.body += "retry: after the fix, same call\n";
        }
        f.next.push_back({"settle", {}});
        return f;
    }

    const ToolEnv& env_;
    const indexer::IndexSnapshot& snap_;
    const PathRename& asked_;
    edit::PathMove move_;
    WriteRequest request_;
    CarriedFiles carried_;
    edit::MovePlan plan_;
};

} // namespace

std::optional<render::Frame> rename_path(const ToolEnv& env, const PathRename& asked) {
    if (asked.from.starts_with('#')) {
        return std::nullopt;
    }
    const auto& snap = *env.snap;
    const auto from = indexer::path_below(env.root, asked.from);
    const bool slashed = asked.to.find('/') != std::string::npos;
    const bool file = from && snap.file_index(*from).has_value();
    // A symbol can be called what a directory of the root is: a path says that it is one.
    const bool directory =
        from && !file && (slashed || asked.from.find('/') != std::string::npos) &&
        kind_on_disk(env.root / core::path_from_utf8(*from)) == fs::file_type::directory;
    if (!file && !directory) {
        if (!slashed) {
            return std::nullopt;
        }
        if (!from) {
            return move_refused("\"" + asked.from + "\" lies outside the workspace",
                                "name a file or a directory of it");
        }
        const auto old = env.root / core::path_from_utf8(*from);
        const auto to = indexer::path_below(env.root, asked.to);
        if (asked.apply && to) {
            const auto now =
                *to + (asked.to.ends_with('/') ? "/" + std::string(last_name(*from)) : "");
            if (auto ended = end_stopped_call(env, *from, now)) {
                return ended;
            }
        }
        const bool there = kind_on_disk(old) != fs::file_type::not_found;
        auto f = move_refused("\"" + asked.from + "\" is " +
                                  (there ? "not indexed, so what imports it is not known"
                                         : "no file or directory of the workspace"),
                              there ? "settle if it is new; else `git mv` it"
                                    : "write the path from the workspace's root (`map` with mode "
                                      "file_tree lists them)");
        if (there) {
            f.next.push_back({"settle", {}});
        } else {
            f.status = "not_found";
        }
        return f;
    }
    if (const auto called = directory ? other_spelling(snap, *from) : std::string{};
        !called.empty()) {
        return move_refused("\"" + *from + "\" is called " + called, "write it so");
    }
    auto to = indexer::path_below(env.root, asked.to);
    if (!to || from->empty()) {
        return move_refused("\"" + (to ? asked.from : asked.to) + "\" " +
                                (to ? "is the workspace itself" : "lies outside the workspace"),
                            "name a path below its root");
    }
    const auto again = env.call.without("apply");
    const auto dir = from->substr(0, from->size() - last_name(*from).size()); // with its slash
    if (asked.to.ends_with('/') || to->empty()) {
        *to += (to->empty() ? "" : "/") + std::string(last_name(*from));
    } else if (!slashed && !dir.empty()) {
        auto f = move_refused("new_name is a path from the workspace's root, and \"" + asked.to +
                                  "\" may be meant beside " + *from,
                              "say which");
        f.next.push_back(again.with("new_name", render::quote(dir + asked.to)));
        f.next.push_back(again.with("new_name", render::quote("./" + asked.to)));
        return f;
    }
    if (*to == *from) {
        return move_refused(*from + " is there already", "name another path");
    }
    if (indexer::is_within(*to, *from)) {
        return move_refused(*to + " is inside of what is to be moved", "name a path outside of it");
    }
    if (file && kind_on_disk(env.root / core::path_from_utf8(*to)) == fs::file_type::directory) {
        auto f =
            move_refused(*to + " is a directory", "end new_name with / to move the file into it");
        f.next.push_back(again.with("new_name", render::quote(*to + "/")));
        return f;
    }
    return PathMove(env, asked, *from, *to).run();
}

} // namespace ulsp::mcp::detail
