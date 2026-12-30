// Tier 3 receivers: members reached through a type, named or proven by the type engine.
#include "closed_sets.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "function_types.hpp"
#include "global_types.hpp"
#include "imported_values.hpp"
#include "in_place.hpp"
#include "inherited_types.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "python_uses.hpp"
#include "ruby_lookup.hpp"
#include "shared_packages.hpp"
#include "signatures.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

/// `find` of `const api = { find() {} }`: the one object's own, and of no class.
static bool of_object(const FileRecord& r, std::uint32_t def) {
    const auto& defs = r.surface().defs;
    const auto parent = defs.parent[def];
    return r.unseen_names == extract::UnseenNames::es_module && parent != extract::kNone &&
           may_hold_function(defs.kind[parent]);
}

/// Kotlin calls nothing but a companion's or an object's member there; in Rust, Python and
/// Go any function of the type may be, and gives the same either way.
bool marks_statics(std::string_view language) noexcept {
    return language != "kotlin" && language != "rust" && language != "python" && language != "go";
}

Outcome Lookup::member_of_type(const TypeIn& in, std::string_view name, RefContext context,
                               bool or_module) {
    const auto type = in.type;
    const auto enclosing = in.enclosing;
    if (type.starts_with(extract::kInPlace)) {
        if (const auto holder = holder_in_place(self_, in);
            holder != extract::kNone && file_ != ws_.asking) {
            consult(facts_.str(facts_.defs.name[holder]));
        }
        return member_in_place(self_, in, consult(name), context);
    }
    if (type == GlobalTypes::kOfWindow) {
        return GlobalTypes(*this).member(in, name, context);
    }
    if (const auto row = loads(facts_, type)) { // `(await import("./cmd")).run()`
        const auto& from = self_.imports[*row];
        auto o = in_exports(from.targets, name, context);
        if (o.kind == Outcome::Kind::none && context == RefContext::call) {
            o = in_exports(from.targets, name, RefContext::read); // `run = wrap(...)`
        }
        return o;
    }
    if (self_.language == "python") {
        if (auto o = PythonUses(*this).of_either_type(in, name, context)) {
            return *std::move(o);
        }
    }
    Provenance p = Provenance::resolved;
    if (auto cls = type_in(in, p)) {
        if (self_.language == "c") {
            cls = c_typedef_target(*cls, p);
        } else if (self_.language == "rust") {
            cls = rust_unaliased(*cls);
        }
        if (!cls) {
            return {};
        }
        const OfSide of(side_, in.itself ? MemberSide::statics : MemberSide::instances);
        // `Kit . find()` of an `interface Kit` beside `const Kit`: the constant's.
        const bool named = in.itself && self_.unseen_names == extract::UnseenNames::es_module;
        auto o = Outcome::of(
            named ? called_on(*cls, name, context) : member_of(*cls, name, context, 0), p);
        if (p == Provenance::resolved) {
            ClosedSets(*this).of_members(o, *cls);
        }
        if (p == Provenance::resolved && o.found()) {
            return o;
        }
        auto of_all = GlobalTypes(*this).member(in, name, context);
        return of_all.found() ? of_all : o;
    }
    if (auto o = GlobalTypes(*this).member(in, name, context); o.found()) {
        return o;
    }
    // Rust shows a type a file can spell: one not found comes from a crate. So does the first name
    // of a path: `Map.Entry` is none that another package has.
    if (self_.language == "rust" || is_type_path(self_.language, type)) {
        return {};
    }
    // `import java.lang.Integer;` binds the name to a class outside the index: no
    // `Integer` of this package is meant, whatever its qualified name.
    if ((self_.language == "java" || self_.language == "kotlin") &&
        imported(consult(type), type, RefContext::type, enclosing).kind ==
            Outcome::Kind::external) {
        return {};
    }
    // `store.New()`, `conf.LIMIT`: no type, a module this file imports. `x: store` is no program,
    // and says of `x` nothing for certain.
    if (sees_by_import()) {
        // Of a function with several signatures each is meant by some call (Signatures).
        const bool script = self_.unseen_names == extract::UnseenNames::es_module;
        if (auto o = module_member(type, name, context, enclosing);
            o.certain() || (script && o.closed)) {
            return or_module ? o : Outcome{};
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
    auto o = qualified(type, name, context, enclosing);
    if (self_.language == "python") {
        o = PythonUses(*this).held(std::move(o), type, context, enclosing, true);
    }
    if (o.certain() && !unimported(o.targets.front())) {
        const auto to = o.targets.front();
        const bool extension =
            self_.language == "kotlin" && to.def != extract::kNone &&
            (rec(to.file).surface().defs.modifiers[to.def] & extract::modifier::receiver) != 0;
        return extension ? Outcome{} : o; // KotlinLookup::on_value asks more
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

std::optional<TypeIn> Lookup::type_of(SymRef target, const TypeIn* object) {
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    const auto& called = rec(target.file);
    if (called.language == "python" &&
        extract::names_type(called.surface().defs.kind[target.def])) {
        consult("__new__");
        // One of a base that is not here (`class Out(lib.Writer)`) makes an instance as well.
        const auto constructors = find_member(target, "__new__", RefContext::call, 0);
        if (constructors && constructors->size() > 1) {
            return std::nullopt;
        }
        if (constructors && !constructors->empty()) {
            target = constructors->front();
            if (rec(target.file).surface().defs.kind[target.def] != DefKind::method) {
                return std::nullopt;
            }
        }
    }
    const auto& facts = rec(target.file).surface();
    if (facts.defs.kind[target.def] == DefKind::enum_member &&
        (called.language == "java" || called.language == "kotlin")) { // `Color.RED` is a Color
        const auto of = facts.defs.parent[target.def];
        return TypeIn{
            .type = facts.str(facts.defs.name[of]), .file = target.file, .enclosing = target.def};
    }
    // A class called (`Store()`, Python) makes an instance of itself.
    const auto [members, type] = extract::held(extract::owns_members(facts.defs.kind[target.def])
                                                   ? facts.str(facts.defs.name[target.def])
                                                   : facts.str(facts.defs.type[target.def]));
    const auto of = members.empty() || object == nullptr || called.language != "python"
                        ? std::nullopt
                        : PythonUses(*this).read_of(target, *object);
    if (type.empty() || type.starts_with(extract::kTellsType) ||
        written_elsewhere(ws_, target.file, members, consulted_, of)) {
        return std::nullopt;
    }
    // A C unit is one file scope: what a header calls `struct S` is what this file does.
    auto in = Wrappers::read(
        type, self_.language == "c"
                  ? TypeIn{.type = {}, .file = file_, .at = c_place(target)}
                  : TypeIn{.type = {}, .file = target.file, .enclosing = target.def});
    if (object != nullptr && in.type == extract::kSelfType) {
        in = *object;
        in.itself = false;
    } else if (object != nullptr && in.argument == extract::kSelfType) { // `Promise<this>`
        in.argument = object->type;
        in.argument_in =
            TypeIn::Place{.file = object->file, .enclosing = object->enclosing, .at = object->at};
    }
    const auto first = extract::first_step(type);
    if (first == type.size()) {
        if (!type.ends_with("()")) {
            return in;
        }
        // What a provider gives is what it called: `return Store()`.
        const bool script = ws_.languages.family(called.language) == "javascript";
        Lookup there(ws_, target.file, facts, consulted_, stems_);
        there.walks_ = walks_ + 1;
        const auto callee = there.callee_of(extract::called(type).name, target.def);
        const bool told = script || (callee.certain() && callee.provenance == Provenance::resolved);
        return !told || walks_ >= kMaxWalks ? std::nullopt
               : script                     ? Signatures(there).given_bare(callee, type, target.def)
                                            : PythonUses(there).given_by(callee.targets.front());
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
        if (auto value = ImportedValues(*this).named(in)) { // `repo . find()`, an object
            return value;
        }
        auto itself = in;
        itself.itself = true;
        return itself;
    }
    if (extract::calls_with(member)) {
        return FunctionTypes(*this).called_with(in, extract::taken(member).parameter);
    }
    if (in.type == extract::kFunctionType || in.type == extract::kOneOf) {
        return std::nullopt; // no class says what those have
    }
    if (auto given = Wrappers(*this).step(in, member)) {
        return *given;
    }
    if (member.starts_with(extract::kSyntaxStep)) {
        if (ws_.languages.family(rec(in.file).language) != "javascript") {
            return std::nullopt;
        }
        const auto syntax = member.substr(1);
        if (syntax.starts_with(extract::kPassedTo)) { // `shelf.map((row) => ..)`: a `map` of ours
            const auto [method, place] = extract::passed_to(syntax.substr(1));
            const auto function =
                step(in, std::string(method) + "(" + std::to_string(place - 1) + ")");
            return function ? FunctionTypes(*this).called_with(*function, 0) : std::nullopt;
        }
        // Of a type of the workspace what it does by it is not read, but that JavaScript's
        // `await` of what has no `then`, in any base of it, gives the very thing.
        if (member != extract::kAwaitStep) {
            return std::nullopt;
        }
        Lookup there(ws_, in.file, rec(in.file).surface(), consulted_, stems_);
        there.at_ = in.at;
        auto proven = Provenance::resolved;
        const auto type = there.type_in(in, proven);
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
    const auto [taker, parameter, given] = extract::taken(member);
    const auto [plain, passed] = extract::called(member);
    const auto name = taker.empty() ? plain : taker;
    Lookup there(ws_, in.file, rec(in.file).surface(), consulted_, stems_);
    there.at_ = in.at;
    there.walks_ = walks_;
    there.rust_value_ = !in.itself && there.self_.language == "rust";
    if (there.self_.language == "ruby") {
        there.ruby().ask_of(in.itself);
    }
    if (in.itself && !called && ws_.names.mixed(there.self_.family)) { // `Store.INSTANCE`
        Provenance p = Provenance::resolved;
        const auto cls = there.type_in(in, p);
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
                  : there.member_of_type(in, name, context, true);
    if (auto p = Provenance::resolved; !called && o.found() && there.type_in(in, p)) {
        if (const auto read = getter_of(ws_, o.targets, in.itself)) {
            o = Outcome::of({*read}, p);
        }
    }
    if (o.kind == Outcome::Kind::none && in.itself && !called && taker.empty()) {
        // `z . iso day()`: the module that z's hands on as `iso`.
        const auto whole = std::string(in.type) + "." + std::string(name);
        if (!there.modules_at(whole, in.enclosing).empty()) {
            auto module = in;
            module.type = ws_.strings.str(ws_.strings.intern(whole));
            return module;
        }
    }
    if (!o.found() && called && !in.itself && self_.language == "ruby" && in.file == file_) {
        if (auto held = ruby().associated_type(in, name)) {
            return held; // `belongs_to :cart` makes the method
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
                             ? there.type_in(in, p)
                             : std::nullopt;
        return cls && there.ruby().extended(*cls) ? std::nullopt : otherwise;
    }
    const bool methods = o.found();
    if (called && !methods && there.self_.language == "python") { // `self.kind()`
        o = there.member_of_type(in, name, RefContext::read);
    }
    if (!taker.empty() && o.closed) { // each overload has a say
        const bool meant = std::ranges::all_of(o.targets, [&](SymRef t) {
            return rec(t.file).is_static(t.def) == in.itself ||
                   !extract::is_member(rec(t.file).surface(), t.def);
        });
        const auto targets = Signatures(there).meant(o.targets, given);
        return meant ? FunctionTypes(there).taken(targets, parameter, &in) : std::nullopt;
    }
    Signatures signatures(*this);
    if (called && methods && signatures.several(o)) { // two values of it are none
        return signatures.given(o.targets, passed, &in);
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
                        extract::is_member(rec(target.file).surface(), target.def) &&
                        !of_object(rec(target.file), target.def)
                  : shared && rec(in.file).language == "ruby") {
        return std::nullopt;
    }
    if (in.itself && PythonUses(there).of_instances(target)) {
        return std::nullopt; // what `self.api = Api()` gives; the class may have its base's
    }
    if (!taker.empty()) {
        return FunctionTypes(there).taken({&target, 1}, parameter, &in);
    }
    const auto kind = rec(target.file).surface().defs.kind[target.def];
    // `store.Repo()`, `Outer.Inner()`: a class called makes one, where no `new` is written.
    const auto& language = rec(ws_.speaker).language;
    if (called && rec(target.file).language == "python" && extract::holds_value(kind)) {
        return PythonUses(there).given_by(target, &in);
    }
    const bool callable = (extract::callable(kind) &&
                           !getter_of(ws_, {&target, 1}, rec(target.file).is_static(target.def))) ||
                          (called && extract::names_type(kind) &&
                           (language == "python" || language == "kotlin" || language == "swift")) ||
                          (called && makes_accessor(rec(target.file), target.def));
    const auto& found = rec(target.file);
    const bool accessor = shares_packages(rec(ws_.speaker), found) &&
                          found.surface().str(found.surface().defs.name[target.def]) != name;
    if (callable != called && !accessor) {
        return std::nullopt; // a method's value, or a field called: not a type read here
    }
    auto of = called ? signatures.given({&target, 1}, passed, &in) : type_of(target, &in);
    if (of && !called && kind == DefKind::class_ &&
        (found.unseen_names == extract::UnseenNames::es_module || found.language == "python")) {
        of->itself = true; // `shop.Api`, of which nothing makes one here
    }
    return of;
}

Outcome Lookup::typed(const TypeHint& hint, std::string_view name, RefContext context,
                      std::uint32_t enclosing) {
    // Kotlin: an extension the value may take (of `T?`, of a base) is meant as
    // much as the member: never certain then, both candidates.
    // `deps.load()`: where the type has no such method, the call goes through the field that
    // holds the function, and that field is what is proven to be used.
    const bool fields = self_.callable_fields && context == RefContext::call;
    const auto or_extensions = [&](Lookup& at, const TypeIn& type) {
        auto o = at.member_of_type(type, name, context);
        if (fields && !o.found()) {
            o = at.member_of_type(type, name, RefContext::read);
            std::erase_if(o.targets, [&](SymRef t) {
                return t.def == extract::kNone ||
                       !may_hold_function(rec(t.file).surface().defs.kind[t.def]);
            });
            o = Outcome::of(std::move(o.targets), o.provenance);
        }
        // C#: an extension method in scope here, where the type has none or beside one.
        auto p = Provenance::resolved;
        if (const auto cls =
                self_.language == "csharp" &&
                        ws_.names.extensions(self_.family, consult(name), ws_.records) != nullptr
                    ? at.type_in(type, p)
                    : std::nullopt) {
            return csharp_extensions(std::move(o), *cls, p, name, context, enclosing);
        }
        if (auto all = o.targets; o.certain() && self_.language == "kotlin" &&
                                  at.kotlin_extensions(type.type, type.enclosing, name, &all)) {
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
            return or_extensions(*this, *held);
        }
        Lookup there(ws_, held->file, rec(held->file).surface(), consulted_, stems_);
        there.at_ = held->at;
        there.rust_value_ = rust_value_;
        there.reading_ = reading_;
        there.call_ = call_;
        return or_extensions(there, *held);
    }
    auto* const call = std::exchange(call_, nullptr); // `a.f(1).f(1, 2)`: of the last alone
    const auto of = follow(hint.text, here, hint.via == extract::TypeVia::call_result);
    call_ = call;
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
    there.reading_ = reading_;
    there.call_ = call_;
    if (there.self_.language == "ruby") {
        there.ruby().ask_of(at->itself);
    }
    return or_extensions(there, *at);
}

} // namespace ulsp::analysis::resolve
