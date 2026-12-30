#include "mcp/tools/rename_path.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/common.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

/// What one call moves at most: more is a tree of data, which no import is about.
constexpr std::size_t most_files = 5000;
constexpr std::uintmax_t most_bytes = std::uintmax_t{64} << 20U;
constexpr std::size_t mentions_shown = 20;

std::string_view name_of(std::string_view path) {
    return path.substr(path.rfind('/') + 1); // npos + 1 is 0
}

fs::file_type kind_of(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type();
}

render::Frame refused(std::string summary, std::string fix) {
    render::Frame f;
    f.status = "refused";
    f.summary = std::move(summary) + "; nothing was written";
    f.body = "fix: " + std::move(fix) + "\n";
    return f;
}

/// A file that moves. `file`: in the index; kNoIndex: it is not indexed, and goes as it is.
struct Carried {
    std::string from;
    std::uint32_t file = indexer::kNoIndex;
};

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
        if (!carry(f) || !plan(f)) {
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
        const auto notes = told(open, pending);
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

    /// Every file that goes: the one, or all that the directory holds.
    bool carry(render::Frame& f) {
        if (const auto one = snap_.file_index(move_.from)) {
            files_.push_back({move_.from, *one});
            if (snap_.files()[*one]->is_config()) {
                f = refused(move_.from + " says something of every file below where it stands",
                            "move the directory it is of, or edit it");
                return false;
            }
            return true;
        }
        std::error_code ec;
        std::uintmax_t bytes = 0;
        const auto options = fs::directory_options::none; // a link is not followed
        for (fs::recursive_directory_iterator each(on_disk(move_.from), options, ec), end;
             !ec && each != end; each.increment(ec)) {
            const auto path = core::path_to_utf8(each->path().lexically_relative(env_.root));
            const auto kind = kind_of(each->path());
            if (kind == fs::file_type::directory && name_of(path) != ".git") {
                emptied_.push_back(each->path());
                continue;
            }
            if (kind != fs::file_type::regular || name_of(path) == ".git") {
                f = refused(path + (kind == fs::file_type::symlink
                                        ? " is a symbolic link, whose path may be read from "
                                          "where it stands"
                                        : " is no file that can be moved with the directory"),
                            "move the directories beside it, or it by itself");
                return false;
            }
            bytes += each->file_size(ec);
            const auto file = snap_.file_index(path);
            files_.push_back({path, file.value_or(indexer::kNoIndex)});
            if (files_.size() > most_files || bytes > most_bytes) {
                f = refused(move_.from + " holds more than " + std::to_string(most_files) +
                                " files or " + std::to_string(most_bytes >> 20U) + " MiB",
                            "move what is code in it, a directory at a time");
                return false;
            }
        }
        if (ec) {
            f = refused(move_.from + " cannot be read to its end: " + ec.message(),
                        "check that its directories can be read");
            return false;
        }
        std::ranges::sort(files_, {}, &Carried::from);
        std::ranges::reverse(emptied_); // the deepest first: a parent was listed before
        emptied_.push_back(on_disk(move_.from));
        return true;
    }

    bool plan(render::Frame& f) {
        edit::MoveRequest request{.moves = {move_}, .beside = {}, .mentions = mentions_shown};
        for (const auto& each : files_) {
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
            f = refused(plan_.refusal->problem, plan_.refusal->fix);
            return false;
        }
        return true;
    }

    /// What is not written, and what to do about it.
    std::string told(const std::vector<const edit::OpenImport*>& open, std::size_t pending) const {
        std::string out;
        if (!open.empty()) {
            out += "imports that would no longer lead where they do (" +
                   std::to_string(open.size()) + "):\n";
            out += first_of(open.size(), [&](std::size_t i) {
                return line_of(*open[i]) + "  " + open[i]->why + "\n";
            });
            out += "fix: list the ones you edit yourself in keep (\"path:line\", or a file or "
                   "directory for all in it), then the rest is written\n";
        }
        if (const auto kept = plan_.open.size() - open.size(); kept != 0) {
            out += "kept as they are: " + std::to_string(kept) + "\n";
        }
        if (!plan_.ahead.empty()) {
            out += "imports that led nowhere, and will lead to it (" +
                   std::to_string(plan_.ahead.size()) + "):\n" +
                   first_of(plan_.ahead.size(),
                            [&](std::size_t i) { return line_of(plan_.ahead[i]); });
        }
        if (plan_.unread != 0) {
            out += core::counted(plan_.unread, "file") +
                   " not read when the time was up, which may import it\n"
                   "fix: ask again when the machine has less to do\n";
        }
        if (pending != 0) {
            out += core::counted(pending, "file") + " not indexed yet, which may import it\n"
                                                    "fix: settle, then ask again\n";
        }
        if (!plan_.mentions.empty()) {
            out += "written elsewhere, by no import, and not changed (" +
                   std::to_string(plan_.mentions.size() + plan_.more_mentions) + "):\n";
            for (const auto& each : plan_.mentions) {
                out += "- " + each.path + ":" + std::to_string(each.line) + "  " +
                       core::visible(each.code) + "\n";
            }
            if (plan_.more_mentions != 0) {
                out += "- +" + std::to_string(plan_.more_mentions) + " more\n";
            }
        }
        if (plan_.unsearched != 0) {
            out += "the search for such places stopped early: " +
                   core::counted(plan_.unsearched, "file") + " not searched\n";
        }
        return out;
    }

    std::string place(const edit::OpenImport& each) const {
        return snap_.files()[each.file]->path + ":" + std::to_string(each.line);
    }

    std::string line_of(const edit::OpenImport& each) const {
        return "- " + place(each) + "  " + core::visible(each.code) + "\n";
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
                places.push_back(place(*each));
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
        for (const auto& each : files_) {
            const auto to = edit::path_after({move_}, each.from);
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
            if (edit::is_taken(move)) {
                f = refused(to + " is there already, and nothing is overwritten",
                            "name another path, or move what is there away first");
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
        const auto what = core::counted(files_.size(), "file") + " moved, " +
                          core::counted(edits, "edit") + " in " +
                          core::counted(plan_.files.size(), "file");
        if (!asked_.apply) {
            f.status = "preview";
            f.summary = request_.target + ": " + what + " planned; nothing written";
            offer_apply(f, request_.again);
        } else {
            const auto done =
                edit::move_files(env_.root, moves, replacements, emptied_, request_.fault);
            if (!done.moved || done.failed) {
                f = unfinished(done, paths, moves.size());
                audit(env_, request_,
                      f.status + " written=" + std::to_string(done.written) + "/" +
                          std::to_string(paths.size()));
                return false;
            }
            f.status = "applied";
            f.summary = request_.target + ": " + what;
            f.body += first_of(done.left.size(), [&](std::size_t i) {
                return "- " + core::path_to_utf8(done.left[i].lexically_relative(env_.root)) +
                       " stays: it was saved since, or cannot be removed; its text as it was "
                       "read is at the new path\n";
            });
            f.next.push_back({"settle", {}});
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
                std::ranges::count(files_, indexer::kNoIndex, &Carried::file));
            out += core::counted(files_.size(), "file") + " in it" +
                   (loose == 0 ? "" : ", " + std::to_string(loose) + " of them not indexed") + "\n";
        }
        return out;
    }

    std::optional<std::string> raw_text(const std::string& path, render::Frame& f) const {
        auto text = workspace::read_text_beneath(env_.root, core::path_from_utf8(path));
        if (!text) {
            f = refused(path + " is gone from disk", "ask again");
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
    std::vector<Carried> files_;
    std::vector<fs::path> emptied_; // directories that go with what they hold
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
        kind_of(env.root / core::path_from_utf8(*from)) == fs::file_type::directory;
    if (!file && !directory) {
        if (!slashed) {
            return std::nullopt;
        }
        if (!from) {
            return refused("\"" + asked.from + "\" lies outside the workspace",
                           "name a file or a directory of it");
        }
        const bool there =
            kind_of(env.root / core::path_from_utf8(*from)) != fs::file_type::not_found;
        auto f = refused("\"" + asked.from + "\" is " +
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
    auto to = indexer::path_below(env.root, asked.to);
    if (!to || from->empty()) {
        return refused("\"" + (to ? asked.from : asked.to) + "\" " +
                           (to ? "is the workspace itself" : "lies outside the workspace"),
                       "name a path below its root");
    }
    const auto again = env.call.without("apply");
    const auto dir = from->substr(0, from->size() - name_of(*from).size()); // with its slash
    if (asked.to.ends_with('/') || to->empty()) {
        *to += (to->empty() ? "" : "/") + std::string(name_of(*from));
    } else if (!slashed && !dir.empty()) {
        auto f = refused("new_name is a path from the workspace's root, and \"" + asked.to +
                             "\" may be meant beside " + *from,
                         "say which");
        f.next.push_back(again.with("new_name", render::quote(dir + asked.to)));
        f.next.push_back(again.with("new_name", render::quote("./" + asked.to)));
        return f;
    }
    if (*to == *from) {
        return refused(*from + " is there already", "name another path");
    }
    if (indexer::is_within(*to, *from)) {
        return refused(*to + " is inside of what is to be moved", "name a path outside of it");
    }
    if (file && kind_of(env.root / core::path_from_utf8(*to)) == fs::file_type::directory) {
        auto f = refused(*to + " is a directory", "end new_name with / to move the file into it");
        f.next.push_back(again.with("new_name", render::quote(*to + "/")));
        return f;
    }
    return PathMove(env, asked, *from, *to).run();
}

} // namespace ulsp::mcp::detail
