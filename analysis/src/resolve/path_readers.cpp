// Who resolves again when files come or go: whose imports name another file for it, and who
// looked through one of those.
#include "definition_readers.hpp"
#include "imports.hpp"
#include "invalidation.hpp"
#include "paths.hpp"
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

/// Whether `waiting`, which waits for one of `stems`, resolves again now that the files of
/// those stems came or went. `through`: gains the stems of an import that resolves otherwise,
/// where other files may have looked through it. `dirty`: those that did, where it is known who.
bool resolves_again(Workspace& ws, FileId waiting, const FlatSet<std::string_view>& stems,
                    FlatSet<std::string_view>& through, FlatSet<FileId>& dirty) {
    const auto& record = ws.records[waiting];
    const auto& facts = record.surface();
    const auto path = ws.files.path(waiting);
    if (record.imports.size() != facts.imports.size()) {
        return true; // new itself: not resolved yet
    }
    if (record.language == "rust" || record.language == "kotlin") {
        return true; // a path in its code asks for files as an import does
    }
    // A test, of the file that came or went. Its imports may say more, to others.
    const auto subject = subject_base(paths::basename(path));
    bool moved = subject && stems.contains(paths::stem(*subject));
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
    // An `import` in Python brings a name in for other modules too.
    const bool shows = record.reexports || record.language == "python";
    const bool told = DefinitionReaders::of(ws, record.language);
    FlatSet<std::string_view> moved_specs;
    FlatSet<Sid> consulted;
    for (std::uint32_t i = 0; i < facts.imports.size() && (shows || told || !moved); ++i) {
        const auto spec = facts.str(facts.imports.spec[i]);
        auto spelled = import_stems(spec);
        std::ranges::move(entry_stems(record.language, path, spec, ws),
                          std::back_inserter(spelled));
        std::erase_if(spelled, [&](const std::string& stem) { return !stems.contains(stem); });
        if (spelled.empty()) {
            continue;
        }
        for (const auto& stem : spelled) {
            const auto at = std::ranges::lower_bound(awaited, stem, {}, &Awaited::first);
            if (at != awaited.end() && at->first == stem) {
                at->second = true;
            }
        }
        auto now = resolve_statement(ws, record, path, i, nullptr);
        detail::watch_import(ws, record.language, spec, now, consulted);
        if (now == record.imports[i]) {
            continue;
        }
        moved = true;
        moved_specs.insert(spec);
        for (const auto& stem : spelled) {
            if (shows) {
                through.insert(*stems.find(stem));
            }
        }
    }
    if (told && !moved_specs.empty()) {
        // What the file it finds now defines, its readers did not know who looks for through
        // this one (DefinitionReaders).
        auto bindings = import_bindings(facts);
        std::erase_if(bindings, [&](const ImportBinding& binding) {
            return !moved_specs.contains(std::get<1>(binding));
        });
        dependents_of_bindings(ws, nullptr, facts, bindings, dirty);
        for (const auto d : module_holders(facts)) {
            if (std::ranges::any_of(moved_specs, [&](std::string_view spec) {
                    return hands_on_module(facts, d, spec);
                })) {
                ws.reverse.dependents_of_name(record.def_name[d], dirty);
            }
        }
        FlatSet<Sid> reexported;
        if (record.reexports) {
            reexported_names(ws, path, record.language, facts, reexported);
        }
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    // A stem no import of its own spells is one a lookup asked for: ask again.
    return moved || !std::ranges::all_of(awaited, &Awaited::second);
}

} // namespace

void dependents_of_paths(Workspace& ws, std::span<const std::string> paths,
                         FlatSet<FileId>& dirty) {
    FlatSet<std::string_view> stems;
    for (const auto& path : paths) {
        const auto own = file_stems(path, ws.files);
        stems.insert(own.begin(), own.end());
    }
    FlatSet<FileId> waiting;
    for (const auto stem : stems) {
        ws.reverse.dependents_of_stem(stem, waiting);
    }
    FlatSet<std::string_view> through;
    for (const auto file : waiting) {
        if (resolves_again(ws, file, stems, through, dirty)) {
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
