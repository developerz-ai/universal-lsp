#include "mcp/tools/move_path.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/carried_files.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/move_notes.hpp"
#include "mcp/tools/stopped_move.hpp"
#include "mcp/tools/unreadable.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t mentions_shown = 20;
constexpr std::string_view may_import = "import it";

std::string below_root(const ToolEnv& env, const fs::path& path) {
    return core::path_beneath(env.root, path);
}

std::string listed(const std::string& what, std::size_t count, const auto& line) {
    return count == 0 ? std::string{}
                      : what + " (" + std::to_string(count) + "):\n" +
                            first_of(count, [&](std::size_t i) { return "- " + line(i) + "\n"; });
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
        std::error_code ignored; // it is no directory then
        merges_ = kind_on_disk(on_disk(move_.to)) == fs::file_type::directory &&
                  !fs::equivalent(on_disk(move_.from), on_disk(move_.to), ignored);
        auto carried = carried_files(env_, move_, f);
        if (carried) {
            carried_ = std::move(*carried);
        }
        if (!carried || !plan(f)) {
            audit(env_, request_, f.status);
            return f;
        }
        const auto pending = snap_.status().pending;
        const auto shut = shut_importers();
        std::vector<const edit::OpenImport*> open;
        for (const auto& each : plan_.open) {
            if (!keeps(each)) {
                open.push_back(&each);
            }
        }
        const auto left = leave_kept();
        request_.keeps_edits = left != 0;
        if (plan_.unread == 0 && pending == 0) {
            ask_of_what_stays();
            if (auto refused = refuse_idle(env_, request_, asked_.keep)) {
                return std::move(*refused);
            }
        }
        std::string why =
            plan_.unread != 0
                ? core::counted(plan_.unread, "file") + " not read in the time there is"
            : !open.empty() ? core::counted(open.size(), "import") + " cannot be followed"
            : pending != 0  ? core::counted(pending, "file") + " not indexed yet"
                            : unreadable_reason(shut, may_import);
        const auto notes = unreadable_lines(shut, may_import) +
                           move_notes(snap_, plan_, open, plan_.open.size() - open.size() + left);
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
    bool keeps(const edit::OpenImport& each) const {
        return asked_.keep.covers(snap_.files()[each.file]->path, each.line);
    }

    /// What cannot be read and may import what moves, but for what `keep` lists.
    std::vector<indexer::UnreadFile> shut_importers() const {
        const auto& all = snap_.status().unreadable;
        if (all == nullptr) {
            return {};
        }
        auto out = not_kept(*all, asked_.keep);
        std::erase_if(out, [&](const indexer::UnreadFile& each) {
            const auto* language = snap_.languages().detect(each.path, {});
            return !each.path.ends_with('/') &&
                   (language == nullptr || !edit::imports_files(language->id()));
        });
        return out;
    }

    /// Takes the edits out of the plan that are where `keep` names a place, and says how many.
    std::size_t leave_kept() {
        std::size_t left = 0;
        if (asked_.keep.empty()) {
            return left;
        }
        for (auto& each : plan_.files) {
            const auto& path = snap_.files()[each.file]->path;
            left += std::erase_if(each.edits, [&](const edit::TextEdit& e) {
                const auto line = 1 + std::ranges::count(each.text.substr(0, e.begin), '\n');
                return asked_.keep.covers(path, static_cast<std::uint32_t>(line));
            });
        }
        std::erase_if(plan_.files, [](const auto& each) { return each.edits.empty(); });
        return left;
    }

    /// An entry of `keep` may name what the answer lists and no move writes.
    void ask_of_what_stays() const {
        for (const auto* each : {&plan_.ahead, &plan_.may_be}) {
            for (const auto& import : *each) {
                static_cast<void>(keeps(import));
            }
        }
        for (const auto* each : {&plan_.own, &plan_.mentions, &plan_.not_read}) {
            for (const auto& mention : *each) {
                static_cast<void>(asked_.keep.covers(mention.path, mention.line));
            }
        }
    }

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
        if (snap_.status().pending != 0 || snap_.status().unreadable != nullptr) {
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
        std::vector<std::string> writes; // for is_news
        const auto text_after = [&](std::uint32_t file,
                                    const edit::ImportEdits& its) -> std::optional<std::string> {
            const FilePlan of_file{file, its.text, its.edits};
            auto after = edit::apply_edits(its.text, its.edits);
            edits += its.edits.size();
            writes.push_back(written_in(snap_.files()[file]->path, its.text, its.edits));
            return refuses(env_, request_, of_file, after, f) ? std::nullopt
                                                              : std::optional(std::move(after));
        };
        for (const auto& each : carried_.files) {
            const auto to = edit::path_after(carried_.moves, each.from);
            const auto its = edited.find(each.file);
            edit::FileMove move{on_disk(each.from), on_disk(to), std::nullopt, std::nullopt};
            if (its != edited.end()) {
                move.before = its->second->text;
                move.after = text_after(each.file, *its->second);
                if (!move.after) {
                    return false;
                }
                auto shown = edit::unified_diff(each.from, its->second->text, its->second->edits);
                const auto old_name = "+++ b/" + each.from + "\n";
                if (const auto at = shown.find(old_name); at != std::string::npos) {
                    shown.replace(at, old_name.size(), "+++ b/" + to + "\n");
                }
                diff.add(to, core::visible(shown), its->second->edits.size());
                edited.erase(its);
            } else if (each.file != indexer::kNoIndex) {
                move.before = fresh_text(env_, each.file, f);
                if (!move.before) {
                    return false;
                }
            } // else nothing was planned on what is in it, and a process may be writing to it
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
        for (const auto& [from, to] : carried_.moves) {
            writes.push_back(std::string(from).append("\n").append(to));
        }
        const bool news = is_news(env_, request_, std::move(writes));
        if (!asked_.apply || news) {
            f.status = "preview";
            f.summary = request_.target + ": " + what + " planned; nothing written";
            offer_apply(f, request_.again);
            if (news) {
                refuse_news(f, request_, what);
            }
        } else {
            const auto done = edit::move_files(env_.root, moves, replacements, carried_.directories,
                                               request_.fault);
            if (!done.moved || done.failed) {
                f = unfinished(done, paths, moves);
                audit(env_, request_,
                      f.status + " written=" + std::to_string(done.written) + "/" +
                          std::to_string(paths.size()));
                return false;
            }
            f.status = "applied";
            f.summary = request_.target + ": " + what;
            say_what_is_left(f, done, moves);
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
        if (merges_) {
            out += move_.to + "/ was there before: what is in it stays, beside what comes\n";
        }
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

    /// The old names that could not go; of a move that was not made, the new ones.
    void say_what_stays(render::Frame& f, const edit::MoveOutcome& done) const {
        if (!done.left.empty()) {
            f.summary += "; " + core::counted(done.left.size(), "path") + " could not go";
        }
        f.body += listed("still there", done.left.size(), [&](std::size_t i) {
            return below_root(env_, done.left[i].path) + "  " + done.left[i].why;
        });
    }

    /// What a move that is made did not do as its plan says.
    void say_what_is_left(render::Frame& f, const edit::MoveOutcome& done,
                          const std::vector<edit::FileMove>& moves) const {
        const auto list = [&](const std::string& what, std::size_t count, const auto& line) {
            f.body += listed(what, count, line);
        };
        say_what_stays(f, done);
        list("there before, with the text it was to have, and the old one is gone",
             done.there.size(),
             [&](std::size_t i) { return below_root(env_, moves[done.there[i]].to); });
        list("copied, for it is on another file system there: a process that has the old one open "
             "goes on writing to that",
             done.copied.size(),
             [&](std::size_t i) { return below_root(env_, moves[done.copied[i]].to); });
        std::vector<fs::path> stagings;
        stagings.reserve(plan_.stagings.size());
        for (const auto& path : plan_.stagings) {
            stagings.push_back(on_disk(path));
        }
        const auto stopped = edit::clear_stopped(env_.root, stagings);
        list("left by a call that was stopped: look what is in it, then remove it", stopped.size(),
             [&](std::size_t i) { return below_root(env_, stopped[i]) + "/"; });
    }

    /// An apply that did not get to its end, with what was and what was not done.
    render::Frame unfinished(const edit::MoveOutcome& done, const std::vector<std::string>& paths,
                             const std::vector<edit::FileMove>& moves) const {
        render::Frame f;
        if (const auto& failed = done.failed) {
            f.status = "error";
            f.summary = request_.target + ": stopped half way, and " +
                        core::counted(done.stuck.size(), "file") +
                        " could not be put back: " + failed->problem;
            f.body = "cause: " + failed->problem + "\nfix: " + failed->fix +
                     "\nretry: after the fix, settle, then the same call goes on from here; until "
                     "then the old path and the new one are there, and every import finds one of "
                     "them\nwritten, and not put back (" +
                     std::to_string(done.stuck.size()) + "), every other file is as it was:\n" +
                     first_of(done.stuck.size(), [&](std::size_t i) {
                         const auto& each = done.stuck[i];
                         return "- " +
                                (each.file < moves.size() ? below_root(env_, moves[each.file].from)
                                                          : paths[each.file - moves.size()]) +
                                "  " + each.problem + "\n";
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
        say_what_stays(f, done);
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
    bool merges_ = false; // a directory goes where one is
};

} // namespace

render::Frame move_path(const ToolEnv& env, const PathRename& asked, std::string from,
                        std::string to) {
    return PathMove(env, asked, std::move(from), std::move(to)).run();
}

} // namespace ulsp::mcp::detail
