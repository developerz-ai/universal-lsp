#include "engine/edit/move_plan.hpp"

#include "edit/disjoint_edits.hpp"
#include "edit/move_path_users.hpp"
#include "edit/move_respell.hpp"
#include "edit/python_uses.hpp"
#include "edit/text_places.hpp"
#include "edit/unread_imports.hpp"
#include "engine/edit/definition_guard.hpp"
#include "engine/index/unread_files.hpp"
#include "index/index_layout.hpp"

#include <algorithm>
#include <map>
#include <system_error>
#include <utility>

namespace ulsp::edit {

using namespace detail;

std::string path_after(const std::vector<PathMove>& moves, std::string_view path) {
    for (const auto& move : moves) {
        if (path == move.from) {
            return move.to;
        }
        if (path.starts_with(move.from) && path.substr(move.from.size()).starts_with('/')) {
            return move.to + std::string(path.substr(move.from.size()));
        }
    }
    return std::string(path);
}

bool imports_files(std::string_view language) noexcept {
    return import_style(language) != ImportStyle::none;
}

namespace {

using analysis::extract::FileFacts;
using analysis::resolve::ImportFiles;
using analysis::resolve::ProjectConfig;

/// The project's documents, with the include directories of its compile commands where a file of C
/// may be among what moves: they say nothing to anybody else, and are many megabytes.
ProjectConfig read_project(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                           const MoveRequest& request) {
    auto project = snap.layout().project(snap.files(), root);
    const bool c =
        !request.beside.empty() || std::ranges::any_of(snap.files(), [&](const auto& file) {
            return !file->is_config() && import_style(file->language()) == ImportStyle::include &&
                   path_after(request.moves, file->path) != file->path;
        });
    for (const auto& file : snap.files()) {
        if (file->is_config() &&
            (name_of(file->path) == "tsconfig.json" || name_of(file->path) == "jsconfig.json")) {
            project.remove(file->path); // mandatory discovery owns both TypeScript layouts
        }
        if (c && file->is_config() && name_of(file->path) == "compile_commands.json") {
            static_cast<void>(project.set(file->path, file->config)); // as in moved_project
        }
    }
    return project;
}

ProjectConfig moved_project(const indexer::IndexSnapshot& snap, ProjectConfig project,
                            const std::vector<PathMove>& moves) {
    std::vector<std::pair<std::string, const std::string*>> documents;
    for (const auto& file : snap.files()) {
        if (file->is_config() && ProjectConfig::is_config(file->path) &&
            name_of(file->path) != "tsconfig.json" && name_of(file->path) != "jsconfig.json") {
            if (auto now = path_after(moves, file->path); now != file->path) {
                project.remove(file->path);
                documents.emplace_back(std::move(now), &file->config);
            }
        }
    }
    for (const auto& [path, text] : documents) {
        static_cast<void>(project.set(path, *text)); // one that does not parse governs nothing
    }
    project.move_compiled([&](std::string_view path) { return path_after(moves, path); });
    return project;
}

class Planner {
public:
    Planner(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
            const MoveRequest& request, const MoveSources& sources, ProjectConfig project,
            ProjectConfig project_after, MovePlan plan)
        : snap_(snap), root_(root), request_(request), moves_(request.moves), sources_(sources),
          project_(std::move(project)), project_after_(std::move(project_after)),
          before_(snap.languages(), project_), after_(snap.languages(), project_after_),
          layouts_{root,
                   snap.languages(),
                   project_,
                   project_after_,
                   before_,
                   after_,
                   moves_,
                   [this](std::string_view path) -> const FileFacts* {
                       const auto file = snap_.file_index(path);
                       return file && !snap_.files()[*file]->is_config() ? &facts_of(*file)
                                                                         : nullptr;
                   }},
          names_(filled(), root, layouts_, request), leads_(layouts_, root, names_, links_),
          respelling_(layouts_, leads_), out_(std::move(plan)) {}

    MovePlan run() {
        PathUsers users{root_, moves_, sources_, out_};
        const auto& files = snap_.files();
        if (!read_unread()) {
            return std::move(out_);
        }
        for (std::uint32_t f = 0; f < files.size(); ++f) {
            if (!files[f]->is_config() && now(files[f]->path) != files[f]->path) {
                out_.refusal =
                    place_refusal(facts_of(f), files[f]->path, now(files[f]->path), layouts_);
                if (out_.refusal) {
                    return std::move(out_);
                }
            }
        }
        for (const auto& draft : request_.drafts) {
            if (now(draft.path) != draft.path) {
                out_.refusal = place_refusal(*draft.facts, draft.path, now(draft.path), layouts_);
                if (out_.refusal) {
                    return std::move(out_);
                }
            }
        }
        tell_init_order(
            snap_, moves_, [this](std::uint32_t f) -> const FileFacts& { return facts_of(f); },
            out_);
        WorkspaceLinks links;
        if (request_.mentions != 0) {
            links = read_links(root_, sources_.enough_told);
            out_.links_unread = links.unread;
            out_.stagings = std::move(links.stagings);
            std::ranges::copy_if(links.all, std::back_inserter(links_), [&](const auto& link) {
                return now(link.to) == link.to; // else the link is what has to change
            });
        }
        for (std::uint32_t f = 0; f < files.size(); ++f) {
            if (sources_.expired && sources_.expired()) {
                out_.unread = files.size() - f;
                break;
            }
            const bool may = !files[f]->is_config() && imports_files(files[f]->language());
            if (may && !follow(f, files[f]->path, facts_of(f), [&] { return sources_.text(f); })) {
                out_.drifted = f;
                break;
            }
        }
        for (std::uint32_t d = 0; const auto& draft : request_.drafts) {
            follow(static_cast<std::uint32_t>(files.size()) + d++, draft.path, *draft.facts,
                   [&] { return std::optional(draft.text); });
        }
        for (const auto& file : out_.files) {
            const auto& path = file.file < files.size()
                                   ? files[file.file]->path
                                   : request_.drafts[file.file - files.size()].path;
            if (std::ranges::find(out_.path_edits, path, &MovePlan::PathEdits::path) !=
                out_.path_edits.end()) {
                users.refuse(path, 1, "source and config edits overlap");
                return std::move(out_);
            }
        }
        std::ranges::stable_sort(
            out_.open, {}, [](const OpenImport& each) { return std::pair(each.file, each.line); });
        if (!out_.drifted && out_.unread == 0) {
            own_paths();
        }
        if (!out_.drifted && out_.unread == 0 && request_.mentions != 0) {
            find_mentions(
                snap_, root_, layouts_, links_, request_,
                [this](std::uint32_t f) -> const FileFacts& { return facts_of(f); },
                sources_.enough_told, out_);
            tell_links(links.all, request_, out_);
        }
        return std::move(out_);
    }

private:
    /// The snapshot, once both layouts have its files.
    const indexer::IndexSnapshot& filled() {
        for (const auto& path : request_.beside) {
            add(path);
        }
        for (const auto& draft : request_.drafts) {
            add(draft.path);
        }
        for (const auto& file : snap_.files()) {
            add(file->path);
        }
        for (const auto& file : snap_.files()) {
            if (!file->is_config() && file->extracted->summary().sets_autoload) {
                before_.read_autoload(file->path, file->extracted->surface());
                after_.read_autoload(now(file->path), file->extracted->surface());
            }
        }
        return snap_;
    }

    void add(const std::string& path) {
        before_.add(path);
        after_.add(now(path));
    }

    std::string now(std::string_view path) const { return path_after(moves_, path); }

    const FileFacts& facts_of(std::uint32_t file) const {
        const auto here = read_here_.find(file);
        return here == read_here_.end() ? sources_.facts(file) : here->second;
    }

    /// Reads the files that move, or may import what does, and that the index left out for a line
    /// that is too long: a bundle, or a source with an icon in it. Their runtime reads them all the
    /// same. Those that are left out for something else are told. False: the plan is at its end.
    bool read_unread() {
        const auto& files = snap_.files();
        const UnreadImports imports(snap_, layouts_);
        for (std::uint32_t f = 0; f < files.size(); ++f) {
            const auto& file = *files[f];
            if (file.is_config() || import_style(file.language()) == ImportStyle::none ||
                indexer::why_unread(file).empty()) {
                continue;
            }
            if (sources_.expired && sources_.expired()) {
                out_.unread = files.size() - f;
                return false;
            }
            const auto text = sources_.text(f);
            if (!text) {
                out_.drifted = f;
                return false;
            }
            const auto& none = file.extracted->facts();
            if (now(file.path) == file.path &&
                !imports.may_be_in(file.language(), none, file.path, *text)) {
                continue;
            }
            if (none.skip != analysis::extract::SkipReason::minified) {
                out_.not_read.push_back({file.path, 0, indexer::why_unread(file)});
                continue;
            }
            const auto* language = snap_.languages().find(file.language());
            read_here_.emplace(f, read_definitions(snap_.languages(), *language, *text).facts);
        }
        return true;
    }

    void own_paths() {
        const auto& files = snap_.files();
        for (std::uint32_t f = 0; f < files.size(); ++f) {
            const auto& file = *files[f];
            if (now(file.path) == file.path) {
                continue;
            }
            const auto text = file.is_config() ? std::optional(file.config) : sources_.text(f);
            if (!text) {
                out_.drifted = f;
                return;
            }
            const auto* facts = file.is_config() ? nullptr : &facts_of(f);
            if ((sources_.expired && sources_.expired()) ||
                !find_own_paths(layouts_, root_, {file.path, *text, facts}, sources_.expired,
                                out_.own)) {
                out_.unread = files.size() - f;
                return;
            }
        }
    }

    /// Lists the import, once for a line.
    static void tell(std::vector<OpenImport>& list, std::uint32_t file, const FileFacts& facts,
                     std::uint32_t row, std::string_view text, std::string why) {
        const auto& range = facts.imports.range[row];
        if (list.empty() || list.back().file != file || list.back().line != range.start_line + 1 ||
            list.back().why != why) {
            const auto begin = text.rfind('\n', range.bytes.begin) + 1; // npos + 1 is 0
            list.push_back({file, range.start_line + 1, shown_line(text, begin), std::move(why)});
        }
    }

    /// Has the imports of `file`, which is at `path`, lead where they have to. False: its text is
    /// not to be had.
    template <class Text>
    bool follow(std::uint32_t file, const std::string& path, const FileFacts& facts,
                const Text& text) {
        const auto style = import_style(facts.language);
        if (style == ImportStyle::none) {
            return true;
        }
        const auto stale = leads_.stale_in(facts, path, style);
        if (stale.empty()) {
            return true;
        }
        auto its = text();
        if (!its) {
            return false;
        }
        const auto* language = snap_.languages().find(facts.language);
        edit(file, path, *language, *std::move(its), stale, style);
        return true;
    }

    void edit(std::uint32_t file, const std::string& path,
              const analysis::parse::Language& language, std::string text,
              const std::vector<Stale>& stale, ImportStyle style) {
        const auto there = now(path);
        // Of this text, the references too, which the index may not have at hand.
        const auto read = read_definitions(snap_.languages(), language, text);
        const auto& facts = read.facts;
        PythonUses uses(layouts_, facts, text, path);
        IncludeGuards guards(layouts_, facts, text, path);
        DisjointEdits edits;
        std::map<std::uint32_t, std::vector<Lead>> due; // of the rows that change
        for (const auto& each : stale) {
            if (each.what != Stale::What::broken) {
                tell(each.what == Stale::What::ahead ? out_.ahead : out_.may_be, file, facts,
                     each.row, text, {});
                continue;
            }
            auto why = each.why;
            std::vector<TextEdit> own;
            std::vector<Lead> leads{each.expected};
            if (why.empty() && style == ImportStyle::python) {
                auto python = python_edit(facts, each.row, text, path, there, layouts_, uses);
                why = std::move(python.why);
                own = std::move(python.edits);
                leads.clear();
                for (auto& named : python.named) {
                    leads.push_back({std::move(named), {}});
                }
                if (leads.size() == 1 && leads[0].files.empty()) {
                    leads[0].at = each.expected.at;
                }
            } else if (why.empty()) {
                why = respelling_.respell(facts, each, text, path, style, guards, own);
            }
            if (why.empty() && !edits.add(own)) {
                why = "its new text and that of another import would be in one place";
            }
            if (!why.empty()) {
                tell(out_.open, file, facts, each.row, text, std::move(why));
                continue;
            }
            due.emplace(each.row, std::move(leads));
        }
        if (due.empty()) {
            return;
        }
        // An import that no edit is for has to lead there too: then it was right as it is.
        auto made = edits.all();
        if (const auto wrong = misread(read, path, text, made, due, language, style);
            !wrong.empty()) {
            for (const auto& [row, leads] : due) { // they are written together or not at all
                tell(out_.open, file, facts, row, text, wrong);
            }
        } else if (!made.empty()) {
            out_.files.push_back({file, std::move(text), std::move(made)});
        }
    }

    /// Reads the text with `edits` as the index will, and resolves what it imports: why one of
    /// `due` does not lead where it has to. Empty: each does, and the file parses as it did.
    std::string misread(const Definitions& read, std::string_view importer, std::string_view before,
                        const std::vector<TextEdit>& edits,
                        const std::map<std::uint32_t, std::vector<Lead>>& due,
                        const analysis::parse::Language& language, ImportStyle style) const {
        const auto text = apply_edits(before, edits);
        const auto then = read_definitions(snap_.languages(), language, text);
        if (then.syntax_errors > read.syntax_errors) {
            return "with the new text of this file's imports it would not parse";
        }
        const auto wrong = [&](std::uint32_t row) {
            return "the new text of the import in line " +
                   std::to_string(read.facts.imports.range[row].start_line + 1) +
                   " is not read as the file it is for";
        };
        const auto there = now(importer);
        std::uint32_t at = 0; // in `then`
        for (std::uint32_t row = 0; row < read.facts.imports.size(); ++row) {
            const auto changed = due.find(row);
            const std::size_t rows = changed == due.end() ? 1 : changed->second.size();
            for (std::size_t i = 0; i < rows; ++i, ++at) {
                if (at >= then.facts.imports.size()) {
                    return wrong(row);
                }
                if (changed == due.end()) {
                    continue; // as it was, or told
                }
                const auto taken = analysis::resolve::taken_names(then.facts, at);
                const auto& want = changed->second[i];
                const auto import = Leads::text_of(then.facts, at, there, taken);
                if (!leads_.same(Leads::lead(after_, import, style, !want.at.empty()), want, import,
                                 style)) {
                    return wrong(row);
                }
            }
        }
        return at == then.facts.imports.size() ? std::string{} : wrong(due.begin()->first);
    }

    const indexer::IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    const MoveRequest& request_;
    const std::vector<PathMove>& moves_;
    const MoveSources& sources_;
    std::map<std::uint32_t, FileFacts> read_here_;
    ProjectConfig project_;
    ProjectConfig project_after_;
    ImportFiles before_;
    ImportFiles after_;
    Layouts layouts_;
    MovedNames names_;
    std::vector<WorkspaceLink> links_;
    Leads leads_;
    Respelling respelling_;
    MovePlan out_;
};

} // namespace

MovePlan plan_move(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                   const MoveRequest& request, const MoveSources& sources) {
    auto before = read_project(snap, root, request);
    auto after = moved_project(snap, before, request.moves);
    MovePlan plan;
    PathUsers users{root, request.moves, sources, plan};
    read_path_users(users, before, after);
    if (plan.refusal) {
        return plan;
    }
    return Planner(snap, root, request, sources, std::move(before), std::move(after),
                   std::move(plan))
        .run();
}

} // namespace ulsp::edit
