// Tier 3 receivers: members reached through a type, named or proven by the type engine.
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

/// Where a member reached on a class's name says it is the class's. Kotlin calls
/// nothing but a companion's or an object's member there; in Rust, Python and
/// Go any function of the type may be, and gives the same either way.
bool marks_statics(std::string_view language) {
    return language != "kotlin" && language != "rust" && language != "python" && language != "go";
}

} // namespace

std::optional<SymRef> Lookup::c_typedef_target(SymRef type, Provenance& provenance) {
    constexpr int kMaxHops = 4; // `typedef A B; typedef B C;`, and cycles in broken source
    for (int hop = 0; hop < kMaxHops; ++hop) {
        const auto& defs = rec(type.file).surface().defs;
        if (defs.kind[type.def] != DefKind::type) {
            return type;
        }
        // Nested definitions follow their parent: the struct it defines is next.
        if (const auto next = type.def + 1; next < defs.size() && defs.parent[next] == type.def &&
                                            defs.kind[next] == DefKind::class_) {
            return SymRef{type.file, next};
        }
        const auto& facts = rec(type.file).surface();
        const auto target = facts.str(defs.type[type.def]);
        if (target.empty()) {
            return type;
        }
        Lookup there(ws_, type.file, facts, consulted_, stems_);
        there.at_ = defs.range[type.def].bytes.end;
        const auto next = there.type_named(target, defs.parent[type.def], provenance);
        if (!next) {
            return std::nullopt;
        }
        type = *next;
    }
    return std::nullopt;
}

Outcome Lookup::member_of_type(std::string_view type, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    Provenance p = Provenance::resolved;
    if (auto cls = type_named(type, enclosing, p)) {
        if (self_.language == "c") {
            cls = c_typedef_target(*cls, p);
        }
        return cls ? Outcome::of(member_of(*cls, name, context, 0), p) : Outcome{};
    }
    // Rust shows a type a file can spell: one not found comes from a crate.
    if (self_.language == "rust") {
        return {};
    }
    // `import java.lang.Integer;` binds the name to a class outside the index: no
    // `Integer` of this package is meant, whatever its qualified name.
    if ((self_.language == "java" || self_.language == "kotlin") &&
        imported(consult(type), type, RefContext::type, enclosing).kind ==
            Outcome::Kind::external) {
        return {};
    }
    // A Lua class table or a namespace: `Account.deposit` by qualified name.
    if (auto o = qualified(type, name, context, enclosing); o.certain() && !unimported(o)) {
        return o;
    }
    return {};
}

std::vector<std::uint32_t> Lookup::bindings_around(Sid name, std::uint32_t enclosing) const {
    const auto rows = self_.bindings.find(name);
    std::vector<std::uint32_t> out;
    for (auto scope = enclosing; !rows.empty(); scope = facts_.defs.parent[scope]) {
        const auto here = std::ranges::equal_range(
            rows, scope, {}, [&](std::uint32_t row) { return facts_.bindings.scope[row]; });
        out.insert(out.end(), here.begin(), here.end());
        if (scope == extract::kNone) {
            break;
        }
    }
    ws_.candidates_examined += out.size();
    return out;
}

std::optional<Lookup::TypeIn> Lookup::type_of(SymRef target) {
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    const auto& called = rec(target.file);
    if (called.language == "python" && called.surface().defs.kind[target.def] == DefKind::class_) {
        consult("__new__");
        const auto constructors = find_member(target, "__new__", RefContext::call, 0);
        if (!constructors || constructors->size() > 1) {
            return std::nullopt;
        }
        if (!constructors->empty()) {
            target = constructors->front();
            if (rec(target.file).surface().defs.kind[target.def] != DefKind::method) {
                return std::nullopt;
            }
        }
    }
    const auto& facts = rec(target.file).surface();
    // A class called (`Store()`, Python) makes an instance of itself.
    const auto type = class_like(facts.defs.kind[target.def])
                          ? facts.str(facts.defs.name[target.def])
                          : facts.str(facts.defs.type[target.def]);
    if (type.empty()) {
        return std::nullopt;
    }
    const TypeIn in{.type = type, .file = target.file, .enclosing = target.def};
    if (type.find(' ') == std::string_view::npos) {
        return in;
    }
    // `Shop::Cache . new()~.`: what another file's members give, walked from
    // where the definition is. A path may lead through definitions whose
    // types are paths again: a few deep, then unknown, never a cycle.
    constexpr std::uint8_t kMaxWalks = 4;
    if (walks_ >= kMaxWalks || type.substr(0, type.find(' ')).ends_with("()")) {
        return std::nullopt; // a callee's result: looked up only where it is called
    }
    ++walks_;
    auto at = walk(in, type.substr(type.find(' ') + 1));
    --walks_;
    return at;
}

std::optional<Lookup::TypeIn> Lookup::walk(TypeIn at, std::string_view path) {
    at.type = at.type.substr(0, at.type.find(' '));
    std::optional<TypeIn> here = at;
    while (here && !path.empty()) {
        const auto next = path.find(' ');
        here = step(*here, path.substr(0, next));
        path = next == std::string_view::npos ? std::string_view{} : path.substr(next + 1);
    }
    return here;
}

std::optional<Lookup::TypeIn> Lookup::step(const TypeIn& in, std::string_view member) {
    if (member == extract::kClassItself) {
        auto itself = in;
        itself.itself = true;
        return itself;
    }
    // `apply()~`, `store~IStore`: the member, or where the type has none the
    // object itself, or that type; `new()~.` an instance of the class it is
    // called on (a class with no constructor of its own makes one). The type
    // of a bare `~`, a Ruby method, is not.
    std::optional<TypeIn> otherwise;
    if (const auto mark = member.find('~'); mark != std::string_view::npos && mark > 0) {
        otherwise = in;
        if (const auto type = member.substr(mark + 1); type == extract::kClassItself) {
            otherwise->itself = false;
        } else if (!type.empty()) {
            otherwise->type = type;
        }
        member = member.substr(0, mark);
    }
    // `find()`: what the method returns; `store`: the field's type.
    const bool called = member.ends_with("()");
    const auto name = called ? member.substr(0, member.size() - 2) : member;
    Lookup there(ws_, in.file, rec(in.file).surface(), consulted_, stems_);
    there.at_ = in.at;
    const auto o = there.member_of_type(in.type, name, called ? RefContext::call : RefContext::read,
                                        in.enclosing);
    // Kotlin: its own, an extension of that name the value may take, or the
    // standard scope function: the arguments decide, unread.
    if (otherwise && called && rec(in.file).language == "kotlin" &&
        (o.found() || there.kotlin_extensions(in.type, in.enclosing, name, nullptr))) {
        return std::nullopt;
    }
    if (otherwise && !o.found()) {
        // `extend Factory` may give the class a `new` of its own: unknown.
        Provenance p = Provenance::resolved;
        const auto cls = in.itself && !otherwise->itself && rec(in.file).language == "ruby"
                             ? there.type_named(in.type, in.enclosing, p)
                             : std::nullopt;
        return cls && there.ruby_extended(*cls) ? std::nullopt : otherwise;
    }
    // A Ruby constant is one name in the whole program: the only class called
    // that is proof enough (Lookup::named_base).
    const bool proven =
        o.provenance == Provenance::resolved ||
        (o.provenance == Provenance::name_unique && rec(in.file).language == "ruby");
    if (!o.certain() || !proven) {
        return std::nullopt;
    }
    const auto target = o.targets.front();
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    // `Repo.build` is no method of a Repo, and `repo.find` none of the class.
    if (const bool shared = rec(target.file).is_static(target.def);
        in.itself ? !shared && marks_statics(rec(in.file).language)
                  : shared && rec(in.file).language == "ruby") {
        return std::nullopt;
    }
    const auto kind = rec(target.file).surface().defs.kind[target.def];
    const bool callable = kind == DefKind::function || kind == DefKind::method;
    if (callable != called) {
        return std::nullopt; // a method's value, or a field called: not a type read here
    }
    if (const auto& facts = rec(target.file).surface();
        facts.str(facts.defs.type[target.def]) == extract::kSelfType) {
        return TypeIn{.type = in.type, .file = in.file, .enclosing = in.enclosing, .at = in.at};
    }
    return type_of(target);
}

Outcome Lookup::typed(const TypeHint& hint, std::string_view name, RefContext context,
                      std::uint32_t enclosing) {
    // Kotlin: an extension the value may take (of `T?`, of a base) is meant as
    // much as the member: never certain then, both candidates.
    // C has no methods: `s->ops->get(s)` calls through the field `get`, the
    // function pointer, and that field is what Tier 3 proved is called.
    const auto looked =
        self_.language == "c" && context == RefContext::call ? RefContext::read : context;
    const auto or_extensions = [&](Lookup& at, std::string_view type, std::uint32_t scope) {
        auto o = at.member_of_type(type, name, looked, scope);
        if (looked != context) { // a field alone holds a function to call
            std::erase_if(o.targets, [&](SymRef t) {
                return rec(t.file).surface().defs.kind[t.def] != DefKind::field;
            });
            o = Outcome::of(std::move(o.targets), o.provenance);
        }
        // C#: an extension method in scope here, where the type has none or beside one.
        auto p = Provenance::resolved;
        if (const auto cls =
                self_.language == "csharp" && ws_.names.extensions(consult(name)) != nullptr
                    ? at.type_named(type, scope, p)
                    : std::nullopt) {
            return csharp_extensions(std::move(o), *cls, p, name, context, enclosing);
        }
        if (auto all = o.targets; o.certain() && at.self_.language == "kotlin" &&
                                  at.kotlin_extensions(type, scope, name, &all)) {
            if (auto both = Outcome::of(std::move(all), Provenance::heuristic); !both.certain()) {
                return both; // an extension is the member itself (`fun Json.str()`) otherwise
            }
        }
        return o;
    };
    if (hint.via == extract::TypeVia::type) {
        return or_extensions(*this, hint.text, enclosing);
    }
    // `repo = makeRepo(); repo.find()`: the callee, proven, and its declared
    // type. A path (`makeRepo() find()`, `Repo store`) then walks members of
    // types from other files, each hop certain or the whole path unknown.
    auto path = hint.text;
    const auto space = path.find(' ');
    auto base = path.substr(0, space);
    path = space == std::string_view::npos ? std::string_view{} : path.substr(space + 1);
    std::optional<TypeIn> at;
    if (hint.via == extract::TypeVia::call_result || base.ends_with("()")) {
        if (base.ends_with("()")) {
            base.remove_suffix(2);
        }
        const auto callee = by_name(base, RefContext::call, enclosing);
        if (!callee.certain() || callee.provenance != Provenance::resolved) {
            return {};
        }
        at = type_of(callee.targets.front());
    } else if (path.starts_with(extract::kClassItself) && variable_named(base, enclosing)) {
        return {}; // `Repo.create()` where a variable is called Repo: not the class
    } else {
        at = TypeIn{.type = base, .file = file_, .enclosing = enclosing, .at = at_};
    }
    if (at) {
        at = walk(*at, path);
    }
    if (!at) {
        return {};
    }
    Lookup there(ws_, at->file, rec(at->file).surface(), consulted_, stems_);
    there.at_ = at->at;
    return or_extensions(there, at->type, at->enclosing);
}

} // namespace ulsp::analysis::resolve
