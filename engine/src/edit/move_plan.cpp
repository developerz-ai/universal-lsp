#include "engine/edit/move_plan.hpp"

#include "edit/move_respell.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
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
        if (file->is_config() && ProjectConfig::is_config(file->path)) {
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
            const MoveRequest& request, const MoveSources& sources)
        : snap_(snap), root_(root), request_(request), moves_(request.moves), sources_(sources),
          project_(read_project(snap, root, request)),
          project_after_(moved_project(snap, project_, moves_)),
          before_(snap.languages(), project_), after_(snap.languages(), project_after_),
          layouts_{snap.languages(),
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
          names_(filled(), root, layouts_, request), leads_(layouts_, root, names_),
          respelling_(layouts_, leads_) {}

    MovePlan run() {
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
        for (std::uint32_t f = 0; f < files.size(); ++f) {
            if (sources_.expired && sources_.expired()) {
                out_.unread = files.size() - f;
                break;
            }
            const auto style = import_style(files[f]->language());
            if (files[f]->is_config() || style == ImportStyle::none) {
                continue;
            }
            const auto stale = leads_.stale_in(facts_of(f), files[f]->path, style);
            if (!stale.empty() && !edit(f, stale, style)) {
                out_.drifted = f;
                break;
            }
        }
        if (!out_.drifted && out_.unread == 0) {
            own_paths();
        }
        if (!out_.drifted && out_.unread == 0 && request_.mentions != 0) {
            find_mentions(
                snap_, root_, layouts_, request_,
                [this](std::uint32_t f) -> const FileFacts& { return facts_of(f); },
                sources_.enough_told, out_);
        }
        return std::move(out_);
    }

private:
    /// The snapshot, once both layouts have its files.
    const indexer::IndexSnapshot& filled() {
        for (const auto& path : request_.beside) {
            add(path);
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

    /// What a text that imports something that moves has in it, but for one that says it by a name
    /// of a package or an alias.
    std::vector<std::string> words() const {
        std::vector<std::string> out;
        for (const auto& move : moves_) {
            auto name = name_of(move.from);
            if (snap_.file_index(move.from)) {
                name = name.substr(0, name.rfind('.'));
                const bool of_directory = name == "index" || name == "__init__" || name == "_index";
                name = of_directory ? name_of(directory_of(move.from)) : name;
                name.remove_prefix(name.starts_with('_') ? 1 : 0); // a partial of Sass
            }
            out.emplace_back(name);
        }
        return out;
    }

    /// Reads the files that move, or may import what does, and that the index left out for a line
    /// that is too long: a bundle, or a source with an icon in it. Their runtime reads them all the
    /// same. Those that are left out for something else are told. False: the plan is at its end.
    bool read_unread() {
        const auto& files = snap_.files();
        const auto named = words();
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
            if (now(file.path) == file.path &&
                std::ranges::none_of(named, [&](const std::string& name) {
                    return text->find(name) != std::string::npos;
                })) {
                continue;
            }
            if (file.extracted->facts().skip != analysis::extract::SkipReason::minified) {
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
            if (sources_.expired && sources_.expired()) {
                out_.unread = files.size() - f;
                return;
            }
            if (file.is_config()) {
                find_own_paths(layouts_, root_, file.path, file.config, nullptr, out_.own);
            } else if (const auto text = sources_.text(f)) {
                find_own_paths(layouts_, root_, file.path, *text, &facts_of(f), out_.own);
            } else {
                out_.drifted = f;
                return;
            }
        }
    }

    /// Lists the import, once for a line.
    static void tell(std::vector<OpenImport>& list, std::uint32_t file, const FileFacts& facts,
                     std::uint32_t row, std::string_view text, std::string why) {
        constexpr std::size_t longest = 160;
        const auto& range = facts.imports.range[row];
        const auto begin = text.rfind('\n', range.bytes.begin) + 1; // npos + 1 is 0
        auto line = core::one_line(std::string(text.substr(begin, text.find('\n', begin) - begin)));
        line.erase(0, std::min(line.find_first_not_of(" \t"), line.size()));
        if (list.empty() || list.back().file != file || list.back().line != range.start_line + 1 ||
            list.back().why != why) {
            list.push_back({file, range.start_line + 1,
                            std::string(core::utf8::head(line, longest)), std::move(why)});
        }
    }

    /// False: its text is not to be had.
    bool edit(std::uint32_t file, const std::vector<Stale>& stale, ImportStyle style) {
        auto text = sources_.text(file);
        if (!text) {
            return false;
        }
        const auto& record = *snap_.files()[file];
        const auto* language = snap_.languages().find(record.language());
        const auto there = now(record.path);
        // Of this text, the references too, which the index may not have at hand.
        const auto read = read_definitions(snap_.languages(), *language, *text);
        const auto& facts = read.facts;
        std::vector<TextEdit> edits;
        std::map<std::uint32_t, std::vector<Lead>> due; // of the rows that change
        for (const auto& each : stale) {
            if (each.what != Stale::What::broken) {
                tell(each.what == Stale::What::ahead ? out_.ahead : out_.may_be, file, facts,
                     each.row, *text, {});
                continue;
            }
            auto why = each.why;
            std::vector<TextEdit> own;
            std::vector<Lead> leads{each.expected};
            if (why.empty() && style == ImportStyle::python) {
                auto python = python_edit(facts, each.row, *text, record.path, there, layouts_);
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
                why = respelling_.respell(facts, each, *text, record.path, style, own);
            }
            if (!why.empty()) {
                tell(out_.open, file, facts, each.row, *text, std::move(why));
                continue;
            }
            due.emplace(each.row, std::move(leads));
            for (auto& one : own) { // two imports of one module say one thing of its uses
                const bool there_already = std::ranges::any_of(edits, [&](const TextEdit& e) {
                    return e.begin == one.begin && e.end == one.end && e.text == one.text &&
                           one.begin != one.end;
                });
                if (!there_already) {
                    edits.push_back(std::move(one));
                }
            }
        }
        if (edits.empty()) {
            return true;
        }
        if (const auto wrong = misread(facts, record.path, *text, edits, due, *language, style)) {
            tell(out_.open, file, facts, *wrong, *text,
                 "its new text is not read as the file it is for");
            return true;
        }
        out_.files.push_back({file, std::move(*text), std::move(edits)});
        return true;
    }

    /// Reads the text with `edits` as the index will, and resolves what it imports: the first row
    /// of the file before that does not lead where it has to.
    std::optional<std::uint32_t> misread(const FileFacts& facts, std::string_view importer,
                                         std::string_view before,
                                         const std::vector<TextEdit>& edits,
                                         const std::map<std::uint32_t, std::vector<Lead>>& due,
                                         const analysis::parse::Language& language,
                                         ImportStyle style) const {
        const auto then = read_definitions(snap_.languages(), language, apply_edits(before, edits));
        const auto there = now(importer);
        std::uint32_t at = 0; // in `then`
        for (std::uint32_t row = 0; row < facts.imports.size(); ++row) {
            const auto changed = due.find(row);
            const std::size_t rows = changed == due.end() ? 1 : changed->second.size();
            for (std::size_t i = 0; i < rows; ++i, ++at) {
                if (at >= then.facts.imports.size()) {
                    return row;
                }
                if (changed == due.end()) {
                    continue; // as it was, or told
                }
                const auto taken = analysis::resolve::taken_names(then.facts, at);
                const auto& want = changed->second[i];
                const auto text = Leads::text_of(then.facts, at, there, taken);
                if (!leads_.same(Leads::lead(after_, text, style, !want.at.empty()), want, text,
                                 style)) {
                    return row;
                }
            }
        }
        return at == then.facts.imports.size() ? std::nullopt : std::optional(due.begin()->first);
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
    Leads leads_;
    Respelling respelling_;
    MovePlan out_;
};

} // namespace

MovePlan plan_move(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                   const MoveRequest& request, const MoveSources& sources) {
    return Planner(snap, root, request, sources).run();
}

} // namespace ulsp::edit
