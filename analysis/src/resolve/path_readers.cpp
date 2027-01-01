// Who resolves again when files come or go: whose imports name another file for it, and who
// looked through one of those.
#include "definition_readers.hpp"
#include "imports.hpp"
#include "invalidation.hpp"
#include "lua_modules.hpp"
#include "paths.hpp"
#include "provided_as.hpp"
#include "python_exports.hpp"
#include "synthesize.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

namespace {

bool leads_through(const extract::FileFacts& facts, std::uint32_t row,
                   const FlatSet<std::string_view>& modules);
void readers_of_imports(Workspace& ws, FileId file, FlatSet<FileId>& dirty);
bool waits_for_more(const FileRecord& record, const std::vector<std::string>& stems,
                    const FlatSet<Sid>& names);

/// The files that came or went.
struct Moved {
    FlatSet<std::string_view> stems;
    FlatSet<std::string_view> modules;      // what Python calls them
    std::vector<std::string_view> packages; // the folders of an `__init__.py`
};

/// Whether `waiting`, which waits for one of the stems, resolves again now that the files of
/// those stems came or went. `through`: gains the stems of an import that resolves otherwise,
/// where other files may have looked through it. `dirty`: those that did, where it is known who.
bool resolves_again(Workspace& ws, FileId waiting, const Moved& those,
                    FlatSet<std::string_view>& through, FlatSet<FileId>& dirty) {
    const auto& stems = those.stems;
    const auto& record = ws.records[waiting];
    const auto& facts = record.surface();
    const auto path = ws.files.path(waiting);
    const bool python = record.language == "python";
    if (python && record.imports.size() != facts.imports.size()) {
        readers_of_imports(ws, waiting, dirty);
        return true; // new itself: not resolved yet
    }
    if (record.language == "rust" || record.language == "kotlin") {
        return true; // a path in its code asks for files as an import does
    }
    const bool told = python || DefinitionReaders::of(ws, record.language);
    // Lua: the functions that it adds to a table of another file, whoever has that from there.
    const bool hands_on = record.reexports || !added_to(facts).empty();
    // Given in this batch: `record.imports` is still what the text before it said, or nothing.
    const bool given = !python && (record.imports.size() != facts.imports.size() ||
                                   ws.edited.files().contains(waiting));
    if (given && (record.imports.empty() || !(told || hands_on))) {
        return true; // it resolves again, and nobody looked through it
    }
    // A test, of the file that came or went. Its imports may say more, to others.
    const auto subject = subject_base(paths::basename(path));
    bool moved = given || (subject && stems.contains(paths::stem(*subject)));
    // Which of them it waits for, and whether an import of its own spells it. No set: a
    // monorepo has a thousand files that wait for a `src`.
    using Awaited = std::pair<std::string_view, bool>;
    std::vector<Awaited> awaited;
    for (const std::string_view stem : record.import_stems) {
        if (stems.contains(stem)) {
            awaited.emplace_back(stem, false);
        }
    }
    std::ranges::sort(awaited);
    const auto again = std::ranges::unique(awaited);
    awaited.erase(again.begin(), again.end());
    // Which folder above a module of Python is a package says where an import of it is looked for.
    const auto package = std::ranges::lower_bound(awaited, "__init__", {}, &Awaited::first);
    const bool all = python && package != awaited.end() && package->first == "__init__" &&
                     std::ranges::any_of(those.packages, [&](std::string_view folder) {
                         return paths::within(path, folder);
                     });
    if (python && package != awaited.end() && package->first == "__init__") {
        package->second = true;
    }
    bool leads = false;
    FlatSet<std::string_view> moved_specs;
    FlatSet<Sid> consulted;
    std::vector<std::string> named_stems;
    std::vector<FileId> led_to; // before, by an import that hands on all of them
    for (std::uint32_t i = 0; i < facts.imports.size() && (hands_on || told || !moved); ++i) {
        const auto spec = facts.str(facts.imports.spec[i]);
        auto spelled = import_stems(spec);
        std::ranges::move(entry_stems(record.language, path, spec, ws),
                          std::back_inserter(spelled));
        std::erase_if(spelled, [&](const std::string& stem) { return !stems.contains(stem); });
        if (spelled.empty() && !all) {
            continue;
        }
        for (const auto& stem : spelled) {
            const auto at = std::ranges::lower_bound(awaited, stem, {}, &Awaited::first);
            if (at != awaited.end() && at->first == stem) {
                at->second = true;
            }
        }
        auto now = resolve_statement(ws, record, path, i, &named_stems);
        detail::watch_import(ws, record.language, spec, now, consulted);
        leads = leads || (python && leads_through(facts, i, those.modules));
        if (!given && now == record.imports[i]) {
            continue;
        }
        if (!given && !python && std::ranges::binary_search(record.star_exports, i)) {
            const auto& was = record.imports[i].targets;
            led_to.insert(led_to.end(), was.begin(), was.end());
        }
        moved = true;
        leads = leads || python;
        moved_specs.insert(spec);
        // Who asks for a name in a Python module says so of its imports, but of what a star brings.
        const bool shows = python ? exports_all(facts, i) : record.reexports;
        for (const auto& stem : spelled) {
            if (shows) {
                through.insert(*stems.find(stem));
            }
        }
    }
    if (given && !moved_specs.empty() && !record.star_exports.empty()) {
        for (const auto& import : record.imports) { // which of them had the star is not told
            led_to.insert(led_to.end(), import.targets.begin(), import.targets.end());
        }
    }
    if (told && !moved_specs.empty()) {
        // What the file it finds now defines, its readers did not know who looks for through
        // this one (DefinitionReaders).
        auto bindings = import_bindings(facts);
        std::erase_if(bindings, [&](const ImportBinding& binding) {
            return !moved_specs.contains(std::get<1>(binding));
        });
        dependents_of_bindings(ws, python ? &facts : nullptr, facts, bindings, false, dirty);
        for (const auto d : module_holders(facts)) {
            if (std::ranges::any_of(moved_specs, [&](std::string_view spec) {
                    return hands_on_module(facts, d, spec);
                })) {
                ws.reverse.dependents_of_name(record.def_name[d], dirty);
            }
        }
    }
    if (hands_on && !moved_specs.empty()) {
        // By the names that it has from there now, and had: nobody waits for a file that another
        // one names.
        FlatSet<Sid> reexported;
        reexported_names(ws, path, record.language, facts, reexported);
        for (const auto file : led_to) {
            shown_names(ws, file, reexported);
        }
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    if (leads) {
        readers_of_imports(ws, waiting, dirty);
    }
    // A stem no import of its own spells is one a lookup asked for: ask again.
    return moved || leads || !std::ranges::all_of(awaited, &Awaited::second) ||
           waits_for_more(record, named_stems, consulted);
}

/// Whether the imports of `record`, asked again, came to what they were by another way: by a file
/// or a name that nobody would tell it of from then on.
bool waits_for_more(const FileRecord& record, const std::vector<std::string>& stems,
                    const FlatSet<Sid>& names) {
    FlatSet<std::string_view> waits_for;
    if (!stems.empty()) {
        waits_for.insert(record.import_stems.begin(), record.import_stems.end());
    }
    return std::ranges::any_of(
               stems, [&](const std::string& stem) { return !waits_for.contains(stem); }) ||
           std::ranges::any_of(names, [&](Sid name) {
               return !std::ranges::binary_search(record.consulted, name);
           });
}

/// Python: whether import `row` leads otherwise by one of `modules` though it names what it did:
/// `import shop.tills` binds `shop`, whose `__init__.py` came.
bool leads_through(const extract::FileFacts& facts, std::uint32_t row,
                   const FlatSet<std::string_view>& modules) {
    const auto& im = facts.imports;
    if (im.bound_count[row] == 0 || im.exported_names[im.first_bound[row]].length != 0) {
        return false; // `from shop.tills import open`
    }
    const auto spec = facts.str(im.spec[row]);
    for (std::size_t from = 0, dot = spec.find('.'); dot != std::string_view::npos;
         from = dot + 1, dot = spec.find('.', from)) {
        if (modules.contains(spec.substr(from, dot - from))) {
            return true;
        }
    }
    return false;
}

/// Python: who asked where the imports of `file` lead, or how its statements bind a name that is
/// a file of the package too, once one of them leads elsewhere.
void readers_of_imports(Workspace& ws, FileId file, FlatSet<FileId>& dirty) {
    const auto path = ws.files.path(file);
    const auto readers = [&](const std::string& key) {
        if (const auto asked = ws.strings.find(key)) {
            ws.reverse.dependents_of_name(*asked, dirty);
        }
    };
    readers(brought_by(path));
    readers(imports_of(path));
    readers(runs_of(path));
    const auto& facts = ws.records[file].surface();
    for (std::uint32_t i = 0; paths::stem(path) == "__init__" && i < facts.imports.size(); ++i) {
        for (const auto& word : import_stems(facts.str(facts.imports.spec[i]))) {
            readers(binding_of(word, path)); // which the statement runs (TopBinding::By::file)
        }
        const auto& im = facts.imports;
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            readers(binding_of(facts.str(im.exported_names[k]), path));
        }
    }
    ws.python_ran.emplace_back(file, std::vector<FileId>{});
}

/// Python: `run` of a package may be its file run.py, which came or went at `path`, whatever else
/// the package has by the name (PythonModules::beside).
void readers_of_package(Workspace& ws, std::string_view path, FlatSet<FileId>& dirty) {
    const auto module = paths::stem(path) == "__init__" ? paths::dirname(path) : path;
    const auto name = paths::stem(module);
    const auto folder = paths::dirname(module);
    const auto package = (folder.empty() ? "" : std::string(folder) + "/") + "__init__.py";
    if (const auto asked = ws.strings.find(binding_of(name, package))) {
        ws.reverse.dependents_of_name(*asked, dirty);
    }
    const auto file = ws.files.find(path);
    if (file && module != path) { // whatever imports a file of the package runs it
        ws.python_ran.emplace_back(*file, std::vector<FileId>{});
    }
    const auto own = ws.files.find(package);
    const auto asked = ws.strings.find(name);
    if (!own || !asked) {
        return;
    }
    FlatSet<FileId> all;
    ws.reverse.dependents_of_name(*asked, all);
    if (all.contains(*own)) {
        dirty.insert(*own);
    }
    if (const auto& r = ws.records[*own]; file && !r.module_words->find(*asked).empty()) {
        ws.python_ran.emplace_back(*file, std::vector<FileId>{}); // a star of the package runs it
    }
}

} // namespace

void dependents_of_paths(Workspace& ws, std::span<const std::string> paths,
                         FlatSet<FileId>& dirty) {
    Moved those;
    for (const auto& path : paths) {
        const auto own = file_stems(path, ws.files);
        those.stems.insert(own.begin(), own.end());
        if (paths::extension(path) != ".py") {
            continue;
        }
        readers_of_package(ws, path, dirty);
        const bool package = paths::stem(path) == "__init__";
        those.modules.insert(paths::stem(package ? paths::dirname(path) : path));
        if (package) {
            those.packages.push_back(paths::dirname(path));
        }
    }
    FlatSet<FileId> waiting;
    for (const auto stem : those.stems) {
        ws.reverse.dependents_of_stem(stem, waiting);
    }
    FlatSet<std::string_view> through;
    for (const auto file : waiting) {
        if (resolves_again(ws, file, those, through, dirty)) {
            dirty.insert(file);
        }
    }
    for (const auto& path : paths) {
        const auto own = file_stems(path, ws.files);
        if (std::ranges::any_of(own, [&](auto stem) { return through.contains(stem); })) {
            for (const auto stem : own) {
                ws.reverse.dependents_of_stem(stem, dirty);
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
