#include "engine/edit/move_plan.hpp"

#include "edit/move_leads.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
#include "engine/edit/definition_guard.hpp"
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
using analysis::extract::Span;
using analysis::resolve::ImportFiles;
using analysis::resolve::ImportText;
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
                       return file && !snap_.files()[*file]->is_config() ? &sources_.facts(*file)
                                                                         : nullptr;
                   }},
          names_(filled(), root, layouts_, request), leads_(layouts_, root, names_) {}

    MovePlan run() {
        const auto& files = snap_.files();
        for (std::uint32_t f = 0; f < files.size(); ++f) {
            if (!files[f]->is_config() && now(files[f]->path) != files[f]->path) {
                out_.refusal =
                    place_refusal(sources_.facts(f), files[f]->path, now(files[f]->path), layouts_);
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
            const auto stale = leads_.stale_in(sources_.facts(f), files[f]->path, style);
            if (!stale.empty() && !edit(f, stale, style)) {
                out_.drifted = f;
                break;
            }
        }
        if (!out_.drifted && out_.unread == 0) {
            own_paths();
        }
        if (!out_.drifted && out_.unread == 0 && request_.mentions != 0) {
            find_mentions(snap_, root_, layouts_, request_, sources_.enough_told, out_);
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
                find_own_paths(layouts_, root_, file.path, *text, &sources_.facts(f), out_.own);
            } else {
                out_.drifted = f;
                return;
            }
        }
    }

    /// The include directory that finds an import of C and moves itself: the build says it.
    std::string moved_include_directory(const StaleImport& import) const {
        const auto& dirs = project_.include_dirs_for(import.was.importer);
        const auto dir = std::ranges::find_if(dirs, [&](const std::string& each) {
            return joined(each, import.was.spec) == import.target;
        });
        const bool beside =
            joined(directory_of(import.was.importer), import.was.spec) == import.target;
        return dir == dirs.end() || beside || now(*dir) == *dir ? std::string{} : *dir;
    }

    /// Whether a compiler finds the header by `spelling` as well as it did: where it was by a
    /// directory it is given, not by a guess of ours.
    bool is_included(const StaleImport& import, std::string_view spelling) const {
        const auto was = include_way(import.was.spec, import.was.importer, import.target, project_);
        return include_way(spelling, import.importer, import.now, project_after_) <=
               std::max(was, IncludeWay::directory);
    }

    /// Where the module of import `row` is written: behind a quote, as the last thing of the
    /// statement that is.
    static std::optional<Span> written(const FileFacts& facts, std::uint32_t row,
                                       std::string_view text, std::string_view spec) {
        const auto range = facts.imports.range[row].bytes;
        const auto statement = text.substr(range.begin, range.end - range.begin);
        for (auto at = statement.rfind(spec); at != std::string_view::npos && at != 0;
             at = statement.rfind(spec, at - 1)) {
            const auto end = at + spec.size();
            if (std::string_view("\"'`<").find(statement[at - 1]) != std::string_view::npos &&
                end < statement.size() &&
                std::string_view("\"'`>").find(statement[end]) != std::string_view::npos) {
                return Span{range.begin + static_cast<std::uint32_t>(at),
                            range.begin + static_cast<std::uint32_t>(end)};
            }
        }
        return std::nullopt;
    }

    /// Sass calls a module what its file is called: the name that code below says stays.
    static std::string sass_name(std::string_view path) {
        auto name = name_of(path);
        name = name.substr(0, name.rfind('.'));
        name.remove_prefix(name.starts_with('_') ? 1 : 0);
        return std::string(name == "index" ? name_of(directory_of(path)) : name);
    }

    /// Rewrites `stale` in `edits`; else says why it cannot.
    std::string respell(const FileFacts& facts, const Stale& stale, std::string_view text,
                        std::string_view importer, ImportStyle style,
                        std::vector<TextEdit>& edits) const {
        const auto taken = analysis::resolve::taken_names(facts, stale.row);
        const auto was = Leads::text_of(facts, stale.row, importer, taken);
        const auto path = path_in(was.spec, style);
        const std::string there = now(importer);
        const bool known = stale.was.files.size() == 1;
        if (!known && !stale.was.files.empty()) {
            return "it names several files, which would be in two places";
        }
        StaleImport import{was, there, known ? stale.was.files[0] : stale.was.at,
                           known ? stale.expected.files[0] : stale.expected.at};
        import.was.spec = path;
        if (style == ImportStyle::include && known) {
            if (const auto dir = moved_include_directory(import); !dir.empty()) {
                return "it is found in the include directory " + dir +
                       ", which moves: once the build says the new one, it is right as it is";
            }
        }
        std::vector<std::string> spellings;
        if (!known) { // the same name, from where the file is now
            auto rest = relative_to(directory_of(there), import.now);
            spellings = {rest.empty()                                           ? "."
                         : was.spec.starts_with('.') && !rest.starts_with("..") ? "./" + rest
                                                                                : rest};
        } else {
            spellings = style == ImportStyle::script    ? script_spellings(import, layouts_)
                        : style == ImportStyle::include ? include_spellings(import, layouts_)
                                                        : path_spellings(import, layouts_);
        }
        for (const auto& spelling : spellings) {
            ImportText then = was;
            then.importer = there;
            then.spec = spelling;
            if (!leads_.same(Leads::lead(after_, then, style, !known), stale.expected, then,
                             style) ||
                (style == ImportStyle::script && known && script_names(path, import.target) &&
                 !script_names(spelling, import.now)) ||
                (style == ImportStyle::include && known && !is_included(import, spelling))) {
                continue;
            }
            constexpr std::string_view here = "__DIR__"; // no part of PHP's string
            const auto skip =
                facts.language == "php" && was.spec.starts_with(here) ? here.size() : 0;
            const auto at = written(facts, stale.row, text, was.spec.substr(skip));
            if (!at) {
                return "its text is not one string";
            }
            edits.push_back({at->begin, at->begin + static_cast<std::uint32_t>(path.size() - skip),
                             spelling.substr(skip)});
            const auto range = facts.imports.range[stale.row].bytes;
            const auto statement = text.substr(range.begin, range.end - range.begin);
            if (facts.language == "scss" && known && statement.starts_with("@use") &&
                statement.find(" as ") == std::string_view::npos &&
                sass_name(import.target) != sass_name(import.now)) {
                edits.push_back({at->end + 1, at->end + 1, " as " + sass_name(import.target)});
            }
            return {};
        }
        return "no path that leads to " + import.now + " from here is certain";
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
                why = respell(facts, each, *text, record.path, style, own);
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
    ProjectConfig project_;
    ProjectConfig project_after_;
    ImportFiles before_;
    ImportFiles after_;
    Layouts layouts_;
    MovedNames names_;
    Leads leads_;
    MovePlan out_;
};

} // namespace

MovePlan plan_move(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                   const MoveRequest& request, const MoveSources& sources) {
    return Planner(snap, root, request, sources).run();
}

} // namespace ulsp::edit
