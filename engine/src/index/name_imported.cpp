// Whether an import of the file is what binds a name at a place, and which definition it brings.
#include "engine/index/callers.hpp"
#include "engine/index/python_files.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::names_type;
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

/// Whether a symbol of `kind`, of another file, may be what a name begins with that nothing stands
/// before, in a language that speech() calls `spoken`; `path`: before a `::`.
bool stands_bare(NodeKind kind, std::string_view spoken, bool path) {
    const bool value =
        kind == NodeKind::function || kind == NodeKind::constant || kind == NodeKind::variable;
    if (path && (spoken == "rust" || spoken == "c") && (value || kind == NodeKind::enum_member)) {
        return false; // `Vec::new()` is of no `Value::Vec`
    }
    // Where a member of an enum has the enum before it whoever uses it.
    constexpr std::array<std::string_view, 5> behind{"dart", "php", "python", "swift",
                                                     "typescript"};
    const bool never =
        kind == NodeKind::method || kind == NodeKind::field ||
        (kind == NodeKind::enum_member && std::ranges::find(behind, spoken) != behind.end());
    return !never;
}

} // namespace

const std::vector<std::uint32_t>& FileNames::own_defs(const NameSubject& subject) {
    const auto [known, fresh] = own_defs_.try_emplace(&subject);
    if (fresh && subject.in_file(file_)) {
        for (std::uint32_t d = 0; d < facts_->defs.size(); ++d) {
            if (node_of(d) != kNoIndex && subject.has_node(node_of(d))) {
                known->second.push_back(d);
            }
        }
    }
    return known->second;
}

bool FileNames::nearer(const NameSubject& subject, std::uint32_t begin) {
    const auto& defs = facts_->defs;
    const auto around = [&](DefKind kind) {
        auto at = enclosing(begin);
        while (at != kNone && defs.kind[at] != kind) {
            at = defs.parent[at];
        }
        return at;
    };
    return std::ranges::any_of(own_defs(subject), [&](std::uint32_t d) {
        const auto up = defs.parent[d];
        if (up == kNone || begin < defs.range[up].bytes.begin ||
            begin >= defs.range[up].bytes.end) {
            return false;
        }
        if (names_type(defs.kind[up])) { // Python reads a class's names bare in its body alone
            return language_->rules().receivers.implicit_self ||
                   (language_->id() == "python" && enclosing(begin) == up);
        }
        return language_->id() != "rust" || around(DefKind::module) == up;
    });
}

std::optional<bool> FileNames::imported(const NameSubject& subject, std::uint32_t begin) {
    const auto rows = binding(subject.name, begin);
    const bool stated = import_at(begin, begin + 1).has_value();
    if (rows.empty() || (!stated && nearer(subject, begin))) {
        return std::nullopt;
    }
    if (std::ranges::any_of(rows, [&](std::uint32_t row) {
            return may_bind(subject, row, stated) || declared_beside(subject, row);
        })) {
        return true;
    }
    // `from b import run` above `from a import *`: the last to bind the name is meant.
    const auto of_a_function = [&](std::uint32_t row) {
        return enclosing(facts_->imports.range[row].bytes.begin) != kNone;
    };
    auto* const modules = python();
    if (modules == nullptr || stated || subject.member || subject.nested ||
        std::ranges::any_of(rows, of_a_function)) {
        return false;
    }
    const auto at = modules->read_at(reference(subject.name, begin), begin, enclosing(begin));
    const auto has = python_bound(*modules, std::span(&file_, 1), subject.name, at);
    return std::ranges::any_of(has.defs,
                               [&](const auto& def) { return subject.in_file(def.file); });
}

bool FileNames::declared_beside(const NameSubject& subject, std::uint32_t import) {
    const auto scope = enclosing(facts_->imports.range[import].bytes.begin);
    return std::ranges::any_of(own_defs(subject),
                               [&](std::uint32_t d) { return facts_->defs.parent[d] == scope; });
}

/// `try: from fast import run`, `except ImportError: def run()`, or an import of another there.
bool FileNames::either_of(const NameSubject& subject, std::uint32_t import) {
    if (language_->id() != "python") {
        return false; // elsewhere a module binds a name once, or `#[cfg]` picks one
    }
    const auto& range = facts_->imports.range;
    const auto scope = enclosing(range[import].bytes.begin);
    if (scope == kNone && python_bound(*python(), std::span(&file_, 1), subject.name).one()) {
        return false; // a `def run()` that stands below the import takes its place
    }
    return declared_beside(subject, import) ||
           std::ranges::any_of(binding(subject.name), [&](std::uint32_t row) {
               return range[row].bytes.begin != range[import].bytes.begin &&
                      enclosing(range[row].bytes.begin) == scope;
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
        if (subject.member ? !subject.owner.empty() && names_it : may_bind(subject, i, true)) {
            return NameVerdict::open;
        }
    }
    return NameVerdict::explained;
}

bool FileNames::brought_unseen(std::string_view name, const NameSubject& subject, bool path) {
    if (module_global(snap_, subject, name)) {
        return true;
    }
    const auto& t = snap_.symbols();
    const auto spoken = speech(language_->id());
    // A variable of the package's other files, or one a star import brings.
    if (std::ranges::any_of(snap_.exact(name), [&](Row row) {
            return t.name(row) == name && stands_bare(t.kind[row], spoken, path) &&
                   speech(t.language(row)) == spoken;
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
    if (out_of_scope(subject, begin)) {
        return SiteMeaning::other; // no import takes what a function has for itself
    }
    const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
    const auto import = import_at(begin, end);
    if (!import) {
        return SiteMeaning::listed; // C++'s `using namespace shop`: a name the resolver looks up
    }
    // That the file uses the subject says nothing of the statement: `a.run()` does beside
    // `import { run } from './hub'`, and what a hub hands on may be of a file nobody indexed.
    const auto has = takes(subject, {}, begin, end);
    if (has == Has::subject) {
        return SiteMeaning::subject;
    }
    const auto& language = language_->id();
    const bool modules = files_are_modules(language);
    if ((has == Has::another && (modules || links_exactly(language))) ||
        (modules && by_import(subject, *import) == NameVerdict::explained)) {
        return either_of(subject, *import) ? SiteMeaning::open : SiteMeaning::other;
    }
    if (!modules && !imported(subject, begin).value_or(true)) {
        return SiteMeaning::other;
    }
    if (has == Has::another || !used_through(subject, *import, has == Has::either)) {
        return SiteMeaning::open;
    }
    return has == Has::either ? SiteMeaning::listed : SiteMeaning::subject;
}

std::optional<SiteMeaning> FileNames::meaning(const NameSubject& subject, std::uint32_t begin,
                                              bool certain, ParseBudget& budget) {
    const auto& refs = facts_->refs;
    const auto ref = reference(subject.name, begin);
    if (ref) {
        if (const auto passed = refs.passed(*ref);
            passed && calls_another(snap_, subject, *passed)) {
            return SiteMeaning::other; // of a scope that calls both
        }
        const bool import = refs.context[*ref] == RefContext::import;
        // `from os import run` in this function: the name is not ours here, whatever
        // the edge says.
        if (const auto told = subject.given_out ? std::nullopt : elixir_meaning(subject, *ref)) {
            return told;
        }
        if (import) {
            return listed_import(subject, begin);
        }
        if (of_another_kind(subject, *ref, begin)) {
            return SiteMeaning::other;
        }
        // `buffer(capacity: 1)` is no `buffer(string:)`, whichever of them the edge goes to.
        if (language_->id() == "swift" && may_ask(begin, budget) && other_labels(subject, begin)) {
            return SiteMeaning::other;
        }
        if (refs.receiver[*ref].length == 0 &&
            (out_of_scope(subject, begin) || !imported(subject, begin).value_or(true))) {
            return SiteMeaning::other;
        }
        // A buffer that is not what was indexed has it of all that the scope writes.
        if (certain && (as_indexed() || reach(subject, refs.enclosing[*ref]).ways <= 1) &&
            !(refs.receiver[*ref].length == 0 ? bound_elsewhere(subject, subject.name, begin)
                                              : read_early(*ref).has_value())) {
            return SiteMeaning::listed;
        }
        if (const auto told = by_namespace(subject, *ref)) {
            return told;
        }
        if (subject.member) {
            const auto told = proven_type(subject, *ref);
            if (const auto type = told.empty() ? type_itself(*ref) : told; !type.empty()) {
                const bool so = last_part(type) == subject.owner;
                return so && of_its_owner(subject, type, begin)           ? SiteMeaning::subject
                       : !so && by_type(type, subject) == ByType::another ? SiteMeaning::other
                                                                          : SiteMeaning::open;
            }
        }
        if (unspelled(*ref) || may_initialize(subject, begin)) {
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
    if (const auto ours = by_use(subject, place, begin, end)) {
        return *ours ? SiteMeaning::subject : SiteMeaning::other;
    }
    if (const auto field = embedded(subject, place, begin)) { // what is presumed is not proven
        return *field == NameVerdict::taken       ? SiteMeaning::subject
               : *field == NameVerdict::explained ? SiteMeaning::other
                                                  : SiteMeaning::open;
    }
    const auto verdict = by_place(subject, place, begin, end);
    if (verdict == NameVerdict::explained || verdict == NameVerdict::quoted) {
        return SiteMeaning::other;
    }
    const auto name = place.kind == Place::Kind::plain ? std::string_view(subject.name)
                                                       : std::string_view(place.receiver);
    return proves(subject, place, begin) && !bound_elsewhere(subject, name, begin) &&
                   !(ref && or_a_member(subject, *ref))
               ? SiteMeaning::subject
               : SiteMeaning::open;
}

} // namespace ulsp::indexer
