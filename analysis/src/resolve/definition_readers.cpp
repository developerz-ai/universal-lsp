#include "definition_readers.hpp"

#include "imports.hpp"
#include "invalidation.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;

/// As many as Lookup::global looks through.
constexpr std::size_t kLookedThrough = std::size_t{4} * kCandidateCap;
/// More files than this at once, or that import one, are not looked at one by one.
constexpr std::size_t kMostImporters = 512;

std::size_t called(const extract::FileFacts* facts, std::string_view name) {
    return facts == nullptr ? 0
                            : static_cast<std::size_t>(std::ranges::count_if(
                                  facts->defs.name,
                                  [&](extract::StrRef each) { return facts->str(each) == name; }));
}

} // namespace

bool DefinitionReaders::of(const Workspace& ws, std::string_view language) {
    return ws.languages.family(language) == "javascript";
}

DefinitionReaders::Others& DefinitionReaders::others(Sid name) {
    const auto [at, fresh] = others_.try_emplace(name);
    if (fresh) {
        auto& out = at->second;
        const auto family = ws_.records[file_].family;
        for (const auto& e : ws_.names.by_name(name)) {
            if (e.ref.file != file_) {
                ++out.definitions;
                out.type_or_value = out.type_or_value ||
                                    (e.family == family &&
                                     (extract::names_type(e.kind) || extract::holds_value(e.kind)));
            }
        }
        const auto text = ws_.strings.str(name);
        out.here = std::max(called(before_, text), called(after_, text));
    }
    return at->second;
}

bool DefinitionReaders::written_anyway(Sid name) {
    auto& known = others(name).written;
    if (!known) {
        known = written_by_two(ws_, name, file_);
    }
    return *known;
}

const FlatSet<FileId>& DefinitionReaders::asked(Sid name) {
    const auto [at, fresh] = asked_.try_emplace(name);
    if (fresh) {
        ws_.reverse.dependents_of_name(name, at->second);
    }
    return at->second;
}

void DefinitionReaders::add_asked_both(Sid name, Sid owner, FlatSet<FileId>& dirty) {
    const auto& through = asked(owner);
    for (const auto file : asked(name)) {
        if (through.contains(file)) {
            dirty.insert(file);
        }
    }
}

bool DefinitionReaders::add(const extract::FileFacts& facts, std::uint32_t def, bool script,
                            FlatSet<FileId>& dirty) {
    const auto& defs = facts.defs;
    const auto kind = defs.kind[def];
    if (!extract::callable(kind) && !extract::holds_value(kind)) {
        return false; // what a type is called says more: who has it, what is below it
    }
    const auto name = ws_.strings.intern(facts.str(defs.name[def]));
    const auto& there = others(name);
    if (extract::holds_value(kind) && !there.type_or_value) {
        return false; // the first of a name some class has for a base (written_elsewhere)
    }
    const bool crowded = there.definitions > kLookedThrough;
    const auto parent = defs.parent[def];
    if (parent == kNone) {
        // `x.run()` may mean any function called so, a bare `run` only one of a script.
        return (crowded || (!extract::callable(kind) && !script)) && add_importing(name, dirty);
    }
    const bool local = nested_in_body(facts, def);
    if (!crowded && !(local && there.definitions + there.here <= kLookedThrough)) {
        return false;
    }
    const auto owner = ws_.strings.intern(facts.str(defs.name[parent]));
    if (extract::names_type(defs.kind[parent])) {
        if (!written_anyway(name)) {
            const auto [doubt, fresh] = doubted_.try_emplace(owner);
            if (fresh) {
                doubt->second = kin_in_doubt(ws_, file_, owner);
            }
            if (doubt->second) {
                return false;
            }
        }
        add_asked_both(name, owner, dirty);
        return true;
    }
    if (!local) {
        add_asked_both(name, owner, dirty);
    }
    // One name for two things: what another file has under it, and says is a class.
    const auto whole = ws_.strings.intern(facts.str(defs.qualified_name[parent]));
    for (const auto& e : ws_.names.by_qname(whole)) {
        if (e.ref.file != file_ && extract::owns_members(e.kind)) {
            add_asked_both(name, owner, dirty);
            if (asked(name).contains(e.ref.file)) {
                dirty.insert(e.ref.file);
            }
        }
    }
    return true;
}

void DefinitionReaders::pass_on(FileId importer, bool edited) {
    const auto& record = ws_.records[importer];
    const auto& facts = record.surface();
    const auto& im = facts.imports;
    const bool known = !edited && record.imports.size() == im.size();
    std::vector<std::string_view> bound;
    std::vector<std::uint32_t> places;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (known && std::ranges::find(record.imports[i].targets, file_) ==
                         record.imports[i].targets.end()) {
            continue;
        }
        passed_.all = passed_.all || (exports_import(facts, i) && exports_all(facts, i));
        for (std::uint32_t d = 0; !passed_.all && d < facts.defs.size(); ++d) {
            passed_.all = hands_on_module(facts, d, facts.str(im.spec[i]));
        }
        for (std::uint32_t k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            places.push_back(k);
            bound.push_back(facts.str(im.bound_names[k]));
        }
    }
    const auto seen =
        record.reexports ? std::vector<bool>(bound.size(), true) : seen_from_outside(facts, bound);
    for (std::size_t b = 0; b < bound.size(); ++b) {
        if (seen[b]) {
            const auto there = facts.str(im.exported_names[places[b]]);
            // `* as api`, and what does not say what of the module it is.
            passed_.all = passed_.all || there.empty() || there == extract::kWholeModule;
            passed_.names.insert(there);
            passed_.names.insert(bound[b]); // what its default is called, most likely
        }
    }
}

const FlatSet<FileId>& DefinitionReaders::importers() {
    if (!importers_) {
        importers_ = find_importers();
    }
    return *importers_;
}

FlatSet<FileId> DefinitionReaders::find_importers() {
    std::vector<FileId> files;
    if (ws_.saved != nullptr && file_ < ws_.saved->files()) {
        ws_.saved->add_importers(file_, files);
    }
    FlatSet<FileId> waiting;
    for (const auto stem : file_stems(ws_.files.path(file_))) {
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
    if (out.size() + edited_.size() > kMostImporters) {
        passed_.all = true;
        return out;
    }
    for (const auto file : out) {
        if (ws_.files.live(file)) {
            pass_on(file, false);
        }
    }
    for (const auto file : edited_) {
        if (file != file_ && ws_.files.live(file)) {
            pass_on(file, true);
            out.insert(file);
        }
    }
    return out;
}

bool DefinitionReaders::add_importing(Sid name, FlatSet<FileId>& dirty) {
    const auto& through = importers(); // fills passed_
    if (passed_.all || passed_.names.contains(ws_.strings.str(name))) {
        return false;
    }
    for (const auto file : asked(name)) {
        if (through.contains(file)) {
            dirty.insert(file);
        }
    }
    return true;
}

} // namespace ulsp::analysis::resolve
