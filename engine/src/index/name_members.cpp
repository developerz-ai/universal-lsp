// What a member can mean by what stands before it: `x.run` and `x::run` whatever `x` is, and the
// `self.run` of an object's own.
#include "analysis/extract/python_names.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::extract::names_type;
using analysis::graph::names_type;
using analysis::graph::NodeKind;

namespace {

/// The receivers a script reads its own globals and exports through.
bool module_word(std::string_view word) {
    constexpr std::array<std::string_view, 9> words{"exports",    "module", "globalThis",
                                                    "window",     "global", "require",
                                                    "__import__", "import", "import_module"};
    return std::ranges::find(words, word) != words.end();
}

/// Whether a module is a value like any other there, which a call may be handed. A
/// script's is too, but `x.run` there reads a plain object unless `x` is a loaded module.
bool module_is_value(std::string_view language) {
    return language == "python" || language == "lua";
}

/// Whether a type may be built on what its head does not spell: a mixin is called there, and who
/// takes a trait or a module has the base.
bool may_not_say_its_bases(std::string_view language) {
    return is_script(language) || language == "python" || language == "php" || language == "ruby";
}

/// Whether what stands in no type is read of a value there: a file of GDScript is a class, and a
/// package of Perl. A function of Scala that is in none is an extension.
bool had_by_values(std::string_view language, NodeKind kind) {
    return language == "gdscript" || language == "perl" ||
           (language == "scala" && kind == NodeKind::function);
}

} // namespace

bool base_word(std::string_view word, std::string_view language) {
    return word == "super" || (word == "base" && language == "csharp") ||
           (word == "parent" && language == "php") || (word == "SUPER" && language == "perl") ||
           (word == "__super" && language == "cpp");
}

bool self_word(std::string_view word, std::string_view language) {
    constexpr std::array<std::string_view, 7> words{"self",  "this", "cls",   "Self",
                                                    "$this", "@",    "static"};
    return std::ranges::find(words, word) != words.end() || base_word(word, language) ||
           (word == "__class__" && language == "python") ||
           (word == "new.target" && is_script(language));
}

std::optional<NameVerdict> FileNames::of_a_module(const NameSubject& subject,
                                                  std::string_view receiver, std::uint32_t begin) {
    if (language_->id() != "elixir" || subject.member) {
        return std::nullopt;
    }
    const auto root = first_part(receiver);
    if (!module_written(root)) {
        // A module is a value like any other, and what a struct has is read without the brackets.
        return text_.substr(begin + subject.name.size()).starts_with('(')
                   ? std::optional(NameVerdict::open)
                   : std::nullopt;
    }
    if (!subject.given_out) {
        return std::nullopt;
    }
    const auto rows = binding(root, begin);
    const bool elsewhere = rows.empty()
                               ? root != "__MODULE__" && outside(receiver)
                               : std::ranges::all_of(rows, [&](std::uint32_t row) {
                                     return outside(facts_->str(facts_->imports.spec[row]));
                                 });
    return elsewhere ? NameVerdict::explained : NameVerdict::open;
}

bool FileNames::names_a_value(std::string_view name, std::uint32_t at) {
    using By = analysis::extract::TopBinding::By;
    if (syntax().at(at, at + static_cast<std::uint32_t>(name.size())).kind == Place::Kind::local) {
        return true;
    }
    // Python's `queue = pick(queue)` below the import. `except ImportError: queue = None` gives it
    // nothing that has a member.
    auto* const modules = python();
    if (modules == nullptr) {
        return false;
    }
    return std::ranges::any_of(modules->bindings(file_, name), [&](const auto& bound) {
        const bool given = bound.by == By::variable || bound.by == By::value;
        return given && bound.end != 0 &&
               (bound.end == kNone || !text_.substr(0, bound.end).ends_with("None"));
    });
}

/// `x.run`, `x::run`, whatever `x` is.
NameVerdict FileNames::through(const NameSubject& subject, const Place& place,
                               std::uint32_t begin) {
    if (subject.lexical) {
        return NameVerdict::explained;
    }
    const bool path = place.kind == Place::Kind::path;
    const auto& spoken = place.language == nullptr ? *language_ : *place.language;
    const auto kind = snap_.symbols().kind[snap_.graph().ref(subject.nodes.front()).row];
    // Declared in a type.
    const bool any = subject.member || subject.nested || had_by_values(spoken.id(), kind);
    if (const auto told = of_a_module(subject, place.receiver, begin)) {
        return *told;
    }
    if (place.receiver == "?") {
        return any || path                ? NameVerdict::open
               : handed_on_whole(subject) ? NameVerdict::presumed
                                          : NameVerdict::explained;
    }
    const auto root = first_part(place.receiver);
    const auto last = last_part(place.receiver);
    if (subject.member && subject.language == "elixir") { // a struct's key
        return module_written(root) ? NameVerdict::explained : NameVerdict::open;
    }
    if (language_->id() == "elixir" && last == owner_part(subject.qualified)) {
        return NameVerdict::open; // `Layouts.app()`: a `use` may bring the alias
    }
    if (path && language_->id() == "rust" &&
        (root == "self" || root == "super" || root == "crate")) {
        return NameVerdict::open; // a module of this crate, no object
    }
    if (self_word(place.receiver, spoken.id())) {
        return own(subject, place, begin);
    }
    if (!any && has_its_own(subject)) { // `exports.run = run;`
        const auto handed =
            syntax().hand_out(begin, begin + static_cast<std::uint32_t>(subject.name.size()));
        if (handed && handed->given && handed->module) {
            return NameVerdict::explained;
        }
    }
    if (module_word(root)) {
        return NameVerdict::open;
    }
    const auto at = static_cast<std::uint32_t>(root.data() - text_.data());
    const auto end = at + static_cast<std::uint32_t>(root.size());
    const auto a_value = [&] { return !path && names_a_value(root, at); }; // no path begins by one
    if (any && last != subject.owner && subject.namesake_in(last)) {
        // `Color.RED`: that type has its own. In `till->cash` of C no type stands there, and a
        // variable or a field may be called as one is.
        const bool alone = root.size() == place.receiver.size();
        const bool of_type = path || last.empty() ||
                             (speech(language_->id()) != speech("c") &&
                              (alone ? !a_value() : last.front() >= 'A' && last.front() <= 'Z'));
        if (of_type) {
            return NameVerdict::explained;
        }
    }
    if (const auto rows = binding(root, begin); !rows.empty() && !a_value()) {
        // `kit.box.size()`: that `kit` has a `size` of its own says nothing of what a box has.
        const bool of_a_value =
            any && is_script(language_->id()) && root.size() != place.receiver.size();
        return std::ranges::any_of(rows,
                                   [&](std::uint32_t row) {
                                       return of_a_value
                                                  ? !outside(facts_->str(facts_->imports.spec[row]))
                                                  : brings(subject, row);
                                   })
                   ? NameVerdict::open
                   : NameVerdict::explained;
    }
    if (behind_its_package(subject, place.receiver) ||
        (!import_at(begin, begin + static_cast<std::uint32_t>(subject.name.size())) &&
         import_writes(root, subject))) {
        return NameVerdict::open;
    }
    const bool value = self_word(root, spoken.id()) ||
                       syntax().at(at, end).kind == Place::Kind::local || declares(root);
    if (!value && (brought_unseen(root, subject) || companion(root))) {
        return NameVerdict::open;
    }
    if (!value) {
        const bool type_like = !root.empty() && root.front() >= 'A' && root.front() <= 'Z';
        if ((path || type_like) && type_parameter(text_, root)) {
            return NameVerdict::open; // `T::run()`
        }
        if (path && type_like && in_a_macros_body(begin, true)) {
            return NameVerdict::open; // gtest's `TestFixture::run()`: the macro declares it
        }
        // `console`, `string`: a language that has values of its own. In Rust and C a
        // value nothing declares stands in a macro, which no tree describes, and where the plugin
        // does not tell the variables (Julia's) it may be one.
        const bool own_values = !spoken.rules().receivers.implicit_self && spoken.id() != "rust" &&
                                speech(spoken.id()) != "c" && !spoken.rules().locals_query.empty();
        if ((path || type_like || own_values) && outside(root)) {
            return NameVerdict::explained; // `console`, `Math`, `std`: the language's own
        }
        if (type_like && spoken.id() == "ocaml") {
            return NameVerdict::open; // `Desk.Till`: the module that a file is, which nothing
                                      // declares
        }
    } else if (!path) {
        const auto& bound = tables().bindings(root);
        // `api = Api()` says what `api` is where nothing else may be assigned to it, as to
        // TypeScript's `let api: any`.
        const auto seen = facts_->binding_at(bound, enclosing(at), at);
        if (seen.row && !holds_anything(spoken.id()) &&
            speech(spoken.id()) != speech("typescript") && root.size() == place.receiver.size()) {
            const auto told = by_type(facts_->str(facts_->bindings.type[*seen.row]), subject);
            if (told != ByType::open) {
                return told == ByType::another ? NameVerdict::explained : NameVerdict::presumed;
            }
        }
    }
    if (any || path) {
        return NameVerdict::open;
    }
    const auto& t = snap_.symbols();
    const bool scope = std::ranges::any_of(snap_.exact(last), [&](Row row) {
        return t.name(row) == last && (t.kind[row] == NodeKind::module || names_type(t.kind[row]));
    });
    if (scope || (value && (place.loaded || tables().loads(root)))) {
        return NameVerdict::open;
    }
    // A value's member: of a type that has one of that name, where the workspace has
    // any, and else maybe of a module.
    const bool members = std::ranges::any_of(
        subject.namesakes(), [](const auto& other) { return !other.second.empty(); });
    // Go's `struct { Till }` has a field of the type's name, no definition of its own.
    const bool embedded = subject.type && spoken.id() == "go";
    if (value && !members && (embedded || module_is_value(spoken.id()))) {
        return NameVerdict::open;
    }
    return value && handed_on_whole(subject) ? NameVerdict::presumed : NameVerdict::explained;
}

bool FileNames::handed_on_whole(const NameSubject& subject) {
    return (is_script(language_->id()) || module_is_value(language_->id())) &&
           std::ranges::any_of(subject.files,
                               [&](std::uint32_t file) { return words_.hands_on(file); });
}

/// `self.run`: the object's own, which its type or a base of it declares.
NameVerdict FileNames::own(const NameSubject& subject, const Place& place, std::uint32_t begin) {
    const auto spoken = place.language == nullptr ? language_->id() : place.language->id();
    const bool above = base_word(place.receiver, spoken);
    const auto types = types_around(begin);
    const auto kind = snap_.symbols().kind[snap_.graph().ref(subject.nodes.front()).row];
    const bool had = had_by_values(spoken, kind);
    if (types.empty() && had) {
        const bool another = std::ranges::any_of(subject.namesakes(), [&](const auto& other) {
            return snap_.row_file(other.first) == file_ && other.second.empty();
        });
        return another && !above ? NameVerdict::explained : NameVerdict::open;
    }
    if (types.empty() || (!subject.member && !(above && subject.inherited))) {
        return subject.member || subject.nested || had ? NameVerdict::open : NameVerdict::explained;
    }
    const auto type = types.front();
    if (type == subject.owner) {
        return NameVerdict::open;
    }
    const auto& defs = facts_->defs;
    std::uint32_t def = enclosing(begin);
    while (def != kNone && (!names_type(defs.kind[def]) || facts_->str(defs.name[def]) != type)) {
        def = defs.parent[def];
    }
    // That it has a `run` itself says nothing of the one that its `super.run()` calls.
    const bool of_a_base =
        above && (is_built_on(snap_, type, subject.owner) ||
                  (def != kNone && tables().bases(def).empty() && may_not_say_its_bases(spoken)));
    if (!of_a_base && subject.namesake_in(type) && !beside_its_own(type, subject)) {
        return NameVerdict::explained;
    }
    if (subject.owner.empty() || related(type, subject)) {
        return NameVerdict::open; // no owner: a module's method, of whatever includes it
    }
    if (written_on(subject)) {
        const auto told = by_type(type, subject);
        return told == ByType::open      ? NameVerdict::open
               : told == ByType::another ? NameVerdict::explained
                                         : NameVerdict::presumed;
    }
    // `self.run = run` in a method declares it, and a base this workspace does
    // not have may: either way it is another type's.
    if (def == kNone) {
        return NameVerdict::open;
    }
    const auto from = static_cast<std::size_t>(place.receiver.data() - text_.data());
    if (tables().given_in(def, text_.substr(from, begin - from + subject.name.size()))) {
        return NameVerdict::explained;
    }
    for (const auto each : tables().bases(def)) {
        const auto base = facts_->str(facts_->refs.name[each]);
        const auto rows = binding(base, begin);
        const bool known = std::ranges::any_of(snap_.exact(base), [&](Row r) {
            return snap_.symbols().name(r) == base && names_type(snap_.symbols().kind[r]);
        });
        if (!known || (!rows.empty() && std::ranges::all_of(rows, [&](std::uint32_t row) {
                return outside(facts_->str(facts_->imports.spec[row]));
            }))) {
            return NameVerdict::explained;
        }
    }
    return NameVerdict::open;
}

} // namespace ulsp::indexer
