// The files of a workspace that a cache saved (Saved), read as a change comes by them.
#include "analysis/resolve/family.hpp"
#include "engine/core/error.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

/// When a saved file's part in the tables beside its definitions' names has to be in them.
enum class Joins : std::uint8_t {
    /// Its packages, extensions or crates are asked for by whoever resolves, by no name.
    at_once,
    /// When a name is asked for: all of it is under names its facts have (Saved::may_have).
    by_name,
    /// It has none.
    never,
};

/// By the language alone, whose file is not read for it.
Joins joins(std::string_view language) {
    constexpr std::array<std::string_view, 14> plain{
        "bash",     "cmake", "css", "dockerfile", "graphql", "hcl",  "json",
        "markdown", "make",  "nix", "scss",       "sql",     "toml", "yaml"};
    if (std::ranges::find(plain, language) != plain.end()) {
        return Joins::never;
    }
    return writes_from_anywhere(language) ? Joins::by_name : Joins::at_once;
}

/// Whether the file is in a table that no name of its own leads to, and nothing saved of it says
/// so (Saved::sets_autoload, Saved::provides).
bool found_by_no_name(const FileRecord& record) {
    const auto& facts = record.surface();
    return !facts.package.empty() || !record.folded.empty() || !record.rust_moved.empty() ||
           facts.cpp.allocated() || record.file_class.has_value() ||
           std::ranges::any_of(
               facts.defs.modifiers,
               [](extract::Modifiers m) { return (m & extract::modifier::receiver) != 0; }) ||
           std::ranges::any_of(facts.imports.project_wide, [](auto wide) { return wide != 0; });
}

/// Throws where joins() is wrong about the language of `record`, or what is saved of `file`
/// about its facts: an answer would miss the file.
void check_joins(const Saved& saved, FileId file, const FileRecord& record) {
    const std::string path(saved.path(file));
    const bool sets = sets_autoload(record.surface());
    const bool provides = std::ranges::any_of(record.surface().tests.kind, extract::provides);
    if ((sets && !saved.sets_autoload(file)) || (provides && !saved.provides(file))) {
        throw core::InvariantError("resolve::FileRecords",
                                   "'" + path + "' " +
                                       (provides ? "hands on what it was not saved to provide"
                                                 : "has autoload settings it was not saved with"),
                                   "say of a file what its facts say (resolve::Saved)");
    }
    const auto when = joins(record.surface().language);
    const bool under_names = !record.mixins.empty() || !record.mixed_into.empty() ||
                             !record.member_writes.empty() || !record.class_bases.empty();
    if ((when != Joins::at_once && found_by_no_name(record)) ||
        (when == Joins::never && under_names)) {
        throw core::InvariantError("resolve::FileRecords",
                                   "'" + path + "' adds more to the tables than its language does",
                                   "say in joins() (saved_files.cpp) when '" +
                                       record.surface().language + "' files have to be read");
    }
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
    check_joins(saved, file, *record);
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
    strings.also_finds([this](std::string_view name) { return saved->knows(name); });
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
        learn_autoload(*this, language(file));
        if (const auto when = joins(saved->language(file)); when == Joins::at_once) {
            join(file);
        } else {
            joined[file] = when == Joins::never;
            if (saved->provides(file)) {
                providing.push_back(file);
            }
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
    for (auto file = joined_to[name]; file < joined.size(); ++file) {
        if (!joined[file] && saved->may_have(file, text)) {
            join(file);
            joined_to[name] = file + 1;
            return file;
        }
    }
    joined_to[name] = static_cast<FileId>(joined.size());
    return std::nullopt;
}

std::span<const Inclusion> Workspace::included(Sid family, Sid name) {
    join_those_with(name);
    return names.included(family, name);
}

std::span<const Inclusion> Workspace::mixed_into(Sid name) {
    join_those_with(name);
    return names.mixed_into(name);
}

std::span<const SymRef> Workspace::providers(Sid family, Sid name) {
    // Not by the name: every test that is handed a `client` has it, and few files provide one.
    for (const auto file : std::exchange(providing, {})) {
        join(file);
    }
    return names.providers(family, name);
}

} // namespace ulsp::analysis::resolve
