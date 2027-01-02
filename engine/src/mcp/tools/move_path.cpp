#include "mcp/tools/move_path.hpp"

#include "edit/staged_file_posix.hpp"
#include "edit/staged_file_win.hpp"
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
#include "mcp/tools/kept_edits.hpp"
#include "mcp/tools/move_notes.hpp"
#include "mcp/tools/move_outcome.hpp"
#include "mcp/tools/stopped_move.hpp"
#include "mcp/tools/unreadable.hpp"
#include "workspace/read_text.hpp"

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

constexpr std::size_t mentions_named = 2000; // the rest is a number
constexpr std::string_view may_import = "import it";

class PathMove {
public:
    PathMove(const ToolEnv& env, const PathRename& asked, std::string from, std::string to,
             LeftStagings& left)
        : env_(env), snap_(*env.snap), asked_(asked), move_{std::move(from), std::move(to)},
          left_(left) {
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
        const auto left = leave_kept(snap_, asked_.keep, plan_);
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
            return !each.language.empty() && !edit::imports_files(each.language);
        });
        return out;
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

    bool replaceable_user(std::string_view path, render::Frame& f) const {
        try {
            edit::detail::require_replaceable(env_.root, on_disk(path));
            return true;
        } catch (const core::Error& error) {
            f = move_refused(error.problem(), error.fix());
            return false;
        }
    }

    bool plan(render::Frame& f) {
        edit::MoveRequest request{
            .moves = carried_.moves, .beside = {}, .drafts = {}, .mentions = mentions_named};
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
        std::ranges::for_each(plan_.stagings, [&](const auto& path) { left_.add(path); });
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
        std::map<std::string, const edit::MovePlan::PathEdits*> path_edits;
        for (const auto& each : plan_.path_edits) {
            try {
                if (workspace::read_text_beneath(env_.root, core::path_from_utf8(each.path)) ==
                    each.text) {
                    path_edits.emplace(each.path, &each);
                    continue;
                }
            } catch (const core::Error&) {
                f = move_refused(each.path + " could not be read to verify its path uses",
                                 "preview again");
                return false;
            }
            f = move_refused(each.path + " changed since its path uses were read", "preview again");
            return false;
        }
        constexpr std::size_t least = 4000;
        std::vector<std::string> named;
        named.reserve(edited.size());
        for (const auto& [file, its] : edited) {
            named.push_back(snap_.files()[file]->path);
        }
        for (const auto& each : plan_.path_edits) {
            named.push_back(each.path);
        }
        const auto taken_up = notes.size() + room_for_names(named);
        const auto room = room_beside(f, request_.again);
        BoundedDiff diff(std::max(least, room > taken_up ? room - taken_up : 0));
        std::vector<edit::FileMove> moves; // held for a write alone: a directory is up to 64 MiB
        std::size_t edits = 0;
        std::vector<std::string> writes; // for to_show_first
        std::vector<edit::MoveProblem> ways;
        const auto path_after_text = [&](const edit::MovePlan::PathEdits& file,
                                         const std::string& to) {
            edits += file.edits.size();
            writes.push_back(written_in(file.path, file.text, file.edits));
            auto shown = edit::unified_diff(file.path, file.text, file.edits);
            const auto header = "+++ b/" + file.path + "\n";
            if (const auto at = shown.find(header); at != std::string::npos) {
                shown.replace(at, header.size(), "+++ b/" + to + "\n");
            }
            diff.add(to, core::visible(shown), file.edits.size());
            return edit::apply_edits(file.text, file.edits);
        };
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
            writes.push_back(each.from + "\n" + to); // one more, or one less, is another move
            const auto its = edited.find(each.file);
            edit::FileMove move{on_disk(each.from), on_disk(to), std::nullopt, std::nullopt};
            if (const auto path = path_edits.find(each.from); path != path_edits.end()) {
                move.before = path->second->text;
                move.after = path_after_text(*path->second, to);
                path_edits.erase(path);
            } else if (its != edited.end()) {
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
            if (auto way = edit::in_the_way(env_.root, move)) {
                ways.push_back(std::move(*way));
            } else if (asked_.apply) {
                moves.push_back(std::move(move));
            }
        }
        if (!ways.empty()) {
            f = move_refused(ways.front().problem, ways.front().fix);
            if (ways.size() > 1) {
                f.body += "in the way too (" + std::to_string(ways.size() - 1) + "):\n" +
                          first_of(ways.size() - 1, [&](std::size_t i) {
                              return "- " + ways[i + 1].problem + "\n";
                          });
            }
            audit(env_, request_, "refused");
            return false;
        }
        for (const auto& each : carried_.directories) { // one with no file in it goes too
            writes.push_back(core::path_beneath(env_.root, each.from) + "/\n" +
                             core::path_beneath(env_.root, each.to));
        }
        writes.emplace_back(merges_ ? "into one that is there" : "");
        std::vector<edit::Replacement> replacements;
        std::vector<std::string> paths;
        for (const auto& [path, file] : path_edits) {
            if (!replaceable_user(path, f)) {
                return false;
            }
            auto after = path_after_text(*file, path);
            if (asked_.apply) {
                replacements.push_back({on_disk(path), file->text, std::move(after)});
            }
            paths.push_back(path);
        }
        for (const auto& [file, its] : edited) {
            const auto& path = snap_.files()[file]->path;
            if (!replaceable_user(path, f)) {
                return false;
            }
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
                          core::counted(plan_.files.size() + plan_.path_edits.size(), "file");
        const auto look = to_look_at(plan_);
        const auto unshown = to_show_first(env_, request_, std::move(writes));
        if (!asked_.apply || !unshown.empty()) {
            f.status = "preview";
            f.summary = request_.target + ": " + what + " planned; nothing written";
            offer_apply(f, request_.again);
            if (!unshown.empty()) {
                refuse_unshown(f, request_, unshown, what);
            }
        } else {
            const auto done = edit::move_files(env_.root, moves, replacements, carried_.directories,
                                               request_.fault);
            if (!done.moved || done.failed) {
                f = unfinished_move(env_.root, request_.target, done, moves, paths);
                audit(env_, request_,
                      f.status + " written=" + std::to_string(done.written) + "/" +
                          std::to_string(paths.size()));
                return false;
            }
            f.status = "applied";
            f.summary = request_.target + ": " + what;
            say_of_move(f, env_.root, done, moves);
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

    const ToolEnv& env_;
    const indexer::IndexSnapshot& snap_;
    const PathRename& asked_;
    edit::PathMove move_;
    LeftStagings& left_;
    WriteRequest request_;
    CarriedFiles carried_;
    edit::MovePlan plan_;
    bool merges_ = false; // a directory goes where one is
};

} // namespace

render::Frame move_path(const ToolEnv& env, const PathRename& asked, std::string from,
                        std::string to, LeftStagings& left) {
    return PathMove(env, asked, std::move(from), std::move(to), left).run();
}

} // namespace ulsp::mcp::detail
