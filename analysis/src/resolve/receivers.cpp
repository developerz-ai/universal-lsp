// Resolve members through proven types, lexical bindings, or qualified paths.
#include "closed_sets.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"
#include "package_paths.hpp"
#include "ruby_lookup.hpp"
#include "shared_packages.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool is_self(std::string_view r) {
    return r == "self" || r == "this" || r == "$this" || r == "@" || r == "Self" || r == "super";
}

// The entries of one file, when any are there: a qualified name is first
// looked for where its owner lives.
void prefer_file(std::vector<SymRef>& refs, FileId file) {
    if (std::ranges::any_of(refs, [file](SymRef r) { return r.file == file; })) {
        std::erase_if(refs, [file](SymRef r) { return r.file != file; });
    }
}

bool is_final(const FileRecord& in, std::uint32_t def) {
    return (in.surface().defs.modifiers[def] & extract::modifier::final_) != 0;
}

} // namespace

std::optional<SymRef> Lookup::owner_of(std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (extract::owns_members(defs.kind[p])) {
            return SymRef{file_, p};
        }
        if (self_.language == "cpp" && !facts_.receiver_of(p).empty()) {
            return cpp().fixture_class(p);
        }
        // A Swift extension's computed property, a Kotlin extension function, and all an
        // `impl` has in Rust: `const ALL: [Self; 1] = [Self::A];`.
        if (!is_member(facts_, p) && defs.kind[p] != DefKind::function &&
            self_.language != "rust") {
            continue;
        }
        // An explicit qualifier names the owner when the nesting does not:
        // its prefix differs from the parent's qualified name.
        const auto q = facts_.str(defs.qualified_name[p]);
        const auto cut = q.rfind(self_.sep);
        const auto parent = defs.parent[p];
        const auto parent_q =
            parent == extract::kNone ? std::string_view{} : facts_.str(defs.qualified_name[parent]);
        if (cut == std::string_view::npos || q.substr(0, cut) == parent_q) {
            continue;
        }
        if (self_.language == "kotlin" && (defs.modifiers[p] & extract::modifier::receiver) != 0) {
            return extension_receiver(p); // its receiver as an import or an alias names it
        }
        if (self_.language == "rust") {
            return rust_impl_type(p, q.substr(0, cut));
        }
        const bool cpp = self_.language == "cpp";
        if (cpp) { // also when nothing has the name yet: the class may still come
            consult(cpp_last(q.substr(0, cut)));
        }
        const auto qsid = ws_.strings.find(q.substr(0, cut));
        if (!qsid) {
            continue;
        }
        std::vector<SymRef> owners;
        // `class X;` of a header is not the owner.
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ws_.candidates_examined.step();
            if (e.family == self_.family && extract::owns_members(e.kind) &&
                (!cpp || cpp_has_body(rec(e.ref.file).surface(), e.ref.def))) {
                owners.push_back(e.ref);
            }
        }
        prefer_file(owners, file_);
        if (self_.language == "swift") {
            prefer_swift_module(owners);
        }
        if (owners.size() == 1) {
            return owners.front();
        }
    }
    return std::nullopt;
}

Outcome Lookup::qualified(std::string_view receiver, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    auto scope = enclosing;
    while (scope != extract::kNone && !extract::owns_members(defs.kind[scope])) {
        scope = defs.parent[scope];
    }
    // `joint`: between the receiver and the name.
    const auto in = [&](std::string_view joint) {
        std::string q;
        if (scope != extract::kNone) {
            q = facts_.str(defs.qualified_name[scope]);
            q += defs.kind[scope] == DefKind::module ? self_.module_sep : self_.sep;
        }
        if (!receiver.empty()) {
            q += receiver;
            q += joint;
        }
        q += name;
        std::vector<SymRef> found;
        if (const auto qsid = ws_.strings.find(q)) {
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && reachable(e) &&
                    accepts(context, e.kind) &&
                    !constructor_unmeant(rec(e.ref.file), e.ref.def, context)) {
                    found.push_back(e.ref);
                }
            }
            if (self_.language == "ruby") {
                ruby().keep_asked(found);
            }
            prefer_file(found, file_);
            if (self_.language == "ruby" && ruby_constant(name)) {
                ruby().prefer_home(q, found);
            }
        }
        const bool seen = self_.language != "swift" || prefer_swift_module(found);
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        if (!seen || (self_.language == "ruby" && scope == extract::kNone &&
                      ruby_constant(receiver) && ruby().in_library(enclosing))) {
            o.demote(); // of a module this file does not import; or a gem's may be nearer
        }
        return o;
    };
    for (;;) {
        // Ruby: the ancestors of the class around it, before the top level.
        if (scope == extract::kNone && self_.language == "ruby") {
            if (auto o = ruby().inherited_path(receiver, name, context, enclosing);
                o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        auto o = in(self_.sep);
        if (o.kind == Outcome::Kind::none && self_.module_sep != self_.sep) {
            o = in(self_.module_sep); // `Acme\area()`: the receiver is a namespace
        }
        // PHP reads a relative name in the current namespace and nowhere else.
        const bool last = scope == extract::kNone ||
                          (self_.language == "php" && defs.kind[scope] == DefKind::module);
        if (o.kind != Outcome::Kind::none || last) {
            return o;
        }
        do {
            scope = defs.parent[scope];
        } while (scope != extract::kNone && !extract::owns_members(defs.kind[scope]));
    }
}

Outcome Lookup::cpp_path(std::string_view receiver, std::string_view name, RefContext context,
                         std::uint32_t enclosing) {
    if (cpp_unheard(consult(name))) {
        return Outcome::park();
    }
    std::string space;
    const CppLookup::Site site{.offset = at_, .enclosing = enclosing};
    const bool hidden = cpp_hidden_head(cpp_join(receiver, name)) ||
                        cpp().macros(consult(name), context, site).expands;
    auto found = cpp().qualified(receiver, name, context, site, &space);
    if (!found.any() && context == RefContext::type) { // `Grid<a::kWidth>`, `using a::f;`
        found = cpp().qualified(receiver, name, RefContext::read, site);
    }
    if (found.any()) {
        found.uncertain = found.uncertain || hidden;
        return cpp().outcome(std::move(found), context);
    }
    // No include shows `name` there, or none shows the path. Spelled whole, a
    // qualified name still says which definition may be meant.
    auto o = space.empty() ? qualified(cpp_untemplated(receiver), name, context, enclosing)
                           : qualified(space, name, context, extract::kNone);
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked;
    }
    if (o.certain() &&
        (hidden || o.targets.front().file != file_ || cpp().excluded(o.targets.front(), at_))) {
        o.demote();
    }
    return o;
}

Outcome Lookup::members(Outcome o) const {
    if (!self_.members_only || !o.found()) {
        return o;
    }
    // C, C++: a value's member (`x.f`, `x.y.f`) is never a namespace's free
    // function, whatever the last name spells.
    std::erase_if(o.targets, [&](SymRef r) {
        const auto& f = rec(r.file).surface();
        return (f.defs.kind[r.def] == DefKind::function && !in_class(f, r.def)) ||
               namespace_function(r);
    });
    return Outcome::of(std::move(o.targets), o.provenance);
}

Outcome Lookup::global_past(SymRef owner, Sid name, RefContext context, std::uint32_t enclosing) {
    auto o = global(name, context, true, false, enclosing);
    if (o.found()) {
        std::erase_if(o.targets, [&](SymRef r) {
            return r.file == owner.file && rec(r.file).surface().defs.parent[r.def] == owner.def;
        });
        o = Outcome::of(std::move(o.targets), Provenance::heuristic);
        o.demote();
    }
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

Outcome Lookup::member(std::string_view receiver, bool path, std::string_view name,
                       RefContext context, std::uint32_t enclosing, const TypeHint& hint) {
    const auto name_sid = consult(name);
    if (self_.language == "elixir" && context != RefContext::call) {
        return elixir_field(hint.via == extract::TypeVia::none ? receiver : hint.text, name,
                            enclosing);
    }
    const bool rust = self_.language == "rust";
    rust_value_ = rust && !path;
    // `{ save }` may fill a method, which no write means.
    context = receiver == extract::kObjectOfKey ? RefContext::read : context;
    if (hint.text == extract::kUndecided) { // the type does not decide whose member it is
        auto o = member(receiver, path, name, context, enclosing, {});
        o.demote();
        return o;
    }
    if (hint.via != extract::TypeVia::none && self_.language == "cpp") {
        if (auto o = cpp_typed(hint.text, name, context, enclosing);
            o.kind != Outcome::Kind::none) {
            ws_.typed_receivers += o.certain() ? 1U : 0U;
            return o;
        }
    } else if (hint.via != extract::TypeVia::none) {
        // Tier 3 proved the receiver's type: it decides, even for an
        // expression receiver (`make().get()`).
        if (auto o = typed(hint, name, context, enclosing); o.certain()) {
            ++ws_.typed_receivers;
            return o;
        } else if (o.kind == Outcome::Kind::external ||
                   (o.found() &&
                    (o.closed || self_.language == "kotlin" || self_.language == "csharp"))) {
            return o; // one of the type's overloads, or an extension the value may take
        }
    }
    if (hint.via == extract::TypeVia::type && external_type(hint.text, enclosing)) {
        Outcome o; // `t.Run()` on a `testing.T`: that type's, whatever is called so here
        o.kind = Outcome::Kind::external;
        return o;
    }
    if (receiver == extract::kObjectOfKey) {
        return Outcome::park();
    }
    if (receiver == "?") {
        return global(name_sid, context, true, false, enclosing);
    }
    if (self_.language == "ruby" && receiver.starts_with("::")) {
        return ruby().rooted(receiver.substr(2), path, name, context);
    }
    if (receiver == extract::kOwnAttribute) {
        const auto owner = owner_of(enclosing);
        if (!owner) {
            return {};
        }
        auto o = Outcome::of(member_of(*owner, name, context, 0), Provenance::resolved);
        ClosedSets(*this).of_members(o, *owner);
        return o;
    }
    if (rust && path && receiver != "Self") {
        return rust_path(receiver, name, context, enclosing);
    }
    if (receiver == extract::kCaseLabel) {
        // Over a selector whose type is not told: a field, the constant in view, or any
        // enum's constant of the name (`enum Integer { RED }` may be what is switched over).
        auto o = global(name_sid, context, true, false, enclosing);
        const bool member = self_.language == "swift"; // `.red` is no constant in view
        if (!member) {
            const auto constant = by_name(name, context, enclosing);
            o.targets.insert(o.targets.end(), constant.targets.begin(), constant.targets.end());
        }
        const auto constants = ws_.names.global_constants(self_.family, name_sid);
        for (std::size_t i = 0; i < constants.size() && o.targets.size() <= kCandidateCap; ++i) {
            ++ws_.candidates_examined;
            const auto& there = rec(constants[i].file).surface().defs;
            if (std::ranges::find(o.targets, constants[i]) == o.targets.end() &&
                (!member || there.parent[constants[i].def] != extract::kNone)) {
                o.targets.push_back(constants[i]);
            }
        }
        o = Outcome::of(std::move(o.targets), Provenance::heuristic);
        o.demote();
        return o;
    }
    if (elixir_module_name(receiver)) {
        return elixir_named(elixir_module(receiver, enclosing) + "." + std::string(name), context);
    }
    const bool late = self_.language == "php" && receiver == "static";
    if (self_.language == "php") {
        // `static::make()` starts at the class called, which may be one below.
        receiver = receiver == "static" ? "self" : receiver == "parent" ? "super" : receiver;
        if (auto o = php_member(receiver, path, name, context, enclosing)) {
            return *std::move(o);
        }
    }
    auto with = [](std::vector<SymRef> targets, Provenance certain) {
        return Outcome::of(std::move(targets), certain);
    };
    if (is_self(receiver)) {
        if (const auto owner = owner_of(enclosing)) {
            std::vector<SymRef> found;
            if (receiver != "super") {
                found = member_of(*owner, name, context, 0);
            } else {
                const auto& o = rec(owner->file);
                Lookup there(ws_, owner->file, o.surface(), consulted_, stems_);
                const auto parents = o.bases.find(owner->def);
                for (const auto r : parents) {
                    const auto base = there.proven_base(r);
                    if (!base) {
                        break;
                    }
                    auto inherited = find_member(*base, name, context, 1);
                    if (!inherited) {
                        break;
                    }
                    if (!inherited->empty()) {
                        if (ordered_python_member(o.language, parents.size(), *base, *inherited)) {
                            found = std::move(*inherited);
                        }
                        break;
                    }
                }
            }
            if (!found.empty()) {
                auto o = with(std::move(found), Provenance::resolved);
                ClosedSets(*this).of_members(o, *owner);
                const bool is_enum =
                    rec(owner->file).surface().defs.kind[owner->def] == DefKind::enum_;
                if (late && !is_enum && !is_final(rec(owner->file), owner->def)) {
                    o.demote_if([&](SymRef t) { return !is_final(rec(t.file), t.def); });
                }
                return o;
            }
            if (receiver == "super") {
                return global_past(*owner, name_sid, context, enclosing);
            }
        }
        return global(name_sid, context, true, false, enclosing);
    }
    if (auto o = SharedPackages(*this).member(receiver, name, context, enclosing);
        o.kind != Outcome::Kind::none) {
        return o; // `UtilKt.run()`, `Store.INSTANCE.run()`
    }
    if (auto o = PackagePaths(*this).member(receiver, name, context, enclosing);
        o.kind != Outcome::Kind::none) {
        return o; // `p1.Base`, `p1.Base.make()`
    }
    if (const auto cut = receiver.find_last_of(".>"); !path && cut != std::string_view::npos) {
        // A chain of names (`other.repo.m`, `data.aws_ami.m`): not a local,
        // an import or self. Only its last name may still be a qualified
        // owner (`aws_ami.ubuntu`), looked up from the top level: the
        // enclosing scopes' `repo` is not the chain's.
        if (auto o = through_path(receiver, name, context, enclosing);
            o.kind != Outcome::Kind::none) {
            return o;
        }
        if (auto o = members(qualified(receiver.substr(cut + 1), name, context, extract::kNone));
            o.kind != Outcome::Kind::none) {
            // `p.repo.run()` of a parameter `p`: its member, whatever class is called `repo`.
            // In Java and Kotlin a class stands there behind its package alone (PackagePaths).
            if (o.certain() &&
                (self_.language == "java" || self_.language == "kotlin" ||
                 unimported(o.targets.front()) ||
                 held_in_function(receiver.substr(0, receiver.find_first_of(".-?!&")),
                                  enclosing))) {
                o.demote();
            }
            return o;
        }
        return global(name_sid, context, true, false, enclosing);
    }
    if (self_.language == "cpp" && path) {
        return cpp_path(receiver, name, context, enclosing);
    }
    const auto receiver_sid = consult(receiver);
    if (!path && variable_named(receiver, enclosing)) {
        return global(name_sid, context, true, false,
                      enclosing); // a member of the variable's type, not the class's
    }
    if (self_.language != "csharp" && !rust) { // a Rust value is no module of its name
        if (auto imported = imported_member(receiver_sid, name, context, enclosing);
            imported.kind != Outcome::Kind::none) {
            return imported;
        }
    }
    // A path (`plugin::Plugin`) names a scope, never a value: a variable of
    // the same name (`const plugin::Plugin* plugin`) is not its receiver.
    const auto receiver_binding =
        path ? extract::VisibleBinding{}
             : facts_.binding_at(bindings_around(receiver_sid, enclosing), enclosing, at_);
    if (const auto b = receiver_binding.row) {
        Provenance p = Provenance::resolved;
        auto type = facts_.str(facts_.bindings.type[*b]);
        if (self_.language == "kotlin" && type.find('.') != std::string_view::npos) {
            return kotlin_qualified_member(type, name, context, enclosing);
        }
        if (self_.language == "java" && type.find('.') != std::string_view::npos) {
            if (auto o = PackagePaths(*this).type(type, enclosing); o.kind != Outcome::Kind::none) {
                return o.certain() ? with(member_of(o.targets.front(), name, context, 0),
                                          Provenance::heuristic)
                                   : Outcome::park();
            }
            // `Lamp.State s`: the nested type of a class this file resolves. Else the
            // receiver heuristics use the simple class name.
            if (auto o = nested_type_member(type, name, context, enclosing);
                o.kind != Outcome::Kind::none) {
                return o;
            }
            type = type.substr(type.rfind('.') + 1);
        }
        const auto here = at_;
        at_ = facts_.bindings.at.empty() ? at_ : facts_.bindings.at[*b];
        const auto cls = type_named(type, enclosing, p);
        at_ = here;
        if (cls) {
            if (auto found = member_of(*cls, name, context, 0); !found.empty()) {
                // Kotlin: on a `C?` an extension of `C?` is meant, which the binding does not say.
                if (self_.language == "kotlin") {
                    kotlin_extensions(type, enclosing, name, &found);
                }
                // `using Base::f;` in the class names the member it means.
                const bool named = self_.language == "cpp" && cpp().member_using(*cls, name);
                auto o =
                    with(std::move(found), named ? Provenance::resolved : Provenance::heuristic);
                return self_.language == "csharp"
                           ? csharp_extensions(std::move(o), *cls, Provenance::heuristic, name,
                                               context, enclosing)
                           : o;
            }
            return self_.language == "csharp" ? csharp_extensions({}, *cls, Provenance::heuristic,
                                                                  name, context, enclosing)
                                              : global(name_sid, context, true, false, enclosing);
        }
        if (self_.language == "cpp" && cpp().hides(type, facts_.bindings.at[*b], enclosing)) {
            Outcome o; // a template parameter or an alias: whatever it stands for
            o.kind = Outcome::Kind::parked;
            return o;
        }
        if (self_.language == "csharp") {
            // A visible value shadows the alias even if its type is unresolved.
            return {};
        }
        const auto defined = ws_.names.by_name(consult(cpp_last(type)));
        const auto a_type = [&](const NameEntry& e) {
            return e.family == self_.family && reachable(e) && extract::owns_members(e.kind);
        };
        if (std::ranges::none_of(defined, a_type) &&
            qualified(type, name, context, enclosing).kind == Outcome::Kind::none) {
            // Bound to a type no file here defines as a type (a function
            // `Map` is not one), nor as the owner of a qualified `T.m` (a Lua
            // class table): `std::stop_token s`, `new Map()`. Its members are
            // that type's, never a same-named function or method elsewhere.
            Outcome o;
            o.kind = Outcome::Kind::parked;
            return o;
        }
    } else if (self_.language == "csharp") {
        if (receiver_binding.visible) {
            return global(name_sid, context, true, /*instance_only=*/true, enclosing);
        }
        if (auto alias = csharp_alias_member(receiver_sid, receiver, name, context, enclosing);
            alias.kind != Outcome::Kind::none) {
            return alias;
        }
    }
    if (!rust) {
        auto o = qualified(receiver, name, context, enclosing);
        o = path ? std::move(o) : members(std::move(o));
        ClosedSets(*this).of_path(o);
        if (self_.imports_by_name.find(receiver_sid).empty()) {
            o.demote_if([&](SymRef t) { return unimported(t); });
        }
        if (o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    // A receiver naming a type, or spelled as a path (`T::m`, `mod::f`), says
    // where `m` lives. Not found there — an external or unresolved T, or a T
    // without an m — is unknown: never a candidate on some other type.
    const auto types = types_named(receiver, enclosing);
    if (types.certain()) {
        if (auto found = member_of(types.targets.front(), name, context, 0); !found.empty()) {
            return with(std::move(found), types.provenance);
        }
    }
    // `Config { limit: 1 }` of a type that is not here: no field of another one. Of one
    // that may be meant, its field may be.
    const bool named =
        rust && (receiver.find("::") != std::string_view::npos || rust_type_name(receiver));
    if (named && types.kind == Outcome::Kind::candidates) {
        if (auto o = rust_members_of_any(types, name, context); o.found()) {
            return o;
        }
    }
    if (types.certain() || path || named) {
        return Outcome::park();
    }
    if (external_type(receiver, enclosing)) { // `JSON.parse()`
        Outcome o;
        o.kind = Outcome::Kind::external;
        return o;
    }
    return global(name_sid, context, true, false, enclosing);
}

} // namespace ulsp::analysis::resolve
