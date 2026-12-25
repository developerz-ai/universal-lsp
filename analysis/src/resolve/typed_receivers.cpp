// Tier 3 receivers: members reached through a type, named or proven by the type engine.
#include "closed_sets.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "inherited_types.hpp"
#include "lookup.hpp"
#include "ruby_lookup.hpp"
#include "shared_packages.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

/// The definition around `at` that is in no other one, or kNone.
std::uint32_t outermost(const extract::FileFacts& facts, std::uint32_t at) {
    auto top = at == extract::kNone ? at : extract::definition_at(facts, at);
    while (top != extract::kNone && facts.defs.parent[top] != extract::kNone) {
        top = facts.defs.parent[top];
    }
    return top;
}

/// The file scope as `at` sees it: where the definition around it starts.
std::uint32_t outside(const extract::FileFacts& facts, std::uint32_t at) {
    const auto top = outermost(facts, at);
    return top == extract::kNone ? at : facts.defs.range[top].bytes.begin;
}

/// The import statement that loads the module `type` is (extract::kModuleType).
std::optional<std::size_t> loads(const extract::FileFacts& facts, std::string_view type) {
    if (!type.starts_with(extract::kModuleType)) {
        return std::nullopt;
    }
    const auto& specs = facts.imports.spec;
    const auto row = std::ranges::find(specs, type.substr(extract::kModuleType.size()),
                                       [&](auto spec) { return facts.str(spec); });
    return row == specs.end() ? std::nullopt
                              : std::optional(static_cast<std::size_t>(row - specs.begin()));
}

} // namespace

/// Kotlin calls nothing but a companion's or an object's member there; in Rust, Python and
/// Go any function of the type may be, and gives the same either way.
bool marks_statics(std::string_view language) noexcept {
    return language != "kotlin" && language != "rust" && language != "python" && language != "go";
}

std::optional<SymRef> Lookup::type_named(std::string_view name, std::uint32_t enclosing,
                                         Provenance& provenance) {
    auto o = types_named(name, enclosing);
    if (self_.language == "c" && o.kind == Outcome::Kind::parked && at_ != extract::kNone) {
        // `node *node`: from there on the variable hides the type it is of, which the
        // file scope around the function still shows.
        o = cpp().c_name(name, RefContext::type, {.offset = outside(facts_, at_)});
    }
    if (!o.certain()) {
        return std::nullopt;
    }
    provenance = o.provenance;
    if (InheritedTypes(*this).leaves_doubt(name, o.targets.front(), enclosing)) {
        provenance = Provenance::heuristic;
    }
    return o.targets.front();
}

Outcome Lookup::types_named(std::string_view name, std::uint32_t enclosing) {
    auto o = [&]() -> Outcome {
        if (name.starts_with(extract::kFileType)) {
            const auto at = std::exchange(at_, outside(facts_, at_));
            auto named = types_named(name.substr(extract::kFileType.size()), extract::kNone);
            at_ = at;
            return named;
        }
        if (name.starts_with(extract::kLocalType)) {
            const auto whole = extract::untagged(name);
            const auto last = whole.substr(whole.find_last_of(".:\\") + 1); // npos + 1 is 0
            for (const auto row : self_.by_name.find(consult(last))) {
                if (extract::names_type(facts_.defs.kind[row]) &&
                    facts_.str(facts_.defs.qualified_name[row]) == whole) {
                    return Outcome::of({{file_, row}}, Provenance::resolved);
                }
            }
            return {};
        }
        if (name.starts_with(extract::kTag)) {
            return cpp().c_tag(extract::untagged(name), {.offset = at_, .enclosing = enclosing});
        }
        if (name.starts_with(extract::kModuleType)) { // `new api.Pool()`, api a loaded module
            const auto dot = name.rfind('.');
            const auto module = name.substr(0, dot);
            return loads(facts_, module)
                       ? member_of_type(module, name.substr(dot + 1), RefContext::type, enclosing)
                       : Outcome{};
        }
        if (name.find('.') != std::string_view::npos && sees_by_import()) {
            const auto type = type_at(name, enclosing); // `store.Finder`, of a module imported here
            return type ? Outcome::of({*type}, Provenance::resolved) : Outcome{};
        }
        // C#'s `Shop.Order` is what a reference spelled so means: a nested type, one of a
        // namespace, of an alias.
        if (const auto dot = name.rfind('.');
            self_.language == "csharp" && dot != std::string_view::npos) {
            return member(name.substr(0, dot), false, name.substr(dot + 1), RefContext::type,
                          enclosing, {});
        }
        // From the root, whatever is nearer; in Rust from a crate, which rust_path knows.
        if (self_.language != "cpp" && self_.language != "rust" && name.starts_with("::")) {
            const auto path = name.substr(2);
            consult(cpp_last(path));
            return qualified(cpp_parent(path), cpp_last(path), RefContext::type, extract::kNone);
        }
        // `A::B`, as C++, Ruby and Rust spell it; C++'s `::B` is in the global namespace.
        const bool global =
            self_.language == "cpp" && name.starts_with("::") && name.rfind("::") == 0;
        const auto parent = global ? name.substr(0, 2) : cpp_parent(name);
        if (parent.empty()) {
            return by_name(name, RefContext::type, enclosing);
        }
        if (self_.language == "cpp") {
            return cpp().outcome(cpp().qualified(parent, cpp_last(name), RefContext::type,
                                                 {.offset = at_, .enclosing = enclosing}),
                                 RefContext::type);
        }
        if (self_.language == "rust") {
            return rust_path(parent, cpp_last(name), RefContext::type, enclosing);
        }
        consult(cpp_last(name));
        return qualified(parent, cpp_last(name), RefContext::type, enclosing);
    }();
    // `use tokio_stream::{self as stream}`: a file as a module has no row, and is no type.
    // What else the name may be stays in doubt.
    std::erase_if(o.targets, [](SymRef target) { return target.def == extract::kNone; });
    if (o.targets.empty() && o.found()) {
        return {};
    }
    if (o.certain() &&
        rec(o.targets.front().file).surface().defs.kind[o.targets.front().def] == DefKind::macro) {
        return {}; // `#define Id int`: what it stands for is not read
    }
    return o;
}

std::optional<SymRef> Lookup::c_typedef_target(SymRef type, Provenance& provenance) {
    constexpr int kMaxHops = 4; // `typedef A B; typedef B C;`, and cycles in broken source
    for (int hop = 0; hop < kMaxHops; ++hop) {
        const auto& defs = rec(type.file).surface().defs;
        if (defs.kind[type.def] != DefKind::type) {
            return type;
        }
        if (const auto held = c_struct_in(rec(type.file).surface(), type.def)) {
            return SymRef{type.file, *held};
        }
        const auto target = rec(type.file).surface().str(defs.type[type.def]);
        if (target.empty()) {
            return type;
        }
        // By this unit, not the typedef's file: `struct S` may be another header's.
        const auto at = std::exchange(at_, c_place(type));
        const auto next = type_named(target, extract::kNone, provenance);
        at_ = at;
        if (!next) {
            return std::nullopt;
        }
        type = *next;
    }
    return std::nullopt;
}

Outcome Lookup::member_of_type(std::string_view type, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    if (const auto row = loads(facts_, type)) { // `(await import("./cmd")).run()`
        const auto& from = self_.imports[*row];
        auto o = in_exports(from.targets, name, context);
        if (o.kind == Outcome::Kind::none && context == RefContext::call) {
            o = in_exports(from.targets, name, RefContext::read); // `run = wrap(...)`
        }
        return o;
    }
    Provenance p = Provenance::resolved;
    if (auto cls = type_named(type, enclosing, p)) {
        if (self_.language == "c") {
            cls = c_typedef_target(*cls, p);
        } else if (self_.language == "rust") {
            cls = rust_unaliased(*cls);
        }
        if (!cls) {
            return {};
        }
        auto o = Outcome::of(member_of(*cls, name, context, 0), p);
        if (p == Provenance::resolved) {
            ClosedSets(*this).of_members(o, *cls);
        }
        return o;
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
    // `store.New()`, `conf.LIMIT`: no type, a module this file imports.
    if (sees_by_import()) {
        if (auto o = module_member(type, name, context, enclosing); o.certain()) {
            return o;
        }
    }
    if (InheritedTypes(*this).named(type, RefContext::type, enclosing).kind !=
        Outcome::Kind::none) {
        return {}; // a base may have the type: the file's by its name is a guess
    }
    if (auto o = SharedPackages(*this).of_file_class(type, name, context); o.certain()) {
        return o;
    }
    // A Lua class table or a namespace: `Account.deposit` by qualified name.
    if (auto o = qualified(type, name, context, enclosing);
        o.certain() && !unimported(o.targets.front())) {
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

std::uint32_t Lookup::c_place(SymRef def) const {
    const auto top = outermost(facts_, at_);
    if (def.file == file_ && top != extract::kNone && top != def.def) {
        const auto place = facts_.defs.range[def.def].bytes;
        if (outermost(facts_, place.begin) == top) {
            return place.begin; // of the same function: what is local there is meant
        }
    }
    return outside(facts_, at_); // no struct of the function around `at_`
}

std::optional<TypeIn> Lookup::type_of(SymRef target) {
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    const auto& called = rec(target.file);
    if (called.language == "python" &&
        extract::names_type(called.surface().defs.kind[target.def])) {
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
    const auto [members, type] = extract::held(extract::owns_members(facts.defs.kind[target.def])
                                                   ? facts.str(facts.defs.name[target.def])
                                                   : facts.str(facts.defs.type[target.def]));
    if (type.empty() || written_elsewhere(ws_, target.file, members, consulted_)) {
        return std::nullopt;
    }
    // A C unit is one file scope: what a header calls `struct S` is what this file does.
    const auto in = Wrappers::read(
        type, self_.language == "c"
                  ? TypeIn{.type = {}, .file = file_, .at = c_place(target)}
                  : TypeIn{.type = {}, .file = target.file, .enclosing = target.def});
    const auto first = extract::first_step(type);
    if (first == type.size()) {
        if (!type.ends_with("()")) {
            return in;
        }
        // What a provider gives is what it called: `return Store()`.
        Lookup there(ws_, target.file, facts, consulted_, stems_);
        there.walks_ = walks_ + 1;
        const auto callee = there.callee_of(type.substr(0, type.size() - 2), target.def);
        const bool certain = callee.certain() && callee.provenance == Provenance::resolved;
        return certain && walks_ < kMaxWalks ? there.type_of(callee.targets.front()) : std::nullopt;
    }
    // `Shop::Cache . new()~.`: what another file's members give, walked from
    // where the definition is.
    if (walks_ >= kMaxWalks || type.substr(0, first).ends_with("()")) {
        return std::nullopt; // a callee's result: looked up only where it is called
    }
    ++walks_;
    const auto speaker = std::exchange(ws_.speaker, target.file);
    auto at = walk(in, type.substr(first + 1));
    ws_.speaker = speaker;
    --walks_;
    return at;
}

std::optional<TypeIn> Lookup::step(const TypeIn& in, std::string_view member) {
    if (member == extract::kClassItself) {
        auto itself = in;
        itself.itself = true;
        return itself;
    }
    if (auto given = Wrappers(*this).step(in, member)) {
        return *given;
    }
    if (member.starts_with(extract::kSyntaxStep)) {
        // Of a type of the workspace what it does by it is not read, but that JavaScript's
        // `await` of what has no `then`, in any base of it, gives the very thing.
        if (member != extract::kAwaitStep ||
            ws_.languages.family(rec(in.file).language) != "javascript") {
            return std::nullopt;
        }
        Lookup there(ws_, in.file, rec(in.file).surface(), consulted_, stems_);
        there.at_ = in.at;
        auto proven = Provenance::resolved;
        const auto type = there.type_named(in.type, in.enclosing, proven);
        const auto then = type && proven == Provenance::resolved
                              ? find_member(*type, "then", RefContext::read, 0)
                              : std::nullopt;
        return then && then->empty() ? std::optional(in) : std::nullopt;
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
            *otherwise = Wrappers::read(type, in);
        }
        member = member.substr(0, mark);
    }
    // `find()`: what the method returns; `store`: the field's type; `start(1)`: what it takes.
    const bool called = member.ends_with("()");
    const auto [taker, parameter] = extract::taken(member);
    const auto name = called ? member.substr(0, member.size() - 2) : taker.empty() ? member : taker;
    Lookup there(ws_, in.file, rec(in.file).surface(), consulted_, stems_);
    there.at_ = in.at;
    there.walks_ = walks_;
    there.rust_value_ = !in.itself && there.self_.language == "rust";
    if (there.self_.language == "ruby") {
        there.ruby().ask_of(in.itself);
    }
    if (in.itself && !called && ws_.names.mixed(there.self_.family)) { // `Store.INSTANCE`
        Provenance p = Provenance::resolved;
        const auto cls = there.type_named(in.type, in.enclosing, p);
        if (cls && p == Provenance::resolved && SharedPackages(there).holds_object(*cls, name)) {
            auto object = in;
            object.itself = false;
            return object;
        }
    }
    const auto context = called ? RefContext::call : RefContext::read;
    // Rust's `db::load`: what stands before the name may be a module.
    const bool path = in.itself && there.self_.language == "rust";
    auto o = path ? there.rust_path(in.type, name, context, in.enclosing)
                  : there.member_of_type(in.type, name, context, in.enclosing);
    if (auto p = Provenance::resolved;
        !called && o.found() && there.type_named(in.type, in.enclosing, p)) {
        if (const auto read = getter_of(ws_, o.targets)) {
            o = Outcome::of({*read}, p);
        }
    }
    // Kotlin: its own, an extension of that name the value may take, or the
    // standard scope function: the arguments decide, unread.
    if (otherwise && called && rec(ws_.speaker).language == "kotlin" &&
        (o.found() || there.kotlin_extensions(in.type, in.enclosing, name, nullptr))) {
        return std::nullopt;
    }
    if (otherwise && !o.found()) {
        // `extend Factory` may give the class a `new` of its own: unknown.
        Provenance p = Provenance::resolved;
        const auto cls = in.itself && !otherwise->itself && rec(in.file).language == "ruby"
                             ? there.type_named(in.type, in.enclosing, p)
                             : std::nullopt;
        return cls && there.ruby().extended(*cls) ? std::nullopt : otherwise;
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
        in.itself ? !shared && marks_statics(rec(target.file).language) &&
                        extract::is_member(rec(target.file).surface(), target.def)
                  : shared && rec(in.file).language == "ruby") {
        return std::nullopt;
    }
    if (!taker.empty()) {
        return taken(target, parameter);
    }
    const auto kind = rec(target.file).surface().defs.kind[target.def];
    // `store.Repo()`, `Outer.Inner()`: a class called makes one, where no `new` is written.
    const auto& language = rec(ws_.speaker).language;
    const bool callable = (extract::callable(kind) && !getter_of(ws_, {&target, 1})) ||
                          (called && extract::names_type(kind) &&
                           (language == "python" || language == "kotlin" || language == "swift"));
    const auto& found = rec(target.file);
    const bool accessor = shares_packages(rec(ws_.speaker), found) &&
                          found.surface().str(found.surface().defs.name[target.def]) != name;
    if (callable != called && !accessor) {
        return std::nullopt; // a method's value, or a field called: not a type read here
    }
    if (const auto& facts = rec(target.file).surface();
        facts.str(facts.defs.type[target.def]) == extract::kSelfType) {
        auto same = in;
        same.itself = false;
        return same;
    }
    return type_of(target);
}

Outcome Lookup::typed(const TypeHint& hint, std::string_view name, RefContext context,
                      std::uint32_t enclosing) {
    // Kotlin: an extension the value may take (of `T?`, of a base) is meant as
    // much as the member: never certain then, both candidates.
    // `deps.load()`: where the type has no such method, the call goes through the field that
    // holds the function, and that field is what is proven to be used.
    const bool fields = self_.callable_fields && context == RefContext::call;
    const auto or_extensions = [&](Lookup& at, std::string_view type, std::uint32_t scope) {
        auto o = at.member_of_type(type, name, context, scope);
        if (fields && !o.found()) {
            o = at.member_of_type(type, name, RefContext::read, scope);
            std::erase_if(o.targets, [&](SymRef t) {
                return t.def == extract::kNone ||
                       !may_hold_function(rec(t.file).surface().defs.kind[t.def]);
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
        if (auto all = o.targets; o.certain() && self_.language == "kotlin" &&
                                  at.kotlin_extensions(type, scope, name, &all)) {
            if (auto both = Outcome::of(std::move(all), Provenance::heuristic); !both.certain()) {
                return both; // an extension is the member itself (`fun Json.str()`) otherwise
            }
        }
        return o;
    };
    const TypeIn here{.type = {}, .file = file_, .enclosing = enclosing, .at = at_};
    const auto on = [&](TypeIn at) {
        return Wrappers(*this).holder(at, name, context == RefContext::call);
    };
    if (hint.via == extract::TypeVia::type) {
        if (self_.language == "ruby") {
            ruby().ask_of(false);
        }
        const auto type = Wrappers::read(hint.text, here);
        const auto held = on(type);
        if (!held) {
            return {};
        }
        if (held->type.data() == type.type.data()) {
            return or_extensions(*this, type.type, enclosing);
        }
        Lookup there(ws_, held->file, rec(held->file).surface(), consulted_, stems_);
        there.at_ = held->at;
        there.rust_value_ = rust_value_;
        return or_extensions(there, held->type, held->enclosing);
    }
    const auto of = follow(hint.text, here, hint.via == extract::TypeVia::call_result);
    if (!of) {
        return {};
    }
    const auto at = on(*of);
    if (!at) { // `load().then()`: the library's own, whatever is called so here
        Lookup there(ws_, of->file, rec(of->file).surface(), consulted_, stems_);
        there.at_ = of->at;
        Outcome o;
        o.kind = there.external_type(of->type, of->enclosing) ? Outcome::Kind::external : o.kind;
        return o;
    }
    Lookup there(ws_, at->file, rec(at->file).surface(), consulted_, stems_);
    there.at_ = at->at;
    there.rust_value_ = rust_value_;
    if (there.self_.language == "ruby") {
        there.ruby().ask_of(at->itself);
    }
    return or_extensions(there, at->type, at->enclosing);
}

} // namespace ulsp::analysis::resolve
