// Whether an import of the file is what binds a name at a place, and which definition it brings.
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::NodeKind;

namespace {

/// `Bun` in `Bun.Server` of a file that imports nothing, where `declare module "bun"` declares
/// `Server`: a library's global is called what its module is, and the runtime gives it.
bool module_global(const IndexSnapshot& snap, const NameSubject& subject, std::string_view name) {
    const auto small = [](unsigned char c) { return std::tolower(c); };
    return std::ranges::any_of(subject.nodes, [&](std::uint32_t node) {
        const auto& ref = snap.graph().ref(node);
        if (ref.row == kNoIndex) {
            return false;
        }
        const auto& facts = snap.files()[ref.file]->extracted->surface();
        const auto module = facts.ambient_module(snap.row_def(ref.row));
        return module != kNone &&
               std::ranges::equal(facts.str(facts.defs.name[module]), name, {}, small, small);
    });
}

} // namespace

std::optional<bool> FileNames::imported(const NameSubject& subject, std::uint32_t begin) {
    const auto rows = binding(subject.name, begin);
    if (rows.empty()) {
        return std::nullopt;
    }
    // `try: from other import run`, `except ImportError: def run()`: it is either.
    const bool defined = !subject.member && !subject.nested && subject.in_file(file_);
    return std::ranges::any_of(rows, [&](std::uint32_t row) {
        return brings(subject, row) ||
               (defined && enclosing(facts_->imports.range[row].bytes.begin) == kNone);
    });
}

std::string_view FileNames::type_itself(std::uint32_t ref) {
    const auto& refs = facts_->refs;
    const auto name = facts_->str(refs.receiver[ref]);
    const auto& t = snap_.symbols();
    bool found = false;
    for (const Row row : snap_.exact(name)) {
        if (t.name(row) != name || speech(t.language(row)) != speech(language_->id())) {
            continue;
        }
        const Row up = t.parent[row];
        const bool constructor = up != kNoIndex && t.name(up) == name && names_type(t.kind[up]);
        if (!constructor && !names_type(t.kind[row])) {
            return {};
        }
        found = true;
    }
    const auto from_outside = [&](std::uint32_t import) {
        return outside(facts_->str(facts_->imports.spec[import]));
    };
    if (!found || std::ranges::any_of(binding(name), from_outside)) {
        return {};
    }
    for (auto scope = refs.enclosing[ref]; scope != kNone; scope = facts_->defs.parent[scope]) {
        if (facts_->parameter(scope, name) != kNone) {
            return {};
        }
    }
    if (!written_) { // of the file once: it may ask of a type at ten thousand places
        written_.emplace();
        for (std::uint32_t i = 0; i < refs.size(); ++i) {
            if (refs.context[i] == RefContext::write && refs.receiver[i].length == 0) {
                written_->insert(facts_->str(refs.name[i]));
            }
        }
    }
    return written_->contains(name) ? std::string_view{} : name;
}

NameVerdict FileNames::by_import(const NameSubject& subject, std::uint32_t import) {
    if (files_are_modules(language_->id()) &&
        std::ranges::count(binding(subject.name), import) == 0) {
        return NameVerdict::explained; // the module's name, not one it brings
    }
    // `import shop.{Till, Purse}` is several of one place; `import shop.Till.{run => go}`.
    const auto& imports = facts_->imports;
    const auto begin = imports.range[import].bytes.begin;
    for (auto i = import; i < imports.size() && imports.range[i].bytes.begin == begin; ++i) {
        const bool names_it =
            facts_->str(imports.spec[i]).ends_with(subject.owner + "." + subject.name);
        if (subject.member ? !subject.owner.empty() && names_it : brings(subject, i)) {
            return NameVerdict::open;
        }
    }
    return NameVerdict::explained;
}

bool FileNames::brought_unseen(std::string_view name, const NameSubject& subject) {
    if (module_global(snap_, subject, name)) {
        return true;
    }
    const auto& t = snap_.symbols();
    // A variable of the package's other files, or one a star import brings.
    if (std::ranges::any_of(snap_.exact(name), [&](Row row) {
            const auto kind = t.kind[row];
            return t.name(row) == name && kind != NodeKind::method && kind != NodeKind::field &&
                   speech(t.language(row)) == speech(language_->id());
        })) {
        return true;
    }
    if (language_->id() != "go") {
        return false;
    }
    // A package is called what its files say, not what its path ends in: `shop/v2`.
    const auto& imports = facts_->imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (imports.bound_count[i] == 0 && brings(subject, i)) {
            return true;
        }
    }
    return false;
}

std::optional<SiteMeaning> FileNames::by_namespace(const NameSubject& subject, std::uint32_t ref) {
    const auto name = facts_->str(facts_->refs.receiver[ref]);
    // Elsewhere a namespace is no value: `cart.load()` in Rust is a variable's.
    if (subject.member || name.empty() || speech(language_->id()) != speech("typescript")) {
        return std::nullopt;
    }
    const auto& t = snap_.symbols();
    std::optional<SiteMeaning> out;
    for (const Row row : snap_.exact(subject.name)) {
        const Row up = t.parent[row];
        if (t.name(row) != subject.name || up == kNoIndex || t.kind[up] != NodeKind::module ||
            t.name(up) != name || speech(t.language(row)) != speech(language_->id()) ||
            (snap_.row_file(row) != file_ && binding(name).empty())) {
            continue;
        }
        if (subject.has_node(snap_.row_node(row))) {
            return SiteMeaning::subject;
        }
        out = SiteMeaning::other;
    }
    return out;
}

SiteMeaning FileNames::listed_import(const NameSubject& subject, std::uint32_t begin) {
    const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
    const auto has = handed(subject, {}, begin, end);
    const bool another = has == Has::another;
    if (!files_are_modules(language_->id())) {
        return !imported(subject, begin).value_or(true) ? SiteMeaning::other
               : another || has == Has::either          ? SiteMeaning::open
                                                        : SiteMeaning::listed;
    }
    const auto import = import_at(begin, end);
    if (!import) {
        return SiteMeaning::listed;
    }
    if (!another && by_import(subject, *import) != NameVerdict::explained) {
        const bool unseen = targets(*import, true).empty() &&
                            files_.unseen(facts_->str(facts_->imports.spec[*import]));
        return unseen || has == Has::either ? SiteMeaning::open : SiteMeaning::listed;
    }
    // `try: from other import run`, `except ImportError: def run()`: it is either.
    const bool defined = !subject.member && !subject.nested && subject.in_file(file_) &&
                         enclosing(facts_->imports.range[*import].bytes.begin) == kNone;
    return defined || binding(subject.name, begin).size() > 1 ? SiteMeaning::open
                                                              : SiteMeaning::other;
}

std::optional<SiteMeaning> FileNames::meaning(const NameSubject& subject, std::uint32_t begin,
                                              bool certain, ParseBudget& budget) {
    const auto& refs = facts_->refs;
    const auto ref = reference(subject.name, begin);
    if (ref) {
        const bool import = refs.context[*ref] == RefContext::import;
        // `from os import run` in this function: the name is not ours here, whatever
        // the edge says.
        if (const auto told = elixir_meaning(subject, *ref)) {
            return told;
        }
        if (import) {
            return listed_import(subject, begin);
        }
        if (refs.receiver[*ref].length == 0 && !imported(subject, begin).value_or(true)) {
            return SiteMeaning::other;
        }
        if (certain && reach(subject, refs.enclosing[*ref]).ways <= 1) {
            return SiteMeaning::listed;
        }
        if (const auto told = by_namespace(subject, *ref)) {
            return told;
        }
        if (subject.member) {
            const auto told = proven_type(subject, *ref);
            if (const auto type = told.empty() ? type_itself(*ref) : told; !type.empty()) {
                return last_part(type) == subject.owner ? SiteMeaning::subject
                       : excludes(type, subject)        ? SiteMeaning::other
                                                        : SiteMeaning::open;
            }
        }
        if (unspelled(*ref)) {
            return SiteMeaning::open;
        }
    }
    if (!may_ask(begin, budget)) {
        return std::nullopt;
    }
    const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
    const auto place = syntax().at(begin, end);
    // A parameter that a framework fills by its name, or a use of one: `keep(store=store)`.
    if (place.kind == Place::Kind::local &&
        by_provided(subject, place.declared) == NameVerdict::known) {
        return SiteMeaning::subject;
    }
    const auto verdict = by_place(subject, place, begin, end);
    if (verdict == NameVerdict::explained || verdict == NameVerdict::quoted) {
        return SiteMeaning::other;
    }
    return proves(subject, place, begin) ? SiteMeaning::subject : SiteMeaning::open;
}

} // namespace ulsp::indexer
