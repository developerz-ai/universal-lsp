#include "mcp/tools/write_plan.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/core/count.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/move_outcome.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <ranges>
#include <span>
#include <utility>

namespace ulsp::mcp::detail {

std::optional<std::string> fresh_text(const ToolEnv& env, std::uint32_t file,
                                      render::Frame& frame) {
    const auto& rec = *env.snap->files()[file];
    auto src = render::SourceFile::read(env.root, rec);
    if (src.state() == render::SourceFile::State::fresh) {
        return src.text();
    }
    frame.status = "refused";
    frame.summary = rec.path + (src.state() == render::SourceFile::State::missing
                                    ? " is gone from disk"
                                    : " changed on disk since it was indexed");
    frame.body = "Positions from the index no longer match the file, so no edit was planned.\n";
    frame.next.push_back({"settle", {}});
    return std::nullopt;
}

namespace {

/// `place` as the index spells its path, with its `:line` if it has one.
std::string as_indexed(const std::filesystem::path& root, std::string_view place) {
    const auto digits = place.find_last_not_of("0123456789") + 1; // npos + 1 is 0
    const bool lined = digits != 0 && digits != place.size() && place[digits - 1] == ':';
    const auto end = lined ? digits - 1 : place.size();
    const auto path = indexer::path_below(root, place.substr(0, end));
    return path ? *path + std::string(place.substr(end)) : std::string(place);
}

} // namespace

Keep::Keep(const std::filesystem::path& root, std::vector<std::string> places)
    : places_(std::move(places)), of_use_(places_.size()) {
    for (std::size_t i = 0; i < places_.size(); ++i) {
        if (!places_[i].empty()) {
            known_.emplace(as_indexed(root, places_[i]), i);
        }
    }
}

bool Keep::look_up(std::string_view place) const {
    const auto [begin, end] = known_.equal_range(place);
    for (auto it = begin; it != end; ++it) {
        of_use_[it->second] = true;
    }
    return begin != end;
}

bool Keep::names(std::string_view path, std::uint32_t line) const {
    return !known_.empty() && look_up(std::string(path) + ":" + std::to_string(line));
}

bool Keep::covers(std::string_view path, std::uint32_t line) const {
    if (known_.empty()) {
        return false;
    }
    bool out = names(path, line);
    for (auto end = path.size(); end != std::string_view::npos && end != 0;
         end = path.rfind('/', end - 1)) {
        out = look_up(path.substr(0, end)) || out; // the file, or a directory it is in
    }
    return look_up("") || out;
}

std::vector<std::string> Keep::idle() const {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < places_.size(); ++i) {
        if (!of_use_[i]) {
            out.push_back(places_[i]);
        }
    }
    return out;
}

std::string Keep::json(const std::vector<std::string>& more) const {
    std::string out;
    for (const auto* list : {&places_, &more}) {
        for (const auto& place : *list) {
            out += (out.empty() ? "" : ",") + render::quote(place);
        }
    }
    return "[" + out + "]";
}

namespace {

/// A longer call is not repeated in an answer: its caller has it.
constexpr std::size_t max_repeated = 4000;

/// The lines above the body, and a few places to keep in a call that is offered.
constexpr std::size_t around = 3000;

/// The frame of an apply that did not write every file: refused (a file
/// drifted) or error, and which files have the new text all the same.
render::Frame unfinished(const WriteRequest& request, const std::vector<std::string>& paths,
                         const edit::ReplaceOutcome& outcome) {
    render::Frame f;
    const bool drifted = std::all_of(outcome.blocked.begin(), outcome.blocked.end(),
                                     [](const auto& b) { return b.drifted; }) &&
                         !outcome.failed;
    const auto& first = outcome.failed ? *outcome.failed : outcome.blocked.front();
    f.status = drifted ? "refused" : "error";
    f.summary =
        request.target + ": " +
        (outcome.failed ? "stopped half way, and " + std::to_string(outcome.written) + " of " +
                              core::counted(paths.size(), "file") + " could not be put back: "
                        : std::string("nothing was written: ")) +
        first.problem;
    for (const auto& b : outcome.blocked) {
        f.body += "cause: " + b.problem + "\nfix: " + b.fix + "\n";
    }
    if (outcome.failed) {
        f.body += "cause: " + first.problem + "\nfix: " + first.fix +
                  "\nretry: after the fix, settle, then the same call goes on from here\n"
                  "written, and not put back (" +
                  std::to_string(outcome.left.size()) + "), every other file is as it was:\n" +
                  first_of(outcome.left.size(), [&](std::size_t i) {
                      const auto& each = outcome.left[i];
                      return "- " + paths[each.file] + "  " + each.problem + "\n";
                  });
    } else {
        f.body += "retry: after the fix, same call\n";
    }
    f.next.push_back({"settle", {}});
    return f;
}

/// The diff of a file that has another path from then on.
std::string moved_diff(const std::string& from, const std::string& to, const FilePlan& plan) {
    auto out = edit::unified_diff(from, plan.before, plan.edits);
    const auto name = "+++ b/" + from + "\n";
    if (const auto at = out.find(name); at != std::string::npos) {
        out.replace(at, name.size(), "+++ b/" + to + "\n");
    }
    return "rename from " + from + "\nrename to " + to + "\n" + out;
}

} // namespace

bool refuses(const ToolEnv& env, const WriteRequest& request, const FilePlan& plan,
             std::string_view after_text, render::Frame& f) {
    const auto& languages = env.snap->languages();
    const auto& language = language_of(*env.snap, plan.file);
    const auto& path = env.snap->files()[plan.file]->path;
    const auto stop = env.deadline.stop();
    const auto before =
        edit::read_definitions(languages, language, plan.before, plan.aim.row, stop);
    const auto after =
        edit::read_definitions(languages, language, after_text, analysis::extract::kNone, stop);
    std::string why;
    if (after.syntax_errors > before.syntax_errors) {
        why = "parse_errors";
        f.summary = "the edit would add " +
                    std::to_string(after.syntax_errors - before.syntax_errors) +
                    " parse errors to " + path + "; nothing was written";
        f.body = "\nfix: write a text that parses, then make the call again\n";
    } else if (const auto harmed = edit::harm(before, plan.edits, after, plan.aim);
               !harmed.empty()) {
        why = "other_definitions";
        f.summary = request.target + ": it would change " + std::to_string(harmed.size()) +
                    (harmed.size() == 1 ? " other definition" : " other definitions") + " of " +
                    path + "; nothing was written";
        f.body = "\nother definitions it would change (" + std::to_string(harmed.size()) + "):\n";
        constexpr std::size_t listed = 20;
        for (std::size_t i = 0; i < std::min(harmed.size(), listed); ++i) {
            f.body += definition_line(before, path, harmed[i].row) + "  " +
                      (harmed[i].change.empty() ? "would be gone" : harmed[i].change) + "\n";
        }
        if (harmed.size() > listed) {
            f.body += "- +" + std::to_string(harmed.size() - listed) + " more\n";
        }
        f.body += "fix: write a text that leaves them as they are, or edit the file by hand\n";
    } else {
        return false;
    }
    f.status = "refused";
    const auto taken = f.body.size() + around;
    BoundedDiff shown(f.cap > taken ? f.cap - taken : 0);
    shown.add(path, core::visible(edit::unified_diff(path, plan.before, plan.edits)),
              plan.edits.size());
    f.body = shown.text() + f.body;
    audit(env, request, "refused_" + why + " file=" + path);
    return true;
}

void audit(const ToolEnv& env, const WriteRequest& request, const std::string& result) {
    if (env.host != nullptr) {
        env.host->audit("tool=" + request.tool + " target=" + request.target +
                        " apply=" + (request.apply ? "true" : "false") + " result=" + result);
    }
}

std::optional<render::Frame> refuse_idle(const ToolEnv& env, const WriteRequest& request,
                                         const Keep& keep) {
    const auto idle = keep.idle();
    if (idle.empty()) {
        return std::nullopt;
    }
    render::Frame f;
    f.status = "refused";
    f.summary = request.target + ": keep names " + core::counted(idle.size(), "place") +
                " with no use of it; nothing was written";
    f.body =
        "no use of it there (" + std::to_string(idle.size()) + "):\n" +
        first_of(idle.size(), [&](std::size_t i) { return "- " + render::quote(idle[i]) + "\n"; }) +
        "fix: write a place as an answer lists it, \"path:line\", or a file or a directory for "
        "every use in it\n";
    offer(f, request.again.without("apply").without("keep").without("allow_heuristic"));
    audit(env, request, "refused_keep idle=" + std::to_string(idle.size()));
    return f;
}

bool offer(render::Frame& frame, render::Call call) {
    if (render::to_string(call).size() > max_repeated) {
        return false;
    }
    frame.next.push_back(std::move(call));
    return true;
}

void offer_apply(render::Frame& frame, const render::Call& again) {
    if (!offer(frame, again.with("apply", "true"))) {
        frame.summary += "; the same call with apply:true writes it";
    }
}

std::size_t room_beside(const render::Frame& frame, const render::Call& again) {
    const auto size = render::to_string(again).size();
    const auto taken = around + (size > max_repeated ? 0 : 2 * size);
    return frame.cap > taken ? frame.cap - taken : 0;
}

std::size_t room_for_names(const std::vector<std::string>& paths) {
    constexpr std::size_t with_each = 30; // `- `, how many edits
    std::vector<std::size_t> sizes;
    sizes.reserve(paths.size());
    std::ranges::transform(paths, std::back_inserter(sizes), &std::string::size);
    std::ranges::sort(sizes, std::greater{});
    std::size_t out = 4 * with_each; // how many there are of both
    for (const auto size : sizes | std::views::take(most_listed)) {
        out += size + with_each;
    }
    return out;
}

const analysis::parse::Language& language_of(const indexer::IndexSnapshot& snap,
                                             std::uint32_t file) {
    const auto& rec = *snap.files()[file];
    const auto& name = rec.extracted->summary().language;
    if (const auto* language = snap.languages().find(name)) {
        return *language;
    }
    throw core::InvariantError("mcp::language_of",
                               rec.path + " is indexed as '" + name +
                                   "', a language this snapshot has not",
                               "report it: a snapshot holds the languages it was read with");
}

std::string definition_line(const edit::Definitions& in, std::string_view path, std::uint32_t row) {
    const auto& defs = in.facts.defs;
    return "- " + std::string(analysis::extract::to_string(defs.kind[row])) + " " +
           std::string(in.facts.str(defs.qualified_name[row])) + " (" + std::string(path) + ":" +
           std::to_string(defs.name_range[row].start_line + 1) + ")";
}

std::string written_in(std::string_view path, std::string_view before,
                       const std::vector<edit::TextEdit>& edits) {
    std::string out(path);
    const auto add = [&](std::uint64_t number) {
        out.append("\0", 1).append(std::to_string(number));
    };
    const auto planned_on = core::hash128(before);
    add(planned_on.low);
    add(planned_on.high);
    for (const auto& edit : edits) {
        add(edit.begin);
        add(edit.end);
        add(edit.text.size());
        out += edit.text;
    }
    return out;
}

/// `call` as every way to write it has it: in one order, without what is said beside it (the root
/// it is in) and what holds anyway, a flag that is not set.
static render::Call asked_for(const render::Call& call) {
    auto out = call.without("apply").without("projectPath");
    std::erase_if(out.arguments, [](const auto& each) { return each.second == "false"; });
    std::ranges::sort(out.arguments);
    return out;
}

std::string_view to_show_first(const ToolEnv& env, const WriteRequest& request,
                               std::vector<std::string> writes) {
    using Preview = SessionState::Preview;
    if (env.session == nullptr) {
        return {};
    }
    std::ranges::sort(writes);
    std::string all;
    for (const auto& each : writes) {
        all.append(each).append("\0\n", 2);
    }
    const auto shown = core::hash128(all);
    const auto key = [&](const render::Call& call) {
        return core::hash128(core::path_to_utf8(env.root) + "\n" +
                             render::to_string(asked_for(call)));
    };
    // Where `keep` leaves no edit out the call is also the one without it. Not that alone: what it
    // names may have become an edit by the time the same call is applied.
    std::vector<core::Hash128> calls{key(request.again)};
    if (!request.keeps_edits) {
        calls.push_back(key(request.again.without("keep")));
    }
    const auto is = [&](Preview what) {
        return std::ranges::any_of(calls, [&](const core::Hash128& call) {
            return env.session->preview_of(call, shown) == what;
        });
    };
    const auto known = is(Preview::same)    ? Preview::same
                       : is(Preview::other) ? Preview::other
                                            : env.session->preview_of(calls.front(), shown);
    if (request.apply && (known == Preview::none || known == Preview::same)) {
        return {};
    }
    for (const auto& call : calls) {
        env.session->note_preview(call, shown);
    }
    if (!request.apply) {
        return {};
    }
    return known == Preview::other
               ? "the project changed since the preview, and this would write something else"
               : "another daemon began this session, and what it showed is not known, so this is "
                 "shown first";
}

void refuse_unshown(render::Frame& preview, const WriteRequest& request, std::string_view why,
                    const std::string& what) {
    preview.status = "refused";
    preview.summary =
        request.target + ": " + std::string(why) + ": " + what + "; nothing was written";
}

render::Frame commit(const ToolEnv& env, const WriteRequest& request) {
    const auto& snap = *env.snap;
    render::Frame f;
    std::vector<std::string> diffs;
    std::size_t in_all = 0;
    std::vector<std::string> paths;
    std::vector<edit::Replacement> files;
    std::optional<edit::FileMove> moved;
    std::vector<std::string> writes;
    std::size_t edits = 0;
    for (const auto& plan : request.files) {
        const auto& rec = *snap.files()[plan.file];
        const bool moves = request.last == plan.file && !request.last_to.empty();
        const auto on_disk = env.root / core::path_from_utf8(rec.path);
        auto after = edit::apply_edits(plan.before, plan.edits);
        paths.push_back(rec.path);
        writes.push_back(written_in(rec.path, plan.before, plan.edits) +
                         (moves ? "\n" + request.last_to : std::string()));
        edits += plan.edits.size();
        if (refuses(env, request, plan, after, f)) {
            return f;
        }
        diffs.push_back(core::visible(moves
                                          ? moved_diff(rec.path, request.last_to, plan)
                                          : edit::unified_diff(rec.path, plan.before, plan.edits)));
        in_all += diffs.back().size();
        if (!moves) {
            files.push_back({on_disk, plan.before, std::move(after)});
            continue;
        }
        moved = edit::FileMove{on_disk, env.root / core::path_from_utf8(request.last_to),
                               plan.before, std::move(after)};
        if (const auto way = edit::in_the_way(env.root, *moved)) {
            f.status = "refused";
            f.summary = request.target + ": its file goes along, and " + way->problem +
                        "; nothing was written";
            f.body = "cause: " + way->problem + "\nfix: " + way->fix + "\n";
            audit(env, request, "refused_in_the_way file=" + request.last_to);
            return f;
        }
    }
    // What is not written is said in the notes, and nowhere else: they are told whole, and of the
    // diffs what there is room for.
    constexpr std::size_t least = 4000; // of the diffs, if they have that
    const auto room = room_beside(f, request.again);
    const auto notes = within(request.notes, room - std::min(room, std::min(in_all, least)));
    const auto left = room - std::min(room, notes.size());
    const auto names = in_all <= left ? 0 : room_for_names(paths);
    BoundedDiff diff(left - std::min(left, names));
    for (std::size_t i = 0; i < diffs.size(); ++i) {
        diff.add(paths[i], diffs[i], request.files[i].edits.size());
    }
    const std::string what =
        core::counted(edits, "edit") + " in " + core::counted(request.files.size(), "file");
    std::string told; // of the file that goes along
    const auto unshown = to_show_first(env, request, std::move(writes));
    if (request.apply && unshown.empty()) {
        if (request.last) {
            const auto at = std::ranges::find(request.files, *request.last, &FilePlan::file) -
                            request.files.begin();
            const auto to_end = [&](auto& list) {
                std::rotate(list.begin() + at, list.begin() + std::min(at + 1, std::ssize(list)),
                            list.end());
            };
            if (moved) { // which is no edit of a file where it is
                paths.erase(paths.begin() + at);
            } else {
                to_end(files);
                to_end(paths);
            }
        }
        const auto stopped = [&](render::Frame why, std::size_t written) {
            audit(env, request,
                  why.status + " written=" + std::to_string(written) + "/" +
                      std::to_string(request.files.size()));
            return why;
        };
        f.status = "applied";
        f.summary = request.target + ": wrote " + what;
        if (moved) {
            const std::span<const edit::FileMove> one(&*moved, 1);
            const auto done = edit::move_files(env.root, one, files, {}, request.fault);
            if (!done.moved || done.failed) {
                return stopped(unfinished_move(env.root, request.target, done, one, paths),
                               done.stuck.size());
            }
            say_of_move(f, env.root, done, one);
            told = std::exchange(f.body, {});
        } else {
            const auto outcome = edit::replace_files(files, request.fault, env.root);
            // Each file may have its new text, and the write have failed all the same: `failed`
            // says what is still to be put right.
            if (outcome.failed || outcome.written != paths.size()) {
                return stopped(unfinished(request, paths, outcome), outcome.written);
            }
        }
        f.next.push_back({"settle", {}});
    } else {
        f.status = "preview";
        f.summary = request.target + ": " + what + " planned; nothing written";
        offer_apply(f, request.again.without("apply"));
        if (!unshown.empty()) {
            refuse_unshown(f, request, unshown, what);
        }
    }
    if (moved) {
        f.summary += "; its file goes along: " + request.last_to;
    }
    f.body = told + diff.text() + (notes.empty() ? "" : "\n" + notes);
    audit(env, request, f.status + " " + what);
    return f;
}

} // namespace ulsp::mcp::detail
