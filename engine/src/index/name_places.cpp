// The rules that read a place: what `x.run`, `run` and `{ run: 1 }` can mean
// in this file, from its imports, its types and what it declares.
#include "analysis/extract/python_names.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <set>
#include <span>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::names_type;
using analysis::extract::RefContext;
using analysis::extract::UnseenNames;
using analysis::graph::names_type;
using analysis::graph::NodeKind;

namespace {

constexpr std::string_view script_speech = "typescript"; // speech() of JavaScript's family

/// The receivers that mean the object or type the code is in.
bool self_word(std::string_view word) {
    constexpr std::array<std::string_view, 9> words{"self",  "this", "cls",    "super", "Self",
                                                    "$this", "@",    "static", "base"};
    return std::ranges::find(words, word) != words.end();
}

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

/// Whether a script keeps what it calls `name` for itself, `class Door {}` beside `export * from
/// './a'`: who takes a `Door` from there gets the one of `a`.
bool kept_inside(const analysis::extract::FileFacts& facts, std::string_view name) {
    if (!is_script(facts.language)) {
        return false;
    }
    const auto called = [&](const auto& each) { return facts.str(each) == name; };
    const auto& imports = facts.imports;
    bool handed_on = false;
    for (std::uint32_t i = 0; i < imports.size() && !handed_on; ++i) {
        const auto bound =
            std::span(imports.bound_names).subspan(imports.first_bound[i], imports.bound_count[i]);
        handed_on =
            imports.reexport[i] != 0 && (bound.empty() || std::ranges::any_of(bound, called));
    }
    if (!handed_on || std::ranges::any_of(facts.namespace_aliases->name, called)) {
        return false; // or `export { Door }`
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if ((facts.defs.modifiers[d] & analysis::extract::modifier::exported) != 0 &&
            facts.defs.parent[d] == kNone && called(facts.defs.name[d])) {
            return false;
        }
    }
    return true;
}

/// `a.b::c` -> `a`; the last component is `c`.
std::string_view first_part(std::string_view chain) {
    return chain.substr(0, chain.find_first_of(".:?-!& \t\r\n"));
}

} // namespace

std::vector<std::uint32_t> FileNames::binding(std::string_view name,
                                              std::optional<std::uint32_t> at) const {
    std::vector<std::uint32_t> out;
    const auto reaches = [&](std::uint32_t import) {
        if (!at) {
            return true;
        }
        const auto scope = enclosing(facts_->imports.range[import].bytes.begin);
        if (scope == kNone) {
            return true;
        }
        const auto span = facts_->defs.range[scope].bytes;
        return span.begin <= *at && *at < span.end;
    };
    const auto& imports = facts_->imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto first = imports.first_bound[i];
        const auto count = imports.bound_count[i];
        bool binds = imports.reexport[i] == 0 && count == 0 && language_->id() == "go" &&
                     spec_names(facts_->str(imports.spec[i]), std::string(name) + ".go");
        // `Till` of `import Till as Base` is a name in the statement, and none of the file.
        const auto range = imports.range[i].bytes;
        const bool stated = !at || (range.begin <= *at && *at < range.end);
        for (std::uint32_t k = first; k < first + count; ++k) {
            const auto bound = facts_->str(imports.bound_names[k]);
            const auto exported = stated && k < imports.exported_names.size()
                                      ? facts_->str(imports.exported_names[k])
                                      : std::string_view{};
            binds = binds || bound == name || exported == name || first_part(bound) == name;
        }
        if (binds && reaches(i)) {
            out.push_back(i);
        }
    }
    return out;
}

bool FileNames::outside(std::string_view spec) {
    return words_.outside(spec, language_->id());
}

const std::vector<std::uint32_t>& FileNames::targets(std::uint32_t import, bool sure) {
    const auto [known, fresh] = named_files_.try_emplace(import);
    auto& named = known->second;
    if (fresh) {
        const auto& imports = facts_->imports;
        std::vector<std::string_view> members; // `from app import io` may name a file by one
        for (std::uint32_t k = 0; k < imports.bound_count[import]; ++k) {
            const auto at = imports.first_bound[import] + k;
            const auto exported = at < imports.exported_names.size()
                                      ? facts_->str(imports.exported_names[at])
                                      : std::string_view{};
            // `import app.io as x` takes none of `app.io`.
            if (!exported.empty() || language_->id() != "python") {
                members.push_back(exported.empty() ? facts_->str(imports.bound_names[at])
                                                   : exported);
            }
        }
        named = files_.of(facts_->str(imports.spec[import]), members);
    }
    return named.empty() && !sure ? files_.all() : named;
}

bool FileNames::brings(const NameSubject& subject, std::uint32_t import) {
    if (outside(facts_->str(facts_->imports.spec[import]))) {
        return false;
    }
    const auto& files = targets(import);
    if (files.empty() ||
        std::ranges::any_of(files, [&](std::uint32_t f) { return subject.in_file(f); })) {
        return true;
    }
    // Every file it can mean has a name of its own like that, and no import of it binds the same.
    return !std::ranges::all_of(files, [&](std::uint32_t f) {
        const auto& record = *snap_.files()[f];
        return std::ranges::any_of(subject.namesakes(),
                                   [&](const auto& other) {
                                       return snap_.row_file(other.first) == f &&
                                              other.second.empty();
                                   }) &&
               !analysis::extract::bound_by_others_too(record.extracted->surface(), subject.name) &&
               !kept_inside(record.extracted->surface(), subject.name);
    });
}

std::optional<std::uint32_t> FileNames::import_at(std::uint32_t begin, std::uint32_t end) const {
    const auto& range = facts_->imports.range;
    const auto at = std::ranges::find_if(range, [&](const auto& each) {
        return each.bytes.begin <= begin && end <= each.bytes.end;
    });
    return at == range.end() ? std::nullopt
                             : std::optional(static_cast<std::uint32_t>(at - range.begin()));
}

bool FileNames::told_by_a_use(const NameSubject& subject, std::uint32_t begin, std::uint32_t end) {
    if (subject.member || apart(subject) || !subject.used_in(snap_, file_)) {
        return false;
    }
    const auto import = import_at(begin, end);
    if (!import || by_import(subject, *import) != NameVerdict::open) {
        return false;
    }
    // `use crate::Till::{open, shut}` uses it, to import something else.
    const auto next = text_.find_first_not_of(" \t\r\n", end);
    return next == std::string_view::npos ||
           (text_[next] != '.' && !text_.substr(next).starts_with("::"));
}

bool FileNames::declares(std::string_view name) {
    const auto named = [&](const std::vector<analysis::extract::StrRef>& column) {
        return std::ranges::any_of(
            column, [&](analysis::extract::StrRef s) { return facts_->str(s) == name; });
    };
    return named(facts_->defs.name) || named(facts_->params.name) || named(facts_->bindings.name) ||
           syntax().declares(name);
}

/// `x.run`, `x::run`, whatever `x` is.
NameVerdict FileNames::through(const NameSubject& subject, const Place& place,
                               std::uint32_t begin) {
    if (subject.lexical) {
        return NameVerdict::explained;
    }
    const bool path = place.kind == Place::Kind::path;
    const bool any = subject.member || subject.nested; // declared in a type
    if (place.receiver == "?") {
        return any || path ? NameVerdict::open : NameVerdict::explained;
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
    if (self_word(root) && root.size() == place.receiver.size()) {
        return own(subject, root, begin);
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
    if (any && last != subject.owner && subject.namesake_in(last)) {
        return NameVerdict::explained; // `Color.RED`: that type has its own
    }
    if (const auto rows = binding(root, begin); !rows.empty()) {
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
    const auto at = static_cast<std::uint32_t>(root.data() - text_.data());
    const auto end = at + static_cast<std::uint32_t>(root.size());
    const bool value =
        self_word(root) || syntax().at(at, end).kind == Place::Kind::local || declares(root);
    if (!value && (brought_unseen(root, subject) || companion(root))) {
        return NameVerdict::open;
    }
    if (!value) {
        const auto& spoken = place.language == nullptr ? *language_ : *place.language;
        const bool type_like = !root.empty() && root.front() >= 'A' && root.front() <= 'Z';
        if ((path || type_like) && type_parameter(text_, root)) {
            return NameVerdict::open; // `T::run()`
        }
        if (path && type_like && in_a_macros_body(begin, true)) {
            return NameVerdict::open; // gtest's `TestFixture::run()`: the macro declares it
        }
        // `console`, `string`: a language that has values of its own. In Rust and C a
        // value nothing declares stands in a macro, which no tree describes.
        const bool own_values = !spoken.rules().receivers.implicit_self && spoken.id() != "rust" &&
                                speech(spoken.id()) != "c";
        if ((path || type_like || own_values) && outside(root)) {
            return NameVerdict::explained; // `console`, `Math`, `std`: the language's own
        }
    } else if (!path) {
        std::vector<std::uint32_t> bound;
        for (std::uint32_t i = 0; i < facts_->bindings.size(); ++i) {
            if (facts_->str(facts_->bindings.name[i]) == root) {
                bound.push_back(i);
            }
        }
        // `api = Api()` says what `api` is where nothing else may be assigned to it, as to
        // TypeScript's `let api: any`.
        const auto spoken = place.language == nullptr ? language_->id() : place.language->id();
        const auto seen = facts_->binding_at(bound, enclosing(at), at);
        if (seen.row && !holds_anything(spoken) && speech(spoken) != speech("typescript") &&
            root.size() == place.receiver.size()) {
            if (excludes(facts_->str(facts_->bindings.type[*seen.row]), subject)) {
                return NameVerdict::explained;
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
    if (scope || (value && (place.loaded || holds_module(text_, root)))) {
        return NameVerdict::open;
    }
    // A value's member: of a type that has one of that name, where the workspace has
    // any, and else maybe of a module.
    const auto& spoken = place.language == nullptr ? *language_ : *place.language;
    const bool members = std::ranges::any_of(
        subject.namesakes(), [](const auto& other) { return !other.second.empty(); });
    // Go's `struct { Till }` has a field of the type's name, no definition of its own.
    const bool embedded = subject.type && spoken.id() == "go";
    return value && !members && (embedded || module_is_value(spoken.id())) ? NameVerdict::open
                                                                           : NameVerdict::explained;
}

/// `run` with nothing before it.
NameVerdict FileNames::plain(const NameSubject& subject, const Place& place, std::uint32_t begin) {
    const auto& spoken = place.language == nullptr ? *language_ : *place.language;
    const auto& rules = spoken.rules().receivers;
    const auto types = types_around(begin);
    const bool in_owner = std::ranges::find(types, subject.owner) != types.end();
    if (subject.member && subject.language == "elixir") {
        // `Map.get(till, :cash)`, and `{@till.cash}` in a `~H`, which is not read as Elixir. A
        // bare `cash` is a variable or a call.
        const bool key = begin != 0 && (text_[begin - 1] == ':' || text_[begin - 1] == '.');
        return key ? NameVerdict::open : NameVerdict::explained;
    }
    if (subject.member) {
        if (!rules.implicit_self) {
            return in_owner && !types.empty() && types.front() == subject.owner &&
                           subject.in_file(file_) && enclosing(begin) != kNone &&
                           names_type(facts_->defs.kind[enclosing(begin)])
                       ? NameVerdict::open // a class body reads its own names bare
                       : NameVerdict::explained;
        }
        if (in_owner) {
            return NameVerdict::open;
        }
        if (types.empty()) {
            // Ruby evaluates a block for another object (`configure { run 1 }`), as Kotlin does
            // (`till.apply { run(1) }`, `fun Till.more() = run(1)`), and Scala imports an
            // object's members (`import shop.Till.{run => go}`).
            return spoken.id() == "ruby" || spoken.id() == "kotlin" || spoken.id() == "scala" ||
                           in_a_macros_body(begin)
                       ? NameVerdict::open
                       : NameVerdict::explained;
        }
        const bool own_name = std::ranges::any_of(subject.namesakes(), [&](const auto& n) {
            return !n.second.empty() && std::ranges::find(types, n.second) != types.end() &&
                   !beside_its_own(n.second, subject);
        });
        return own_name ? NameVerdict::explained : NameVerdict::open;
    }
    if (const auto ours = imported(subject, begin)) {
        return *ours ? NameVerdict::open : NameVerdict::explained;
    }
    if (subject.in_file(file_)) {
        return NameVerdict::open;
    }
    if (subject.file_only) {
        return NameVerdict::explained;
    }
    const auto same_directory = [&] {
        const auto directory = [&](std::uint32_t file) {
            const std::string_view path = snap_.files()[file]->path;
            return path.substr(0, path.rfind('/') + 1);
        };
        return std::ranges::any_of(
            subject.files, [&](std::uint32_t f) { return directory(f) == directory(file_); });
    };
    const auto wildcard = [&] {
        const auto& imports = facts_->imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto spec = facts_->str(imports.spec[i]);
            bool star = spec.ends_with('*') || spec.ends_with("._");
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts_->str(imports.bound_names[imports.first_bound[i] + k]);
                star = star || bound == "*" || bound == ".";
            }
            if (star && brings(subject, i)) {
                return true;
            }
        }
        return false;
    };
    const bool script = speech(spoken.id()) == script_speech;
    switch (script ? UnseenNames::es_module : rules.unseen_names) {
    case UnseenNames::module:
        return wildcard() || (rules.directory_package && same_directory()) ||
                       spoken.id() == "rust" // a macro or a glob may bring it
                   ? NameVerdict::open
                   : NameVerdict::explained;
    case UnseenNames::es_module: {
        const bool global = std::ranges::any_of(subject.nodes, [&](std::uint32_t node) {
            const auto& ref = snap_.graph().ref(node);
            const auto& facts = snap_.files()[ref.file]->extracted->surface();
            return facts.is_script() && facts.ambient_module(snap_.row_def(ref.row)) == kNone;
        });
        return global && !has_its_own(subject) ? NameVerdict::open : NameVerdict::explained;
    }
    case UnseenNames::package:
        return wildcard() || same_directory() ? NameVerdict::open : NameVerdict::explained;
    default:
        return NameVerdict::open;
    }
}

NameVerdict FileNames::by_place(const NameSubject& subject, const Place& place, std::uint32_t begin,
                                std::uint32_t end) {
    const bool any = subject.member || subject.nested;
    switch (place.kind) {
    case Place::Kind::text:
    case Place::Kind::other_name:
        return NameVerdict::explained;
    case Place::Kind::quoted:
        return NameVerdict::quoted;
    case Place::Kind::local:
        // `store.save()` in `def test_total(store)`: renamed with the fixture, or it is broken.
        if (const auto handed = by_provided(subject, place.declared)) {
            return *handed == NameVerdict::known ? NameVerdict::along : *handed;
        }
        // A function or constant of a callback is a symbol and a local at once.
        for (std::uint32_t d = 0; d < facts_->defs.size(); ++d) {
            const auto name = facts_->defs.name_range[d].bytes;
            if (name.begin <= place.declared && place.declared < name.end &&
                node_of(d) != kNoIndex && subject.has_node(node_of(d))) {
                return NameVerdict::open;
            }
        }
        return place.loaded || (subject.member && place.shorthand) ? NameVerdict::open
                                                                   : NameVerdict::explained;
    case Place::Kind::key:
        if (language_->id() == "go" && !any) {
            return plain(subject, place, begin); // `map[int]string{key: "a"}` reads `key`
        }
        if (const auto import = import_of_key(begin, end)) {
            return by_import(subject, *import);
        }
        return !subject.lexical && (place.loaded || any) ? NameVerdict::open
                                                         : NameVerdict::explained;
    case Place::Kind::label:
        return subject.member && (self_word(place.receiver) || place.receiver == "new" ||
                                  sets_fields(place.receiver) || related(place.receiver, subject))
                   ? NameVerdict::open // Kotlin's `Till(val run: Int)` is both
                   : NameVerdict::explained;
    case Place::Kind::member:
    case Place::Kind::path:
        return place.receiver.empty() ? plain(subject, place, begin)
                                      : through(subject, place, begin);
    case Place::Kind::plain:
        if (subject.member && place.shorthand) {
            return NameVerdict::open; // `const { run } = till`, outside every function
        }
        break;
    }
    if (const auto import = import_at(begin, end)) {
        return by_import(subject, *import);
    }
    return plain(subject, place, begin);
}

/// Whether the place can be nothing but the symbol: the name is brought in from its
/// file, or its type or module is what stands before it.
bool FileNames::proves(const NameSubject& subject, const Place& place, std::uint32_t begin) {
    if (place.kind == Place::Kind::plain) {
        const auto another = [&](const Namesake& other) {
            return snap_.row_file(other.first) == file_ &&
                   !ours(subject, name_owner(snap_, other.first));
        };
        const auto doubtful = [&](const SymbolPart& part) {
            return !part.proven && snap_.row_file(part.row) == file_;
        };
        return !subject.member && !subject.nested &&
               (from_its_file(subject, subject.name, subject.name, begin) ||
                (binding(subject.name, begin).empty() && subject.in_file(file_) &&
                 std::ranges::none_of(subject.namesakes(), another) &&
                 std::ranges::none_of(subject.parts(), doubtful)));
    }
    if (place.kind != Place::Kind::member && place.kind != Place::Kind::path) {
        return false;
    }
    if (self_word(place.receiver)) {
        return in_its_type(subject, begin);
    }
    if (subject.member || subject.nested) {
        return place.receiver == subject.owner &&
               (subject.in_file(file_) ||
                from_its_file(subject, subject.owner, subject.owner, begin)) &&
               of_its_owner(subject, place.receiver, begin);
    }
    // The module itself, not something of its own that has such a member.
    return from_its_file(subject, place.receiver, {}, begin) &&
           std::ranges::none_of(snap_.exact(place.receiver),
                                [&](Row row) { return subject.in_file(snap_.row_file(row)); });
}

} // namespace ulsp::indexer
