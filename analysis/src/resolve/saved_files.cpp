// The files of a workspace that a cache saved (Saved), read as a change comes by them.
#include "analysis/resolve/family.hpp"
#include "engine/core/error.hpp"
#include "imports.hpp"
#include "outcome.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "shared_packages.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

/// Whether the files of `language` have, by the names in them, what Workspace::join_those_with
/// brings: whom they include or inherit (FileRecord::mixins), and what they write of others.
bool under_names(std::string_view language) {
    return writes_from_anywhere(language) || language == "php";
}

/// What `record` adds to the tables that nothing saved of `file` leads to: an answer would miss
/// the file. Empty where that is nothing.
std::string_view not_saved(const Saved& saved, FileId file, const FileRecord& record) {
    const auto& facts = record.surface();
    if (sets_autoload(facts) && !saved.sets_autoload(file)) {
        return "where constants are loaded from";
    }
    if (std::ranges::any_of(facts.tests.kind, extract::provides) && !saved.provides(file)) {
        return "what a framework hands on";
    }
    if (package_key(facts.package) != saved.package(file)) {
        return "its package";
    }
    if ((!record.mixins.empty() || !record.mixed_into.empty() || !record.member_writes.empty() ||
         !record.class_bases.empty()) &&
        !under_names(record.language)) {
        return "whom it inherits, or whose members it writes";
    }
    if ((!record.folded.empty() || !record.rust_moved.empty() || c_family(facts.language) ||
         found_by_no_name(facts)) &&
        !saved.found_by_no_name(file)) {
        return "what no name of it leads to";
    }
    return {};
}

void check_saved(const Saved& saved, FileId file, const FileRecord& record) {
    if (const auto what = not_saved(saved, file, record); !what.empty()) {
        throw core::InvariantError("resolve::FileRecords",
                                   "'" + std::string(saved.path(file)) + "' says " +
                                       std::string(what) +
                                       ", and nothing that was saved of it does",
                                   "say of a file what its facts say (resolve::Saved)");
    }
}

/// The saved files of `key` in `waiting`, which are none from now on.
template <class Map, class Key>
std::vector<FileId> taken(Map& waiting, const Key& key) {
    const auto at = waiting.find(key);
    if (at == waiting.end()) {
        return {};
    }
    auto files = std::move(at->second);
    waiting.erase(at);
    return files;
}

} // namespace

std::unique_ptr<FileRecord> FileRecords::read(FileId file) {
    if (ws_.saved == nullptr || file >= ws_.saved->files()) {
        return std::make_unique<FileRecord>();
    }
    const auto& saved = *ws_.saved;
    const auto path = saved.path(file);
    auto resolution = saved.resolution(file);
    auto record = std::make_unique<FileRecord>(build_record(ws_, saved.facts(file), path));
    const auto imports = record->surface().imports.size();
    if (resolution.imports.size() != imports) {
        throw core::InvariantError("resolve::FileRecords",
                                   std::to_string(resolution.imports.size()) +
                                       " import resolutions for the " + std::to_string(imports) +
                                       " imports of '" + std::string(path) + "'",
                                   "attach the resolutions saved beside the facts");
    }
    check_saved(saved, file, *record);
    record->imports = std::move(resolution.imports);
    index_imports(ws_, *record);
    record->import_stems = std::move(resolution.import_stems);
    record->consulted.reserve(resolution.consulted.size());
    for (const auto& name : resolution.consulted) {
        record->consulted.push_back(ws_.strings.intern(name));
    }
    std::ranges::sort(record->consulted);
    const auto again = std::ranges::unique(record->consulted);
    record->consulted.erase(again.begin(), again.end());
    record->edges = PackedEdges(resolution.edges);
    record->parked = resolution.parked;
    record->over_cap = resolution.over_cap;
    record->external = resolution.external;
    return record;
}

void Workspace::attach(std::shared_ptr<const Saved> workspace) {
    if (saved != nullptr || files.end() != 0) {
        throw core::InvariantError("resolve::Workspace::attach",
                                   "the workspace has " + std::to_string(files.end()) +
                                       " files already",
                                   "attach what a cache saved before anything else");
    }
    saved = std::move(workspace);
    const auto count = saved->files();
    records.resize(count);
    joined.assign(count, false);
    files.expect(count);
    for (FileId file = 0; file < count; ++file) {
        if (files.add(saved->path(file)) != file) {
            throw core::InvariantError("resolve::Workspace::attach",
                                       "'" + std::string(saved->path(file)) + "' is there twice",
                                       "save each file once");
        }
    }
    cargo.files_changed();
    strings.also_finds([this](std::string_view name) {
        return saved->knows(name) || joins.of_package.contains(package_key(name)) ||
               joins.of_class.contains(name);
    });
    names.attach(*saved);
    reverse.attach(*saved);
    for (FileId file = 0; file < count; ++file) {
        if (const auto path = files.path(file); is_swift_manifest(path)) {
            files.declare(paths::dirname(path),
                          swift_declared_targets(saved->facts(file)->surface(), path));
        }
        if (saved->sets_autoload(file)) {
            autoload.set(file, Autoload::settings_of(saved->facts(file)->surface()));
        }
        const auto speech = language(file);
        learn_autoload(*this, speech);
        if (saved->found_by_no_name(file)) {
            join(file);
            continue;
        }
        if (under_names(speech)) {
            joins.under_names.push_back(file);
        }
        if (saved->provides(file)) {
            joins.providing.push_back(file);
        }
        const auto& receivers = rules_of(*this, speech).receivers;
        if (const auto package = saved->package(file);
            package != 0 && receivers.unseen_names == extract::UnseenNames::package) {
            joins.of_package[package].push_back(file);
        }
        if (const auto& ending = receivers.elsewhere.file_class) {
            joins.of_class[resolve::file_class(saved->path(file), *ending)].push_back(file);
        }
    }
}

std::string_view Workspace::language(FileId file) const {
    const auto* record = records.known(file);
    return record != nullptr                           ? std::string_view(record->language)
           : saved != nullptr && file < saved->files() ? program_of(saved->language(file))
                                                       : std::string_view{};
}

void Workspace::join(FileId file) {
    if (file >= joined.size() || joined[file]) {
        return;
    }
    joined[file] = true;
    const auto& record = records[file];
    names.add_beside(file, record);
    cpp_names.add(strings, file, record);
    member_writes.add(file, record);
    rust.moves(file, !record.rust_moved.empty());
}

void Workspace::join_those_with(Sid name) {
    while (join_one_with(name)) {
    }
}

std::optional<FileId> Workspace::join_one_with(Sid name) {
    if (saved == nullptr) {
        return std::nullopt;
    }
    const auto text = strings.str(name);
    auto& next = joins.looked_to[name];
    while (next < joins.under_names.size()) {
        const auto file = joins.under_names[next++];
        if (!joined[file] && saved->may_have(file, text)) {
            join(file);
            return file;
        }
    }
    return std::nullopt;
}

std::span<const Inclusion> Workspace::included(Sid family, Sid name) {
    names.reads.note(name, "included");
    join_those_with(name);
    return names.included(family, name);
}

std::span<const Inclusion> Workspace::mixed_into(Sid name) {
    names.reads.note(name, "mixed_into");
    join_those_with(name);
    return names.mixed_into(name);
}

std::span<const SymRef> Workspace::providers(Sid family, Sid name) {
    names.reads.note(name, "providers");
    // Not by the name: every test that is handed a `client` has it, and few files provide one.
    for (const auto file : std::exchange(joins.providing, {})) {
        join(file);
    }
    return names.providers(family, name);
}

std::span<const FileId> Workspace::in_package(Sid package) {
    for (const auto file : taken(joins.of_package, package_key(strings.str(package)))) {
        join(file);
    }
    return names.in_package(package);
}

std::span<const FileId> Workspace::file_class(Sid name) {
    names.reads.note(name, "file_class");
    for (const auto file : taken(joins.of_class, strings.str(name))) {
        join(file);
    }
    return names.file_class(name);
}

} // namespace ulsp::analysis::resolve
