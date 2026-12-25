#include "invalidation.hpp"

#include "imports.hpp"
#include "paths.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <span>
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
std::vector<std::string_view> project_usings(const extract::FileFacts& facts) {
    std::vector<std::string_view> out;
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        if (const auto space = project_namespace(facts, i); !space.empty()) {
            out.push_back(space);
        }
    }
    std::ranges::sort(out);
    return out;
}

std::vector<std::string_view> import_specs(const extract::FileFacts& facts) {
    std::vector<std::string_view> out;
    out.reserve(facts.imports.spec.size());
    for (const auto spec : facts.imports.spec) {
        out.push_back(facts.str(spec));
    }
    std::ranges::sort(out);
    return out;
}

/// The names of `facts`' extensions (modifier::receiver).
void extension_names(const extract::FileFacts& facts, std::vector<std::string_view>& out) {
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if ((facts.defs.modifiers[d] & extract::modifier::receiver) != 0) {
            out.push_back(facts.str(facts.defs.name[d]));
        }
    }
}

/// What an import says, and the namespace or class it says it in.
using OpenImport = std::pair<std::string_view, std::string_view>;

/// The imports that name nothing they bring: C#'s `using X;`, `import x.*`, `require 'x'`, a
/// package's path in Go.
std::map<OpenImport, std::uint32_t> open_imports(const extract::FileFacts& facts) {
    std::map<OpenImport, std::uint32_t> out;
    const auto& imports = facts.imports;
    const auto& defs = facts.defs;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto count = imports.bound_count[i];
        const auto bound = count == 0 ? std::string_view{}
                                      : facts.str(imports.bound_names[imports.first_bound[i]]);
        if (count != 0 && bound != "." && bound != "*") {
            continue;
        }
        const auto around = extract::definition_at(facts, imports.range[i].bytes.begin);
        const auto scope =
            around == extract::kNone ? std::string_view{} : facts.str(defs.qualified_name[around]);
        out.emplace(OpenImport{facts.str(imports.spec[i]), scope}, i);
    }
    return out;
}

/// Whether a declared `type` names something that is defined here.
bool names_ours(const Workspace& ws, std::string_view type) {
    const auto word = [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return c == '_' || byte >= 0x80 || std::isalnum(byte) != 0;
    };
    for (std::size_t i = 0; i < type.size();) {
        const auto from = i;
        while (i < type.size() && word(type[i])) {
            ++i;
        }
        const auto sid = ws.strings.find(type.substr(from, i - from));
        if (from < i && sid && !ws.names.by_name(*sid).empty()) {
            return true;
        }
        i += from == i ? 1U : 0U;
    }
    return false;
}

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
                includes_headers(record) ? include_signature(ws.strings, record, ws.files) : 0,
            .project_usings = project_usings(facts),
            .member_writes = record.member_writes,
            .class_bases = record.class_bases,
            .file_class = record.file_class};
}

void dependents_of_entry(const Workspace& ws, const Entry& entry, FlatSet<FileId>& dirty) {
    const auto name = std::get<0>(entry);
    ws.reverse.dependents_of_name(name, dirty);
    ws.reverse.dependents_of_name(std::get<1>(entry), dirty); // cpp_definition_edges
    if (std::get<extract::DefKind>(entry) != extract::DefKind::module) {
        return;
    }
    // `namespace Acme.Shapes;` is named whole. `Acme.Shapes` in a use of it is a name,
    // `Shapes`, and its receiver.
    const auto whole = ws.strings.str(name);
    const auto dot = whole.find_last_of(".\\:");
    if (dot == std::string_view::npos) {
        return;
    }
    if (const auto last = ws.strings.find(whole.substr(dot + 1))) {
        ws.reverse.dependents_of_name(*last, dirty);
    }
}

void dependents_of_members(const Workspace& ws, std::span<const MemberWrite> writes,
                           std::span<const ClassBase> bases, FlatSet<FileId>& dirty) {
    for (const auto& w : writes) {
        ws.reverse.dependents_of_name(w.member, dirty);
    }
    for (const auto& b : bases) {
        ws.reverse.dependents_of_name(b.klass, dirty);
        ws.reverse.dependents_of_name(b.base, dirty);
    }
}

void dependents_of_project_usings(Workspace& ws, const extract::FileFacts& facts,
                                  FlatSet<FileId>& dirty) {
    for (const auto space : project_usings(facts)) {
        if (const auto sid = ws.strings.find(space)) {
            ws.reverse.dependents_of_name(*sid, dirty);
        }
    }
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

namespace {

/// Whether an import of `id` that names nothing it brings came or went, and brings something
/// of the workspace's. Of C and C++ also whether one moved: it brings it to what is below.
bool brings_otherwise(Workspace& ws, FileId id, const FileSurface& before,
                      const FileSurface& after) {
    const auto& record = ws.records[id];
    if (before.source == nullptr) {
        return false; // new: every name in it is
    }
    if (includes_headers(record)) {
        return before.include_signature != after.include_signature;
    }
    const auto was = open_imports(before.source->surface());
    const auto now = open_imports(record.surface());
    // `record.imports` is still what the file's text before said (Resolver::upsert).
    const bool resolved = record.imports.size() == before.source->surface().imports.size();
    return std::ranges::any_of(was,
                               [&](const auto& each) {
                                   return !now.contains(each.first) &&
                                          (!resolved ||
                                           !record.imports[each.second].targets.empty());
                               }) ||
           std::ranges::any_of(now, [&](const auto& each) {
               return !was.contains(each.first) &&
                      !resolve_statement(ws, record, ws.files.path(id), each.second, nullptr)
                           .targets.empty();
           });
}

/// What such an import brings is in this file's scope, and there its declarations have their
/// bases and their types. Who reads one from another file asked for it by its name, and for
/// what it brought: nobody saw that change.
void dependents_of_open_imports(Workspace& ws, FileId id, const FileSurface& before,
                                const FileSurface& after, FlatSet<FileId>& dirty) {
    if (!brings_otherwise(ws, id, before, after)) {
        return;
    }
    const auto& facts = ws.records[id].surface();
    const auto readers = [&](std::string_view name) {
        if (const auto sid = ws.strings.find(name)) {
            ws.reverse.dependents_of_name(*sid, dirty);
        }
    };
    for (const auto& base : after.bases) {
        readers(std::get<0>(base));
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (!names_ours(ws, facts.str(defs.type[d])) && !names_ours(ws, facts.parameters_of(d))) {
            continue;
        }
        if (defs.parent[d] == extract::kNone) {
            readers(facts.str(defs.name[d]));
        }
        for (auto p = defs.parent[d]; p != extract::kNone; p = defs.parent[p]) {
            readers(facts.str(defs.name[p]));
        }
    }
}

} // namespace

void dependents_of_change(Workspace& ws, FileId id, const FileSurface& before,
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
        dependents_of_entry(ws, e, dirty);
    }
    for (const auto& e : changed(before.cpp_names, after.cpp_names)) {
        ws.reverse.dependents_of_name(std::get<0>(e), dirty);
    }
    if (before.source == nullptr || relabeled ||
        before.include_signature != after.include_signature) {
        dependents_of_includes(ws, id, dirty);
    }
    dependents_of_open_imports(ws, id, before, after, dirty);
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
    // A C# `global using` puts a namespace in scope in every file: whoever asked
    // whether that namespace is (csharp_in_scope) resolves again.
    for (const auto spec : changed(before.project_usings, after.project_usings)) {
        dirty_readers(spec);
    }
    // An extension's receiver is named in its file's scope (extension_receiver): another
    // import there may make it another class's, whatever the names it binds.
    if (before.source && import_specs(before.source->surface()) != import_specs(facts)) {
        std::vector<std::string_view> names;
        extension_names(before.source->surface(), names);
        extension_names(facts, names);
        for (const auto name : names) {
            dirty_readers(name);
        }
    }
    if (before.file_class != after.file_class) {
        for (const auto called : {before.file_class, after.file_class}) {
            if (called) {
                ws.reverse.dependents_of_name(*called, dirty);
            }
        }
    }
    // A class whose bases changed answers member lookups differently:
    // whoever consulted it (or a base it gained or lost) resolves again.
    for (const auto& base : changed(before.bases, after.bases)) {
        dirty_readers(std::get<0>(base));
        dirty_readers(std::get<1>(base));
    }
    dependents_of_members(ws, changed(before.member_writes, after.member_writes),
                          changed(before.class_bases, after.class_bases), dirty);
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
}

namespace {

/// Whether `waiting`, which waits for one of `stems`, resolves again now that the files of
/// those stems came or went. `through`: gains the stems of an import that resolves otherwise,
/// where other files may have looked through it.
bool resolves_again(Workspace& ws, FileId waiting, const FlatSet<std::string_view>& stems,
                    FlatSet<std::string_view>& through) {
    const auto& record = ws.records[waiting];
    const auto& facts = record.surface();
    const auto path = ws.files.path(waiting);
    if (record.imports.size() != facts.imports.size()) {
        return true; // new itself: not resolved yet
    }
    if (record.language == "rust" || record.language == "kotlin") {
        return true; // a path in its code asks for files as an import does
    }
    if (const auto subject = subject_base(paths::basename(path));
        subject && stems.contains(paths::stem(*subject))) {
        return true; // a test, of the file that came or went
    }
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
    bool moved = false;
    FlatSet<Sid> consulted;
    for (std::uint32_t i = 0; i < facts.imports.size() && (shows || !moved); ++i) {
        const auto spec = facts.str(facts.imports.spec[i]);
        auto spelled = import_stems(spec);
        std::ranges::move(entry_stems(record.language, path, spec, ws.config),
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
        for (const auto& stem : spelled) {
            if (shows) {
                through.insert(*stems.find(stem));
            }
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
        const auto own = file_stems(path);
        stems.insert(own.begin(), own.end());
    }
    FlatSet<FileId> waiting;
    for (const auto stem : stems) {
        ws.reverse.dependents_of_stem(stem, waiting);
    }
    FlatSet<std::string_view> through;
    for (const auto file : waiting) {
        if (resolves_again(ws, file, stems, through)) {
            dirty.insert(file);
        }
    }
    for (const auto& path : paths) {
        const auto own = file_stems(path);
        if (std::ranges::any_of(own, [&](auto stem) { return through.contains(stem); })) {
            for (const auto stem : own) {
                ws.reverse.dependents_of_stem(stem, dirty);
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
