#include "invalidation.hpp"

#include "paths.hpp"

#include <algorithm>
#include <iterator>
#include <tuple>

namespace ulsp::analysis::resolve {
namespace {

bool includes(const Workspace& ws, FileId importer, FileId header) {
    return std::ranges::any_of(ws.records[importer].imports, [&](const ImportResolution& imp) {
        return std::ranges::find(imp.targets, header) != imp.targets.end();
    });
}

/// An #include in `importer` spells the header's name, whatever it resolved
/// to last time: the header may have just arrived, or shadow another.
bool spells(const Workspace& ws, FileId importer, std::string_view header) {
    const auto& facts = ws.records[importer].surface();
    return std::ranges::any_of(facts.imports.spec, [&](extract::StrRef spec) {
        return paths::basename(facts.str(spec)) == paths::basename(header);
    });
}

bool includes_headers(const FileRecord& record) {
    return record.live && (record.language == "cpp" || record.language == "c");
}

template <class T>
std::vector<T> changed(const std::vector<T>& before, const std::vector<T>& after) {
    std::vector<T> out;
    std::ranges::set_symmetric_difference(before, after, std::back_inserter(out));
    return out;
}

} // namespace

namespace {

// A C++ namespace opened twice in one file is there as it was opened once:
// another file asks whether a namespace exists, never which block opens it.
// What an include, a using or an `#if` comes after is include_signature's.
std::vector<Entry> entries_seen(const FileRecord& record) {
    auto out = entries(record);
    if (record.language == "cpp" && record.surface().cpp->conditionals.empty()) {
        const auto again = std::ranges::unique(out, [](const Entry& a, const Entry& b) {
            return a == b && std::get<extract::DefKind>(a) == extract::DefKind::module;
        });
        out.erase(again.begin(), again.end());
    }
    return out;
}

} // namespace

FileSurface surface_of(Workspace& ws, const FileRecord& record) {
    const auto& facts = record.surface();
    return {.source = record.source,
            .language = record.language,
            .entries = entries_seen(record),
            .reexports = reexports_of(ws.strings, facts),
            .imports = import_bindings(facts),
            .bases = inheritance(facts),
            .parameters = keyword_parameters(facts),
            .cpp_names = cpp_name_set(ws.strings, record),
            .include_signature =
                includes_headers(record) ? include_signature(ws.strings, record, ws.files) : 0};
}

void dependents_of_includes(Workspace& ws, FileId id, FlatSet<FileId>& dirty) {
    if (!includes_headers(ws.records[id])) {
        return;
    }
    FlatSet<FileId> seen{id};
    std::vector<FileId> pending{id};
    while (!pending.empty()) {
        const auto header = pending.back();
        pending.pop_back();
        const auto path = ws.files.path(header);
        FlatSet<FileId> importers;
        ws.reverse.dependents_of_stem(paths::stem(path), importers);
        for (const auto importer : importers) {
            if (includes_headers(ws.records[importer]) && !seen.contains(importer) &&
                (includes(ws, importer, header) || (header == id && spells(ws, importer, path)))) {
                seen.insert(importer);
                pending.push_back(importer);
                dirty.insert(importer);
            }
        }
    }
}

void dependents_of_change(Workspace& ws, FileId id, const FileSurface& before, bool existed,
                          FlatSet<FileId>& dirty) {
    const auto& record = ws.records[id];
    const auto& facts = record.surface();
    const auto path = ws.files.path(id);
    const auto after = surface_of(ws, record);
    // A `.h` whose text made it C++, or C again: the same names answer by the
    // other language's rules.
    const bool relabeled = before.source != nullptr && before.language != after.language;
    if (relabeled) {
        for (const auto* entries : {&before.entries, &after.entries}) {
            for (const auto& e : *entries) {
                ws.reverse.dependents_of_name(std::get<0>(e), dirty);
            }
        }
    }
    for (const auto& e : changed(before.entries, after.entries)) {
        ws.reverse.dependents_of_name(std::get<0>(e), dirty);
        ws.reverse.dependents_of_name(std::get<1>(e), dirty); // cpp_definition_edges
    }
    for (const auto& e : changed(before.cpp_names, after.cpp_names)) {
        ws.reverse.dependents_of_name(std::get<0>(e), dirty);
    }
    if (before.source == nullptr || relabeled ||
        before.include_signature != after.include_signature) {
        dependents_of_includes(ws, id, dirty);
    }
    detail::watch_java_bases(ws, record, before.source.get(), dirty);
    const auto& package = facts.package;
    if (!package.empty() && (!before.source || before.source->surface().package != package)) {
        ws.reverse.dependents_of_name(record.package, dirty);
    }
    if (before.source && before.source->surface().package != package) {
        if (!before.source->surface().package.empty()) {
            ws.reverse.dependents_of_name(ws.strings.intern(before.source->surface().package),
                                          dirty);
        }
        record.by_name.for_each_name([&](Sid name) { ws.reverse.dependents_of_name(name, dirty); });
    }
    const auto dirty_readers = [&](std::string_view name) {
        if (const auto sid = ws.strings.find(name)) {
            ws.reverse.dependents_of_name(*sid, dirty);
        }
    };
    // A name it imports now comes from elsewhere: a lookup made through this
    // file's scope (a Tier 3 member path, a callee's declared type) named
    // it, so whoever consulted that name resolves again.
    for (const auto& binding : changed(before.imports, after.imports)) {
        dirty_readers(std::get<0>(binding));
        dirty_readers(std::get<1>(binding));
    }
    // A class whose bases changed answers member lookups differently:
    // whoever consulted it (or a base it gained or lost) resolves again.
    for (const auto& base : changed(before.bases, after.bases)) {
        dirty_readers(std::get<0>(base));
        dirty_readers(std::get<1>(base));
    }
    // A keyword label consulted its own text: it binds again when the
    // parameter it names appears, disappears, moves or changes eligibility.
    for (const auto& parameter : changed(before.parameters, after.parameters)) {
        dirty_readers(std::get<1>(parameter));
    }
    if (after.reexports != before.reexports) {
        FlatSet<Sid> reexported;
        if (before.source) {
            reexported_names(ws, path, before.language, before.source->surface(), reexported);
        }
        reexported_names(ws, path, record.language, facts, reexported);
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    if (!existed) {
        for (const auto stem : file_stems(path)) {
            ws.reverse.dependents_of_stem(stem, dirty);
        }
    }
}

} // namespace ulsp::analysis::resolve
