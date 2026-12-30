#include "definition_readers.hpp"

#include "imports.hpp"
#include "invalidation.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;

/// As many as Lookup::global looks through.
constexpr std::size_t kLookedThrough = std::size_t{4} * kCandidateCap;
/// More files than this at once, or that import one, are not looked at one by one.
constexpr std::size_t kMostImporters = 512;
/// Nor are more names of one file looked for in every other.
constexpr std::size_t kMostSought = 64;

/// How often each name is defined in the one or the other, whichever is more.
FlatMap<std::string_view, std::size_t> definitions(const extract::FileFacts* before,
                                                   const extract::FileFacts* after) {
    FlatMap<std::string_view, std::size_t> most;
    for (const auto* facts : {before, after}) {
        if (facts == nullptr) {
            continue;
        }
        FlatMap<std::string_view, std::size_t> of;
        for (const auto name : facts->defs.name) {
            ++of[facts->str(name)];
        }
        for (const auto& [name, count] : of) {
            auto& known = most[name];
            known = std::max(known, count);
        }
    }
    return most;
}

/// Adds the files that both have: of `id` one is most of a repository, the other a few.
void add_common(const FlatSet<FileId>& one, const FlatSet<FileId>& other, FlatSet<FileId>& dirty) {
    const auto& few = one.size() < other.size() ? one : other;
    const auto& many = one.size() < other.size() ? other : one;
    for (const auto file : few) {
        if (many.contains(file)) {
            dirty.insert(file);
        }
    }
}

} // namespace

void pass_on(Workspace& ws, FileId importer, std::optional<FileId> file, PassedOn& out) {
    const auto& record = ws.records[importer];
    const auto& facts = record.surface();
    const auto& im = facts.imports;
    const bool known = file && record.imports.size() == im.size();
    const auto holders = module_holders(facts);
    out.all = out.all || (!known && !holders.empty());
    std::vector<std::string_view> bound;
    std::vector<std::uint32_t> places;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (known && std::ranges::find(record.imports[i].targets, *file) ==
                         record.imports[i].targets.end()) {
            continue;
        }
        out.all = out.all || (exports_import(facts, i) && exports_all(facts, i));
        out.all = out.all || std::ranges::any_of(holders, [&](std::uint32_t d) {
                      return hands_on_module(facts, d, facts.str(im.spec[i]));
                  });
        for (std::uint32_t k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            places.push_back(k);
            bound.push_back(facts.str(im.bound_names[k]));
        }
    }
    if (bound.empty()) {
        return;
    }
    const auto seen =
        record.reexports ? std::vector<bool>(bound.size(), true) : seen_from_outside(facts, bound);
    for (std::size_t b = 0; b < bound.size(); ++b) {
        if (seen[b]) {
            const auto there = facts.str(im.exported_names[places[b]]);
            // `* as api`, and what does not say what of the module it is.
            out.all = out.all || there.empty() || there == extract::kWholeModule;
            out.names.insert(ws.strings.intern(there));
            out.names.insert(ws.strings.intern(bound[b])); // what its default is called, likely
        }
    }
}

const PassedOn& EditedFiles::passed_on(Workspace& ws) {
    for (const auto file : std::exchange(unread_, {})) {
        if (ws.files.live(file)) {
            pass_on(ws, file, std::nullopt, passed_on_);
        }
    }
    return passed_on_;
}

bool DefinitionReaders::of(const Workspace& ws, std::string_view language) {
    return ws.languages.family(language) == "javascript";
}

DefinitionReaders::Others& DefinitionReaders::others(Sid name) {
    const auto [at, fresh] = others_.try_emplace(name);
    if (fresh) {
        auto& out = at->second;
        for (const auto& e : ws_.names.by_name(name)) { // thousands, and as many files may come
            if (e.ref.file != file_ && ++out.definitions > kLookedThrough) {
                break;
            }
        }
        const auto& here = here_ ? *here_ : here_.emplace(definitions(before_, after_));
        const auto known = here.find(ws_.strings.str(name));
        out.here = known == here.end() ? 0 : known->second;
    }
    return at->second;
}

bool DefinitionReaders::type_or_value(Sid name) {
    auto& known = others(name).type_or_value;
    if (!known) {
        const auto family = ws_.records[file_].family;
        known = std::ranges::any_of(ws_.names.by_name(name), [&](const auto& e) {
            return e.ref.file != file_ && e.family == family &&
                   (extract::names_type(e.kind) || extract::holds_value(e.kind));
        });
    }
    return *known;
}

bool DefinitionReaders::may_seek() {
    return ws_.saved == nullptr || ++sought_ <= kMostSought;
}

bool DefinitionReaders::written_anyway(Sid name) {
    if (asked(name).empty()) {
        return true;
    }
    auto& known = others(name).written;
    return known ? *known : known.emplace(may_seek() && written_by_two(ws_, name, file_));
}

bool DefinitionReaders::doubted(Sid owner) {
    const auto [at, fresh] = doubted_.try_emplace(owner);
    if (fresh) {
        at->second = !may_seek() || kin_in_doubt(ws_, file_, owner);
    }
    return at->second;
}

const FlatSet<FileId>& DefinitionReaders::asked(Sid name) {
    const auto [at, fresh] = asked_.try_emplace(name);
    if (fresh) {
        ws_.reverse.dependents_of_name(name, at->second);
    }
    return at->second;
}

const FlatSet<FileId>& DefinitionReaders::alike(Sid whole) {
    const auto [at, fresh] = alike_.try_emplace(whole);
    if (fresh) {
        for (const auto& e : ws_.names.by_qname(whole)) {
            if (e.ref.file != file_ && extract::owns_members(e.kind)) {
                at->second.insert(e.ref.file);
            }
        }
    }
    return at->second;
}

bool DefinitionReaders::add(const extract::FileFacts& facts, std::uint32_t def, bool script,
                            FlatSet<FileId>& dirty) {
    const auto& defs = facts.defs;
    const auto kind = defs.kind[def];
    if (!extract::callable(kind) && !extract::holds_value(kind)) {
        return false; // what a type is called says more: who has it, what is below it
    }
    if (facts.ambient_module(def) != kNone) {
        return false; // an import of `bun` names no file
    }
    const auto name = ws_.strings.intern(facts.str(defs.name[def]));
    const auto& there = others(name);
    if (extract::holds_value(kind) && !type_or_value(name)) {
        return false; // the first of a name some class has for a base (written_elsewhere)
    }
    const bool crowded = there.definitions > kLookedThrough;
    const auto parent = defs.parent[def];
    if (parent == kNone) {
        // `x.run()` may mean any function called so, a bare `run` only one that every file has: of
        // a script, or of a `declare global`.
        const bool everywhere = script || defs.visibility[def] == extract::Visibility::global;
        return (crowded || (!extract::callable(kind) && !everywhere)) && add_importing(name, dirty);
    }
    const bool local = nested_in_body(facts, def);
    if (!crowded && !(local && there.definitions + there.here <= kLookedThrough)) {
        return false;
    }
    const auto owner = ws_.strings.intern(facts.str(defs.name[parent]));
    if (extract::names_type(defs.kind[parent])) {
        if (!written_anyway(name) && doubted(owner)) {
            return false;
        }
        add_common(asked(name), asked(owner), dirty);
        return true;
    }
    // One name for two things: what another file has under it, and says is a class.
    const auto& elsewhere = alike(ws_.strings.intern(facts.str(defs.qualified_name[parent])));
    // A body hides what it declares, and not the members of a type that is written there or in
    // front of it: `make().scene` is one (holder_in_place).
    const bool member = kind == extract::DefKind::field || kind == extract::DefKind::method;
    if (!local || member || !elsewhere.empty()) {
        add_common(asked(name), asked(owner), dirty);
    }
    add_common(asked(name), elsewhere, dirty);
    return true;
}

const FlatSet<FileId>& DefinitionReaders::importers() {
    if (!importers_) {
        importers_ = find_importers();
    }
    return *importers_;
}

FlatSet<FileId> DefinitionReaders::find_importers() {
    if (before_ == nullptr) { // it is new, and so is its id: no import was resolved to it
        return {};
    }
    std::vector<FileId> files;
    if (ws_.saved != nullptr && file_ < ws_.saved->files()) {
        ws_.saved->add_importers(file_, files);
    }
    FlatSet<FileId> waiting;
    for (const auto stem : file_stems(ws_.files.path(file_), ws_.files)) {
        ws_.reverse.dependents_of_stem(stem, waiting);
    }
    for (const auto file : waiting) {
        const auto* record = ws_.records.known(file);
        if (record != nullptr && std::ranges::any_of(record->imports, [&](const auto& import) {
                return std::ranges::find(import.targets, file_) != import.targets.end();
            })) {
            files.push_back(file);
        }
    }
    FlatSet<FileId> out(files.begin(), files.end());
    if (out.size() > kMostImporters) {
        passed_on_.all = true;
        return out;
    }
    for (const auto file : out) {
        if (ws_.files.live(file)) {
            pass_on(ws_, file, file_, passed_on_);
        }
    }
    return out;
}

bool DefinitionReaders::add_importing(Sid name, FlatSet<FileId>& dirty) {
    const auto told = [&](const PassedOn& passed) {
        return passed.all || passed.names.contains(name);
    };
    if (ws_.edited.files().size() > kMostImporters || told(ws_.edited.passed_on(ws_))) {
        return false;
    }
    const auto& through = importers(); // fills passed_on_
    if (told(passed_on_)) {
        return false;
    }
    add_common(asked(name), through, dirty);
    add_common(asked(name), ws_.edited.files(), dirty);
    return true;
}

} // namespace ulsp::analysis::resolve
