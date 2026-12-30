#include "analysis/types/annotate.hpp"

#include "analysis/extract/python_names.hpp"
#include "places.hpp"
#include "value_writes.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {
namespace {

/// The types declared in a class, a function or a namespace.
class LocalTypes {
public:
    LocalTypes(const TypeRules& rules, const extract::FileFacts& facts)
        : facts_(facts), in_classes_(classes_scope_types(rules.style)) {
        const bool c = facts.language == "c";
        const auto& defs = facts.defs;
        StringMap<std::uint32_t> named;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (!extract::names_type(defs.kind[d])) {
                continue;
            }
            const std::string name(facts.str(defs.name[d]));
            if (defs.parent[d] == extract::kNone ||
                defs.kind[defs.parent[d]] == extract::DefKind::module) {
                top_.insert(name);
            }
            if (defs.parent[d] == extract::kNone) {
                continue;
            }
            // Ruby's names say their module. A class of a C# or PHP namespace is the file's.
            const auto parent = defs.parent[d];
            if (c ||
                (rules.nested_types.empty() && defs.kind[parent] != extract::DefKind::module)) {
                const auto around = c ? kEverywhere : defs.range[parent].bytes;
                hide(name, around);
                hide(std::string(extract::kTag) + name, around);
            }
            const auto [same, first] =
                named.try_emplace(std::string(facts.str(defs.qualified_name[d])), d);
            if (first) {
                at_.emplace(defs.name_range[d].bytes.begin, d);
            } else {
                at_.erase(defs.name_range[same->second].bytes.begin);
            }
        }
        if (in_classes_) {
            places_.emplace(facts, [this](std::uint32_t at, std::string_view name) {
                return hidden(at, name);
            });
        }
    }

    /// The hint for a type that one of these is; empty for any other, and where a
    /// definition declares two of one name, which kLocalType cannot tell apart.
    std::string hint(const FileTypes& types, TermId type) const {
        const auto local = at_.find(types.declared_at(type));
        return local == at_.end()
                   ? std::string{}
                   : std::string(extract::kLocalType) +
                         std::string(facts_.str(facts_.defs.qualified_name[local->second]));
    }

    /// `hint`, whose first name is that of a type no scope declares, for a lookup from byte
    /// `at`: the file's (kFileType) where one of these has the name. In a class that has a
    /// type of the name, and a file that has none, kUndecided: another file's, or this one.
    /// A name written in another place than `in`, the definition around `at`, says which (Places).
    std::string seen_from(std::uint32_t at, std::uint32_t in, std::string hint) const {
        const auto whole = std::string_view(hint).substr(0, hint.find(' '));
        const auto name = extract::wrapped(whole).type;
        // `Option<Row>`: what is around the argument is lost where `Row` is one of these.
        for (auto given = extract::wrapped(whole).argument; !given.empty();
             given = extract::wrapped(given).argument) {
            given = given.substr(0, extract::first_step(given));
            if (hidden(at, extract::wrapped(given).type)) {
                return std::string(extract::kUndecided);
            }
        }
        if (!hidden(at, name)) {
            return places_ ? places_->seen_from(in, std::move(hint)) : hint;
        }
        return in_classes_ && !top_.contains(name) ? std::string(extract::kUndecided)
                                                   : std::string(extract::kFileType) + hint;
    }

private:
    static constexpr extract::Span kEverywhere{.begin = 0, .end = extract::kNone};

    bool hidden(std::uint32_t at, std::string_view name) const {
        const auto hides = hides_.find(name);
        if (hides == hides_.end()) {
            return false;
        }
        const auto after = std::ranges::upper_bound(hides->second, at, {}, &extract::Span::begin);
        return after != hides->second.begin() && at < std::prev(after)->end;
    }

    /// Definitions come in document order, one inside another or after it: the outermost stay.
    void hide(const std::string& name, extract::Span around) {
        auto& spans = hides_[name];
        if (spans.empty() || around.begin >= spans.back().end) {
            spans.push_back(around);
        }
    }

    const extract::FileFacts& facts_;
    FlatMap<std::uint32_t, std::uint32_t> at_; // by where their names stand
    StringMap<std::vector<extract::Span>> hides_;
    std::set<std::string, std::less<>> top_; // the types of the file or of a namespace in it
    bool in_classes_;
    std::optional<Places> places_; // of a language whose classes scope types
};

/// In which definitions the function that a value comes from is another one. A call of `open` that
/// nothing in the file is behind leads to another file's; what it gave is read in a function with
/// an `open` of its own as well, and there the resolver would find that one.
class Hidden {
public:
    Hidden(const FileTypes& types, const extract::FileFacts& facts)
        : types_(types), facts_(facts) {}

    /// Of a value whose path starts at `base`, which definition `in` reads.
    bool in(std::uint32_t in, TermId base) {
        const auto [known, fresh] = by_type_.try_emplace(base, nullptr);
        if (fresh) {
            known->second = behind(base);
        }
        const auto* const having = known->second;
        for (; having != nullptr && !having->empty() && in != extract::kNone;
             in = facts_.defs.parent[in]) {
            if (std::ranges::find(*having, in) != having->end()) {
                return true;
            }
        }
        return false;
    }

private:
    using Rows = std::vector<std::uint32_t>;

    const Rows* behind(TermId base) {
        const auto function = types_.external_callee(base);
        const auto taken = function.empty() ? types_.nominal_name(base) : ""; // `on(1)`
        const auto callee =
            function.empty() ? extract::taken(taken).callee : extract::called(function).name;
        if (callee.empty()) {
            return nullptr;
        }
        // `label('a')` and `label('b')` are two types of one function.
        const auto [known, fresh] = having_.try_emplace(std::string(callee));
        if (fresh) {
            known->second = having(known->first);
        }
        return &known->second;
    }

    /// The definitions that have a function or a variable `name` for themselves.
    Rows having(std::string_view name) const {
        Rows out;
        const auto& defs = facts_.defs;
        const auto own = [&](extract::StrRef of, std::uint32_t scope) {
            if (scope != extract::kNone && !extract::owns_members(defs.kind[scope]) &&
                facts_.str(of) == name) {
                out.push_back(scope);
            }
        };
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            own(defs.name[d], defs.parent[d]);
        }
        for (std::uint32_t b = 0; b < facts_.bindings.size(); ++b) {
            own(facts_.bindings.name[b], facts_.bindings.scope[b]);
        }
        return out;
    }

    const FileTypes& types_;
    const extract::FileFacts& facts_;
    std::map<std::string, Rows> having_; // by the function; by_type_ points into it
    FlatMap<TermId, const Rows*> by_type_;
};

/// The type a hint says a value of `type` has: its name, or a path that leads there. `at` is in
/// definition `in`.
std::string hint_of(const FileTypes& types, const LocalTypes& locals, TermId type, std::uint32_t at,
                    std::uint32_t in) {
    if (auto name = types.hint(type); !name.empty()) {
        return locals.seen_from(at, in, std::move(name));
    }
    if (auto local = locals.hint(types, type); !local.empty()) {
        return local;
    }
    if (const auto callee = types.external_callee(type); !callee.empty()) {
        return std::string(callee) + "()";
    }
    auto path = types.foreign_path(type, true);
    return path.empty() ? path : locals.seen_from(at, in, std::move(path));
}

/// Defs::receiver of each method in an object literal: the type the literal is written for.
void implemented(const FileTypes& types, const LocalTypes& locals, extract::FileFacts& facts,
                 const std::function<extract::StrRef(std::string_view)>& add) {
    if (types.implemented().empty()) {
        return;
    }
    FlatMap<std::uint64_t, std::uint32_t> methods;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == extract::DefKind::method) {
            methods.emplace(key(facts.defs.name_range[d].bytes), d);
        }
    }
    for (const auto& each : types.implemented()) {
        const auto method = methods.find(key(each.name));
        if (method == methods.end()) {
            continue;
        }
        const auto hint = hint_of(types, locals, each.type, each.name.begin, method->second);
        if (hint.empty() || hint == extract::kUndecided || hint.starts_with(extract::kInPlace)) {
            continue; // one written in place: its members are no type's, to be implemented
        }
        facts.defs.receiver.resize(facts.defs.size());
        facts.defs.receiver[method->second] = add(hint);
    }
}

/// Python: `Store .` of a value that is a class which the file defines or imports. A builtin's
/// members are nobody's here.
class HeldClasses {
public:
    HeldClasses(const FileTypes& types, const extract::FileFacts& facts)
        : types_(types), facts_(facts) {}

    /// Empty for any other value.
    std::string of(TermId type) {
        auto held = types_.class_itself(type);
        if (!held.empty() && ours_.empty()) { // few files have one
            for (const auto* names : {&facts_.imports.bound_names, &facts_.defs.name}) {
                for (const auto name : *names) {
                    ours_.emplace(facts_.str(name));
                }
            }
        }
        const auto name = std::string_view(held).substr(0, held.find(' '));
        return ours_.contains(name) ? held : std::string{};
    }

private:
    const FileTypes& types_;
    const extract::FileFacts& facts_;
    std::set<std::string, std::less<>> ours_;
};

} // namespace

void annotate(const FileTypes& types, extract::FileFacts& facts, TSNode root,
              std::string_view source) {
    if (types.exhausted()) {
        return; // nothing is trusted: the columns stay empty
    }
    FlatMap<std::uint64_t, const Site*> receivers;
    FlatMap<std::uint64_t, const Site*> defs;
    for (const auto& s : types.sites()) {
        if (!types.readable(s)) {
            continue;
        }
        if (s.kind == SiteKind::receiver || s.kind == SiteKind::undecided) {
            receivers.emplace(key(s.span), &s);
        } else if (s.kind == SiteKind::def_type) {
            defs.emplace(key(s.span), &s);
        }
    }
    StringMap<extract::StrRef> added;
    auto add = [&](std::string_view text) {
        if (const auto it = added.find(text); it != added.end()) {
            return it->second;
        }
        const extract::StrRef ref{.offset = static_cast<std::uint32_t>(facts.strings.size()),
                                  .length = static_cast<std::uint32_t>(text.size())};
        facts.strings.append(text);
        added.emplace(std::string(text), ref);
        return ref;
    };
    auto& refs = facts.refs;
    const LocalTypes locals(types.rules(), facts);
    // `hint`, behind the members that its type rests on.
    const auto held = [&](const Site& s, std::string hint) {
        const auto on = types.rests_on(s.origin);
        return on.empty() ? std::move(hint) : std::string(extract::kHeld) + on + ";" + hint;
    };
    // `row grade()` of another file, `local:run.Row grade()` of a base of the `Row` in `run`.
    const auto elsewhere = [&](TermId type, bool itself = false) {
        return types.foreign_path(type, itself, locals.hint(types, types.foreign_base(type)));
    };
    // `Color.RED.label()`: read as the path of a type by its capital, and maybe a value's. Where
    // the type does not decide, the path does.
    const bool jvm = types.rules().style == Style::java || types.rules().style == Style::kotlin;
    const bool script = types.rules().style == Style::typescript;
    // Of `own` after `const own = repo` that it is `repo` (extract::name_itself). `repo.find()`
    // spells the name, and needs no hint.
    const auto on_name = [&](std::uint32_t r, TermId type) {
        auto path = elsewhere(type, script);
        const auto on = facts.str(refs.receiver[r]);
        const bool spelled = on != "window" && extract::name_itself(path) == on;
        return spelled ? std::string{} : path;
    };
    Hidden hidden(types, facts);
    // Whether the function that a value of `type` comes from is another one in definition `in`.
    const auto hides = [&](std::uint32_t in, TermId type) {
        return script && in != extract::kNone && hidden.in(in, types.foreign_base(type));
    };
    const bool python = types.rules().style == Style::python;
    HeldClasses classes(types, facts);
    // How often the module gives a name a value that is no definition's.
    StringMap<std::size_t> given;
    for (std::uint32_t k = 0; python && k < facts.literals.size(); ++k) {
        if (extract::gives_a_value(facts.str(facts.literals.label[k]))) {
            ++given[std::string(facts.str(facts.literals.value[k]))];
        }
    }
    // `with(till) { open() }` is called on nothing, and its block runs on the till.
    const auto runs_on_given = [&](std::uint32_t r) {
        const auto& names = types.rules().rebinds_self;
        return refs.context[r] == extract::RefContext::call &&
               std::ranges::find(names, facts.str(refs.name[r])) != names.end();
    };
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if ((refs.receiver[r].length == 0 && !runs_on_given(r)) ||
            (refs.receiver_is_path[r] != 0 && !jvm) ||
            (refs.context[r] == extract::RefContext::inherit &&
             refs.receiver_type[r].length != 0)) { // what Ruby's `C.include(Web::M)` is made into
            continue;
        }
        const auto it = receivers.find(key(refs.range[r].bytes));
        const bool as_path = refs.receiver_is_path[r] != 0;
        if (it != receivers.end() && it->second->kind == SiteKind::undecided && !as_path) {
            refs.receiver_type[r] = add(extract::kUndecided);
            refs.receiver_via[r] = extract::TypeVia::type;
            continue;
        }
        if (it == receivers.end() || types.null_answers(it->second->type) ||
            hides(refs.enclosing[r], it->second->type)) {
            continue;
        }
        const auto at = refs.range[r].bytes.begin;
        const auto in = refs.enclosing[r];
        const auto say = [&](const std::string& hint, extract::TypeVia via) {
            if (as_path && hint == extract::kUndecided) {
                return;
            }
            refs.receiver_type[r] = add(held(*it->second, counted_from(facts, in, hint)));
            refs.receiver_via[r] = via;
        };
        const auto type = it->second->type;
        if (!types.nominal_name(type).empty()) {
            const auto hint = types.hint(type); // `run(0)`, what `run` takes: a path of one step
            say(locals.seen_from(at, in, hint), extract::taken(hint).callee.empty()
                                                    ? extract::TypeVia::type
                                                    : extract::TypeVia::member_path);
        } else if (const auto local = locals.hint(types, type); !local.empty()) {
            say(local, extract::TypeVia::type);
        } else if (const auto own = types.built_in(type); !own.empty()) {
            say(locals.seen_from(at, in, std::string(own)), extract::TypeVia::type);
        } else if (const auto callee = types.external_callee(type); !callee.empty()) {
            say(std::string(callee), extract::TypeVia::call_result);
        } else if (auto path = on_name(r, type); !path.empty()) {
            say(locals.seen_from(at, in, std::move(path)), extract::TypeVia::member_path);
        } else if (python) {
            const auto on = facts.str(refs.receiver[r]);
            const auto times = given.find(on.substr(0, on.find('.')));
            const auto beside = types.beside_import(on, facts.str(refs.name[r]),
                                                    times == given.end() ? 0 : times->second);
            if (beside == Beside::may_have) {
                say(std::string(extract::kUndecided), extract::TypeVia::type);
            } else if (beside == Beside::lacks) {
                refs.receiver_type[r] = add(extract::kOthersLack);
            } else if (auto cls = classes.of(type);
                       !cls.empty() && cls.substr(0, cls.find(' ')) != on) {
                say(locals.seen_from(at, in, std::move(cls)), extract::TypeVia::member_path);
            }
        }
    }
    auto& d = facts.defs;
    const bool c = facts.language == "c";
    const bool typescript = types.rules().closed_classes;
    std::vector<std::uint32_t> providers;
    for (std::uint32_t t = 0; t < facts.tests.size(); ++t) {
        if (extract::provides(facts.tests.kind[t])) {
            providers.push_back(facts.tests.def[t]);
        }
    }
    std::ranges::sort(providers);
    // Copies: `add` moves the text. What a function gives that the file neither imports nor has,
    // `parseInt(x)`, no other file can say, and all of them would hold its name
    // (reduce_to_surface).
    std::vector<std::string> functions;
    for (std::size_t n = 0; typescript && n < facts.imports.bound_names.size(); ++n) {
        functions.emplace_back(facts.str(facts.imports.bound_names[n]));
    }
    for (std::uint32_t i = 0; typescript && i < d.size(); ++i) {
        if (extract::callable(d.kind[i])) { // `ReturnType<typeof create>`
            functions.emplace_back(facts.str(d.name[i]));
        }
    }
    std::ranges::sort(functions);
    for (std::uint32_t i = 0; i < d.size(); ++i) {
        const auto it = defs.find(key(d.name_range[i].bytes));
        if (it == defs.end() || types.null_answers(it->second->type) ||
            facts.str(d.type[i]).starts_with(extract::kTellsType) ||
            (script && types.self_or_other(it->second->origin)) || hides(i, it->second->type)) {
            continue; // what is called on it may be nil's, or of a class below
        }
        // A constant is made once, by the class whose body writes it, as an enum's member is.
        const bool once =
            d.kind[i] == extract::DefKind::constant || d.kind[i] == extract::DefKind::enum_member;
        const auto type = it->second->type;
        // C's column says a typedef's struct as it is spelled.
        const auto seen = [&](std::string hint) {
            return c ? hint
                     : counted_from(
                           facts, i,
                           locals.seen_from(d.name_range[i].bytes.begin, i, std::move(hint)));
        };
        const auto say = [&](std::uint32_t row, const Site& site, std::string hint) {
            if (hint != extract::kUndecided) {
                d.type[row] = add(held(site, std::move(hint)));
            }
        };
        // `box.held`, where a Repo wrote `box.held = self`, is of no Box.
        const auto self = types.self_of(type);
        const auto around =
            d.parent[i] == extract::kNone ? std::string_view{} : facts.str(d.name[d.parent[i]]);
        if (!self.empty() && (script || !once) && (!(python || script) || around == self)) {
            say(i, *it->second, std::string(extract::kSelfType));
        } else if (auto name = types.hint(type, around); !name.empty()) {
            say(i, *it->second, seen(std::move(name)));
        } else if (const auto local = c ? std::string{} : locals.hint(types, type);
                   !local.empty()) {
            d.type[i] = add(held(*it->second, local));
        } else if (const auto callee = types.external_callee(type);
                   !callee.empty() &&
                   (python || std::ranges::binary_search(functions, extract::called(callee).name) ||
                    std::ranges::binary_search(providers, i))) {
            // `store = Store()` with an imported class, `store = make()` with an imported function;
            // `return Store()` of what nobody calls.
            d.type[i] = add(held(*it->second, std::string(callee) + "()"));
        } else if (const auto of = types.self_of(types.foreign_base(type));
                   (python || script) && !of.empty() && of == around) {
            // `this.me()`, where a base in another file has `me`: of whom this one is read of.
            say(i, *it->second, types.foreign_path(type, false, std::string(extract::kSelfType)));
        } else if (auto path = elsewhere(type, script); !path.empty()) {
            // Another file's members: the resolver walks them.
            say(i, *it->second, seen(std::move(path)));
        } else if (auto cls = python ? classes.of(type) : std::string{}; !cls.empty()) {
            say(i, *it->second, seen(std::move(cls))); // `kind = Store`
        }
    }
    implemented(types, locals, facts, add);
    value_writes(types, facts, root, source);
}

} // namespace ulsp::analysis::types
