#include "invalidation.hpp"

#include "definition_readers.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "provided_as.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <map>
#include <span>
#include <tuple>

namespace ulsp::analysis::resolve {
namespace {

bool includes(Workspace& ws, FileId importer, FileId header) {
    return std::ranges::any_of(ws.records[importer].imports, [&](const ImportResolution& imp) {
        return std::ranges::find(imp.targets, header) != imp.targets.end();
    });
}

/// An #include in `importer` spells the header's name, whatever it resolved
/// to last time: the header may have just arrived, or shadow another.
bool spells(Workspace& ws, FileId importer, std::string_view header) {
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
bool names_ours(Workspace& ws, std::string_view type) {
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

std::vector<PlacedEntry> entries_seen(const FileRecord& record) {
    auto out = entries(record);
    if (record.language == "cpp" && record.surface().cpp->conditionals.empty()) {
        const auto again = std::ranges::unique(out, [](const PlacedEntry& a, const PlacedEntry& b) {
            return a.entry == b.entry &&
                   std::get<extract::DefKind>(a.entry) == extract::DefKind::module;
        });
        out.erase(again.begin(), again.end());
    }
    return out;
}

} // namespace

static std::vector<Sid> mixin_names(const FileRecord& record) {
    std::vector<Sid> out;
    std::ranges::transform(record.mixins, std::back_inserter(out), &std::pair<Sid, BaseRow>::first);
    std::ranges::sort(out);
    return out;
}

FileSurface surface_of(Workspace& ws, const FileRecord& record) {
    const auto& facts = record.surface();
    return {.source = record.source,
            .language = record.language,
            .entries = entries_seen(record),
            .reexports = reexports_of(ws.strings, facts),
            .kept = record.kept,
            .imports = import_bindings(facts),
            .bases = inheritance(facts),
            .parameters = keyword_parameters(facts),
            .cpp_names = cpp_name_set(ws.strings, record),
            .include_signature =
                includes_headers(record) ? include_signature(ws.strings, record, ws.files) : 0,
            .project_usings = project_usings(facts),
            .member_writes = record.member_writes,
            .class_bases = record.class_bases,
            .mixins = mixin_names(record),
            .file_class = record.file_class};
}

namespace {

/// Adds whoever asked for a name to the dirty files, once: ten thousand members of a file may
/// be called `id`, and ten thousand files ask for one.
class Askers {
public:
    Askers(Workspace& ws, FlatSet<FileId>& dirty) : ws_(ws), dirty_(dirty) {}

    void add(Sid name) {
        if (told_.insert(name).second) {
            ws_.reverse.dependents_of_name(name, dirty_);
        }
    }

    void add(std::string_view name) {
        if (const auto sid = ws_.strings.find(name)) {
            add(*sid);
        }
    }

private:
    Workspace& ws_;
    FlatSet<FileId>& dirty_;
    FlatSet<Sid> told_;
};

/// Whoever asked by a name `entry` answers to: its own, the whole one, and for a
/// namespace declared as `A.B` its last part.
void add_askers(Workspace& ws, const Entry& entry, Askers& askers) {
    const auto name = std::get<0>(entry);
    askers.add(name);
    askers.add(std::get<1>(entry)); // cpp_definition_edges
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
    askers.add(whole.substr(dot + 1));
}

} // namespace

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

namespace {

const extract::FileFacts* facts_of(const FileSurface& surface) {
    return surface.source ? &surface.source->surface() : nullptr;
}

/// Whether DefinitionReaders tells of a change from `before` to `after`.
bool told_apart(const Workspace& ws, const FileSurface& before, const FileSurface& after) {
    return std::ranges::all_of(
        std::array{facts_of(before), facts_of(after)}, [&](const auto* facts) {
            return facts == nullptr || DefinitionReaders::of(ws, facts->language);
        });
}

/// Those of the definitions `before` and `after` do not both have, and of the members they
/// write.
void dependents_of_definitions(Workspace& ws, const FileSurface& before, const FileSurface& after,
                               DefinitionReaders& readers, Askers& askers, FlatSet<FileId>& dirty) {
    const auto* was = facts_of(before);
    const auto* now = facts_of(after);
    const bool known = told_apart(ws, before, after);
    const auto one_side = [&](const extract::FileFacts* facts, std::span<const PlacedEntry> its,
                              std::span<const PlacedEntry> others) {
        std::vector<PlacedEntry> only;
        std::ranges::set_difference(its, others, std::back_inserter(only), {}, &PlacedEntry::entry,
                                    &PlacedEntry::entry);
        for (const auto& [entry, def] : only) {
            if (!known || !readers.add(*facts, def, std::get<kScript>(entry), dirty)) {
                add_askers(ws, entry, askers);
            } else if (std::get<1>(entry) != std::get<0>(entry)) {
                askers.add(std::get<1>(entry));
            }
        }
    };
    one_side(was, before.entries, after.entries);
    one_side(now, after.entries, before.entries);
    auto writes = changed(before.member_writes, after.member_writes);
    std::erase_if(writes, [&](const MemberWrite& write) {
        return known && readers.written_anyway(write.member);
    });
    // Whoever asked who may write one of them, or what is above and below one of these classes
    // (written_elsewhere).
    for (const auto& write : writes) {
        askers.add(write.member);
    }
    for (const auto& base : changed(before.class_bases, after.class_bases)) {
        askers.add(base.klass);
        askers.add(base.base);
    }
}

} // namespace

void dependents_of_definitions(Workspace& ws, FileId id, FlatSet<FileId>& dirty) {
    const auto& record = ws.records[id];
    FileSurface before;
    before.source = record.source;
    before.entries = entries(record);
    before.member_writes = record.member_writes;
    before.class_bases = record.class_bases;
    DefinitionReaders readers(ws, id, &record.surface(), nullptr);
    Askers askers(ws, dirty);
    dependents_of_definitions(ws, before, {}, readers, askers, dirty);
}

void dependents_of_change(Workspace& ws, FileId id, const FileSurface& before,
                          FlatSet<FileId>& dirty) {
    const auto& record = ws.records[id];
    const auto& facts = record.surface();
    const auto path = ws.files.path(id);
    const auto after = surface_of(ws, record);
    // A `.h` whose text made it C++, or C again: the same names answer by the
    // other language's rules.
    const bool relabeled = before.source != nullptr && before.language != after.language;
    Askers askers(ws, dirty);
    if (relabeled) {
        for (const auto* entries : {&before.entries, &after.entries}) {
            for (const auto& e : *entries) {
                askers.add(std::get<0>(e.entry));
            }
        }
    }
    DefinitionReaders readers(ws, id, facts_of(before), &facts);
    dependents_of_definitions(ws, before, after, readers, askers, dirty);
    for (const auto& e : changed(before.cpp_names, after.cpp_names)) {
        askers.add(std::get<0>(e));
    }
    if (before.source == nullptr || relabeled ||
        before.include_signature != after.include_signature) {
        dependents_of_includes(ws, id, dirty);
    }
    dependents_of_open_imports(ws, id, before, after, dirty);
    const auto& package = facts.package;
    if (!package.empty() && (!before.source || before.source->surface().package != package)) {
        askers.add(record.package);
    }
    if (before.source && before.source->surface().package != package) {
        if (!before.source->surface().package.empty()) {
            askers.add(ws.strings.intern(before.source->surface().package));
        }
        record.by_name.for_each_name([&](Sid name) { askers.add(name); });
    }
    // A name it imports now comes from elsewhere: a lookup made through this
    // file's scope (a Tier 3 member path, a callee's declared type) named it.
    const auto& shared = rules_of(ws, record.language).provider_files;
    dependents_of_bindings(ws, facts_of(before), facts, changed(before.imports, after.imports),
                           std::ranges::find(shared, paths::basename(path)) != shared.end(), dirty);
    // And who is handed what this file imports (Providers::to_all) asked for it by the file.
    if (before.imports != after.imports ||
        (before.source && import_specs(before.source->surface()) != import_specs(facts))) {
        askers.add(std::string_view(brought_by(path)));
    }
    dependents_of_statements(ws, id, facts_of(before), facts, dirty);
    // A C# `global using` puts a namespace in scope in every file: whoever asked
    // whether that namespace is (csharp_in_scope) resolves again.
    for (const auto spec : changed(before.project_usings, after.project_usings)) {
        askers.add(spec);
    }
    // An extension's receiver is named in its file's scope (extension_receiver): another
    // import there may make it another class's, whatever the names it binds.
    if (before.source && import_specs(before.source->surface()) != import_specs(facts)) {
        std::vector<std::string_view> names;
        extension_names(before.source->surface(), names);
        extension_names(facts, names);
        for (const auto name : names) {
            askers.add(name);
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
        askers.add(std::get<0>(base));
        askers.add(std::get<1>(base));
    }
    // Who asked which classes have it (Overrides::of_mixins) did so by its last name.
    for (const auto name : changed(before.mixins, after.mixins)) {
        askers.add(name);
    }
    // A keyword label consulted its own text: it binds again when the
    // parameter it names appears, disappears, moves or changes eligibility.
    for (const auto& parameter : changed(before.parameters, after.parameters)) {
        askers.add(std::get<1>(parameter));
    }
    const bool known = told_apart(ws, before, after);
    // What `export` is put on, or taken off, goes before what an `export *` has, or no more.
    for (const auto name : changed(before.kept, after.kept)) {
        if (!known || !readers.add_importing(name, dirty)) {
            askers.add(name);
        }
    }
    if (after.reexports != before.reexports) {
        FlatSet<Sid> reexported;
        // A barrel hands on thousands of names, and one statement of it changed.
        std::vector<std::string> kept;
        if (known || record.language == "python") { // whose lines say all that there is to it
            auto was = before.reexports;
            auto now = after.reexports;
            std::ranges::sort(was);
            std::ranges::sort(now);
            if (was != now) { // else their order did
                std::ranges::set_intersection(was, now, std::back_inserter(kept));
            }
        }
        if (before.source) {
            reexported_names(ws, path, before.language, before.source->surface(), reexported, kept);
        }
        reexported_names(ws, path, record.language, facts, reexported, kept);
        for (const auto name : reexported) {
            if (!known || !readers.add_importing(name, dirty)) {
                askers.add(name);
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
