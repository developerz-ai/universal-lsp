// Whether an import of the file is what binds a name at a place, and which definition it brings.
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::kWholeModule;
using analysis::extract::RefContext;
using analysis::graph::NodeKind;

namespace {

/// Whether `is(module)` of a `declare module "bun"` that declares the subject, by its name.
template <class Is>
bool declared_in(const IndexSnapshot& snap, const NameSubject& subject, const Is& is) {
    return std::ranges::any_of(subject.nodes, [&](std::uint32_t node) {
        const auto& ref = snap.graph().ref(node);
        if (ref.row == kNoIndex) {
            return false;
        }
        const auto& facts = snap.files()[ref.file]->extracted->surface();
        const auto module = facts.ambient_module(snap.row_def(ref.row));
        return module != kNone && is(facts.str(facts.defs.name[module]));
    });
}

/// `Bun` in `Bun.Server` of a file that imports nothing, where `declare module "bun"` declares
/// `Server`: a library's global is called what its module is, and the runtime gives it.
bool module_global(const IndexSnapshot& snap, const NameSubject& subject, std::string_view name) {
    const auto small = [](unsigned char c) { return std::tolower(c); };
    return declared_in(snap, subject, [&](std::string_view module) {
        return std::ranges::equal(module, name, {}, small, small);
    });
}

} // namespace

const std::set<Exported>& FileNames::exported(std::uint32_t import, std::uint32_t at) {
    const auto [known, fresh] = exported_.try_emplace(at);
    if (fresh) {
        known->second = ScriptExports(snap_, words_.root())
                            .of(*facts_, file_, import, exported_item(*facts_, import, at));
    }
    return known->second;
}

std::optional<Has> FileNames::linked_as(const NameSubject& subject, std::uint32_t import,
                                        std::uint32_t at) {
    const auto& imports = facts_->imports;
    const auto item = exported_item(*facts_, import, at);
    const auto spec = facts_->str(imports.spec[import]);
    if (item == subject.name && !subject.member &&
        declared_in(snap_, subject, [&](std::string_view module) { return module == spec; })) {
        return Has::subject;
    }
    const auto& found = exported(import, at);
    // `const run = require('./run')`, a default without a name: whatever that is made of.
    if ((subject.nested && subject.owner != module_function) || subject.member || subject.lexical ||
        (item == kWholeModule && imports.exported_names[at].length == 0) ||
        (item == "default" && found.empty())) {
        return std::nullopt;
    }
    bool ours = false;
    bool another = false;
    for (const Exported& each : found) {
        const bool named = each.name == subject.name;
        const auto part = std::ranges::find(
            subject.parts(), each.file, [&](const SymbolPart& p) { return snap_.row_file(p.row); });
        if (named && !subject.in_file(each.file) && part != subject.parts().end()) {
            if (!part->proven) {
                return Has::untold; // `run.js` beside `run.d.ts`
            }
            ours = true;
            continue;
        }
        (named && subject.in_file(each.file) ? ours : another) = true;
    }
    return ours && another ? Has::either
           : ours          ? Has::subject
           : another       ? Has::another
                           : Has::untold;
}

Has FileNames::said_whole(const NameSubject& subject, std::uint32_t import) {
    const auto& imports = facts_->imports;
    bool ours = false;
    bool another = false;
    // `import shop.{Till, Purse}` is several of one place.
    const auto begin = imports.range[import].bytes.begin;
    for (auto i = import; i < imports.size() && imports.range[i].bytes.begin == begin; ++i) {
        for (const Row row :
             named_whole(snap_, subject.name, language_->id(), facts_->str(imports.spec[i]))) {
            const auto part = subject.part(row);
            if (part == false) {
                return Has::untold;
            }
            (part || subject.has_node(snap_.row_node(row)) ? ours : another) = true;
        }
    }
    return ours && another ? Has::either
           : ours          ? Has::subject
           : another       ? Has::another
                           : Has::untold;
}

std::optional<Has> FileNames::linked(const NameSubject& subject, std::uint32_t import) {
    const bool whole = says_whole_names(language_->id());
    if (!whole && !is_script(language_->id())) {
        return std::nullopt;
    }
    const auto [known, fresh] = linked_.try_emplace({&subject, import});
    if (fresh && whole) {
        known->second = said_whole(subject, import);
    } else if (fresh) {
        const auto& imports = facts_->imports;
        for (std::uint32_t k = 0; k < imports.bound_count[import]; ++k) {
            const auto at = imports.first_bound[import] + k;
            if (facts_->str(imports.bound_names[at]) == subject.name ||
                facts_->str(imports.exported_names[at]) == subject.name) {
                if (const auto has = linked_as(subject, import, at)) {
                    known->second = known->second.value_or(*has) == *has ? *has : Has::either;
                }
            }
        }
    }
    return known->second;
}

Has FileNames::takes(const NameSubject& subject, const NamePlace& place, std::uint32_t begin,
                     std::uint32_t end) {
    const bool whole = says_whole_names(language_->id());
    const auto import = whole || is_script(language_->id()) ? import_at(begin, end) : std::nullopt;
    if (!import) {
        return handed(subject, place, begin, end);
    }
    if (whole && end < text_.size() && (text_[end] == '.' || text_[end] == '\\')) {
        return Has::untold; // `import open.Till.open`: a package
    }
    return linked(subject, *import).value_or(Has::untold);
}

bool FileNames::may_bind(const NameSubject& subject, std::uint32_t import) {
    const auto has = linked(subject, import);
    if (has == Has::subject || has == Has::another) {
        return has == Has::subject;
    }
    // A module that is not here may have it, and what a file calls so for itself alone is not it.
    return has && is_script(language_->id()) ? !outside(facts_->str(facts_->imports.spec[import]))
                                             : brings(subject, import);
}

bool FileNames::used_through(const NameSubject& subject, std::uint32_t import) {
    const auto& refs = facts_->refs;
    const auto& imports = facts_->imports;
    if (imports.reexport[import] != 0 || subject.in_file(file_)) {
        return false; // it binds nothing here, or the bare name is the file's own
    }
    bool ours = false;
    for (const auto& [begin, ref] : references(subject.name).at) {
        if (refs.context[ref] == RefContext::import || refs.receiver[ref].length != 0 ||
            refs.keyword_owner(ref) != nullptr) {
            continue;
        }
        const Reach& scope = reach(subject, refs.enclosing[ref]);
        if (scope.unsure || scope.ways > 1) {
            continue;
        }
        const auto rows = binding(subject.name, begin);
        if (rows.size() != 1 ||
            imports.range[rows.front()].bytes.begin != imports.range[import].bytes.begin) {
            continue;
        }
        if (scope.others != 0) {
            return false; // `import static shop.Low.open` is of each `open` that Low has
        }
        ours = ours || scope.subject || scope.along;
    }
    return ours;
}

std::optional<bool> FileNames::imported(const NameSubject& subject, std::uint32_t begin) {
    const auto rows = binding(subject.name, begin);
    if (rows.empty()) {
        return std::nullopt;
    }
    // `try: from other import run`, `except ImportError: def run()`: it is either.
    const bool defined = !subject.member && !subject.nested && subject.in_file(file_);
    return std::ranges::any_of(rows, [&](std::uint32_t row) {
        return may_bind(subject, row) ||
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
        if (subject.member ? !subject.owner.empty() && names_it : may_bind(subject, i)) {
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
    const auto import = import_at(begin, end);
    if (!import) {
        return SiteMeaning::listed; // C++'s `using namespace shop`: a name the resolver looks up
    }
    const bool modules = files_are_modules(language_->id());
    if (!modules && !imported(subject, begin).value_or(true)) {
        return SiteMeaning::other;
    }
    // That the file uses the subject says nothing of the statement: `a.run()` does beside
    // `import { run } from './hub'`, and what a hub hands on may be of a file nobody indexed.
    const auto has = takes(subject, {}, begin, end);
    if (has == Has::subject || (has == Has::untold && used_through(subject, *import))) {
        return SiteMeaning::listed;
    }
    if (!modules ||
        (has != Has::another && by_import(subject, *import) != NameVerdict::explained)) {
        return SiteMeaning::open;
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
        if (certain && reach(subject, refs.enclosing[*ref]).ways <= 1 &&
            (refs.receiver[*ref].length != 0 || !bound_elsewhere(subject, subject.name, begin))) {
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
    const auto name = place.kind == Place::Kind::plain ? std::string_view(subject.name)
                                                       : std::string_view(place.receiver);
    return proves(subject, place, begin) && !bound_elsewhere(subject, name, begin)
               ? SiteMeaning::subject
               : SiteMeaning::open;
}

} // namespace ulsp::indexer
