// Resolve members through proven types, lexical bindings, or qualified paths.
#include "analysis/extract/python_cls.hpp"
#include "closed_sets.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "global_types.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "lua_modules.hpp"
#include "overloads.hpp"
#include "package_paths.hpp"
#include "python_uses.hpp"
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

bool is_final(const FileRecord& in, std::uint32_t def) {
    return (in.surface().defs.modifiers[def] & extract::modifier::final_) != 0;
}

} // namespace

Outcome Lookup::members(Outcome o) const {
    if (!o.found()) {
        return o;
    }
    // `Door.open()` is of the class, or of one that it extends.
    const auto side = side_ == MemberSide::either ? MemberSide::statics : side_;
    if (std::erase_if(o.targets, [&](SymRef r) { return passed_over(ws_, r, side, r.file); }) !=
        0) {
        return Outcome::of(std::move(o.targets), o.alone);
    }
    if (!self_.members_only) {
        return o;
    }
    // C, C++: a value's member (`x.f`, `x.y.f`) is never a namespace's free
    // function, whatever the last name spells. Nor is a value the class it is called as: whose
    // `f` that is, `auto x = make();` does not say. A variable may have a struct of its own.
    std::erase_if(o.targets, [&](SymRef r) {
        const auto& f = rec(r.file).surface();
        return (f.defs.kind[r.def] == DefKind::function && !in_class(f, r.def)) ||
               namespace_function(r);
    });
    o = Outcome::of(std::move(o.targets), o.alone);
    o.demote_if([&](SymRef r) {
        const auto& defs = rec(r.file).surface().defs;
        const auto owner = defs.parent[r.def];
        return owner == extract::kNone || extract::names_type(defs.kind[owner]);
    });
    return o;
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
    context = receiver == extract::kObjectOfKey ? RefContext::read : context; // `{ save }`
    // `@shelf.mark` calls what it names; an annotation of Java is a type.
    if (context == RefContext::decorate && self_.language == "python") {
        context = RefContext::call;
    }
    if (hint.text == extract::kMade) {
        const OfSide of(side_, MemberSide::instances);
        return member(receiver, path, name, context, enclosing, {});
    }
    if (hint.text == extract::kUndecided) { // the type does not decide whose member it is
        auto o = member(receiver, path, name, context, enclosing, {});
        if (self_.language == "python") {
            return PythonUses(*this).or_assigned(std::move(o), receiver, name, context, enclosing);
        }
        o.demote();
        return o;
    }
    if (const auto object = extract::name_itself(hint.text);
        !object.empty() && self_.unseen_names == extract::UnseenNames::es_module) {
        if (GlobalTypes(*this).window(object, enclosing)) {
            if (auto o = typed(hint, name, context, enclosing); o.found()) {
                ws_.typed_receivers += o.certain() ? 1U : 0U;
                return o;
            }
        }
        // `const { load } = api` is what `api.load` is, and no guess where that is one.
        auto o = member(object, path, name, context, enclosing, {});
        return o.certain() || receiver != extract::kObjectOfKey ? o : Outcome::park();
    }
    const bool run = receiver.starts_with(extract::kRun);
    if (self_.language == "python" && hint.via != extract::TypeVia::none &&
        !PythonUses(*this).typed_here(receiver, context, enclosing)) {
        auto o = typed(hint, name, context, enclosing);
        return PythonUses::or_typed(std::move(o),
                                    member(receiver, path, name, context, enclosing, {}));
    }
    if (hint.via != extract::TypeVia::none && self_.language == "cpp") {
        if (auto o = cpp_typed(hint.text, name, context, enclosing);
            o.kind != Outcome::Kind::none) {
            ws_.typed_receivers += o.certain() ? 1U : 0U;
            return o;
        }
    } else if (hint.via != extract::TypeVia::none) {
        if (path) { // `Color.RED.paint()`: RED may have one in a body of its own
            auto own = qualified(receiver, name, context, enclosing);
            if (own.certain() && std::ranges::all_of(own.targets, [&](SymRef t) {
                    const auto& defs = rec(t.file).surface().defs;
                    const auto parent = defs.parent[t.def];
                    return parent != extract::kNone && !extract::names_type(defs.kind[parent]) &&
                           !unimported(t);
                })) {
                return own;
            }
        }
        // A proven receiver type decides even for expressions such as `make().get()`.
        if (auto o = typed(hint, name, context, enclosing); o.certain()) {
            ++ws_.typed_receivers;
            return o;
        } else if (o.kind == Outcome::Kind::external ||
                   (self_.language == "csharp" && o.kind == Outcome::Kind::parked) ||
                   (o.found() && (o.closed || self_.language == "kotlin" ||
                                  self_.language == "csharp" || run))) {
            return o; // one of the type's overloads, or an extension the value may take
        }
    }
    // `new Till().open()` is spelled as `Till.open()` is, and a type that is told is an instance's.
    const bool value = hint.via == extract::TypeVia::type || hint.text.ends_with("~.");
    const OfSide of_value(side_, value ? MemberSide::instances : side_);
    if (self_.language == "kotlin") {
        KotlinLookup kotlin(*this);
        const bool told = hint.via != extract::TypeVia::none;
        auto o =
            path || !told ? kotlin.on_companion(receiver, name, context, enclosing) : Outcome{};
        if (o.kind == Outcome::Kind::none && (!path || told)) {
            o = kotlin.on_value(hint, name, context, enclosing);
        }
        if (o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    if (hint.via == extract::TypeVia::type && external_type(hint.text, enclosing)) {
        Outcome o; // `t.Run()` on a `testing.T`: that type's, whatever is called so here
        o.kind = Outcome::Kind::external;
        return o;
    }
    if (receiver == extract::kObjectOfKey || (run && hint.via == extract::TypeVia::type)) {
        return Outcome::park(); // a class of ours, without that method
    }
    if (receiver == "?" || run) {
        return global(name_sid, context, true, false, enclosing);
    }
    if (self_.language == "c" && !path) {
        const CppLookup::Site site{.offset = at_, .enclosing = enclosing};
        if (auto o = cpp().c_member(receiver, name, context, site); o.certain()) {
            return o;
        }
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
    receiver = self_.language == "csharp" && receiver == "base" ? "super" : receiver;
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
    if (is_self(receiver) || (self_.language == "python" && receiver == extract::kCls &&
                              extract::class_of_cls(facts_, enclosing) != extract::kNone)) {
        if (const auto owner = owner_of(enclosing)) {
            auto o = of_this(*owner, receiver == "super", name, context, enclosing);
            if (self_.language == "csharp" && receiver == "this") {
                o = csharp_extensions(std::move(o), *owner, Provenance::resolved, name, context,
                                      enclosing);
            }
            if (o.found()) {
                ClosedSets(*this).of_members(o, *owner);
                const bool is_enum =
                    rec(owner->file).surface().defs.kind[owner->def] == DefKind::enum_;
                if (late && !is_enum && !is_final(rec(owner->file), owner->def)) {
                    o.demote_if([&](SymRef t) { return !is_final(rec(t.file), t.def); });
                }
                return o;
            }
            if (receiver == "super" || self_.language == "csharp") {
                return self_.language == "csharp"
                           ? Outcome::park()
                           : global_past(*owner, name_sid, context, enclosing);
            }
            if (self_.language == "cpp" && context == RefContext::write) {
                if (auto initialized = cpp_initialized(*owner, name)) {
                    return *std::move(initialized);
                }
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
        const auto outside = behind_import(receiver, enclosing);
        if (outside == Tri::yes) {
            Outcome o; // `shapely.geometry.Point.empty()`: the library's, whatever `Point` is here
            o.kind = Outcome::Kind::external;
            return o;
        }
        if (auto o = members(qualified(receiver.substr(cut + 1), name, context, extract::kNone));
            o.kind != Outcome::Kind::none) {
            // `p.repo.run()` of a parameter `p`: its member, whatever class is called `repo`.
            // In Java and Kotlin a class stands there behind its package alone (PackagePaths).
            if (o.certain() &&
                (outside == Tri::maybe || self_.members_only || self_.language == "java" ||
                 self_.language == "kotlin" || unimported(o.targets.front()) ||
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
    // `Till.make()` where a function or a callback has a `Till` of its own: not the imported one,
    // nor the one of the file or of another callback.
    const auto nearest = self_.unseen_names == extract::UnseenNames::es_module
                             ? local(receiver_sid, RefContext::type, enclosing)
                             : Outcome{};
    const bool imported_too = !self_.imports_by_name.find(receiver_sid).empty();
    const bool inner = std::ranges::any_of(nearest.targets, [&](SymRef t) {
        return extract::names_type(facts_.defs.kind[t.def]) && // a namespace has parts elsewhere
               (imported_too || facts_.defs.parent[t.def] != extract::kNone ||
                !facts_.block_of(t.def).empty());
    });
    // `interface Till {}`, `type Till = ..`: no value, and none is hidden by it.
    const bool no_value = inner && std::ranges::none_of(nearest.targets, [&](SymRef t) {
                              return extract::names_value(facts_.defs.kind[t.def]);
                          });
    const bool own = inner && !no_value;
    if (self_.language != "csharp" && !rust && !own) { // a Rust value is no module of its name
        auto imported = imported_member(receiver_sid, name, context, enclosing);
        if (self_.language == "python") {
            imported = PythonUses(*this).member(std::move(imported), receiver, name, context,
                                                enclosing, hint.text == extract::kOthersLack);
        }
        if (imported.kind != Outcome::Kind::none) {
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
            const OfSide of(side_, MemberSide::instances);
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
            return Outcome::park(); // a template parameter or an alias: whatever it stands for
        }
        if (self_.language == "csharp") {
            // A visible value shadows the alias even if its type is unresolved.
            const bool dynamic = type == "dynamic" || type == "dynamic`0";
            if (!type.empty() && !dynamic) {
                return Outcome::park();
            }
            auto guess = global(name_sid, context, true, !dynamic, enclosing);
            if (dynamic) {
                guess.demote();
            }
            return guess;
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
            return Outcome::park();
        }
    } else if (self_.language == "csharp" && receiver_binding.visible) {
        return global(name_sid, context, true, /*instance_only=*/true, enclosing);
    }
    const auto of_type = [&](const Outcome& type) {
        return type.certain()
                   ? with(called_on(type.targets.front(), name, context), type.provenance)
                   : Outcome{};
    };
    auto types = own ? types_named(receiver, enclosing) : Outcome{};
    if (auto o = of_type(types); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (own && types.certain()) {
        return Outcome::park(); // no other class of the name has it for this one
    }
    // Kotlin's `import shop.Till as Desk`: a `Desk` that shop has too is not what is meant.
    const bool renamed =
        self_.unseen_names == extract::UnseenNames::package &&
        std::ranges::any_of(self_.imports_by_name.find(receiver_sid), [&](std::uint32_t row) {
            const auto& imp = self_.imports[row];
            return imp.declaring_only && imp.original != receiver;
        });
    if (!rust && !renamed) {
        auto o = qualified(receiver, name, context, no_value ? extract::kNone : enclosing);
        if (!path) {
            o = members(std::move(o));
        }
        // `import a.Shape;`: no other package's `Shape` is meant, whatever the one of `a` lacks.
        if (imported_too && self_.unseen_names == extract::UnseenNames::package &&
            std::erase_if(o.targets, [&](SymRef member) {
                return of_another_package(ws_, file_, member, receiver_sid);
            }) != 0) {
            o = o.targets.empty() ? Outcome{}
                                  : Outcome::of(std::move(o.targets), Provenance::resolved);
        }
        ClosedSets(*this).of_path(o);
        if (self_.language == "python") { // which knows what a star brings, too
            o = PythonUses(*this).held(std::move(o), receiver, context, enclosing, true);
        } else if (imported_too && speaks_lua(self_.language)) {
            o.demote_if(
                [&](SymRef t) { return !LuaModules(*this).added(t, receiver_sid, enclosing); });
        } else if (own || !imported_too || self_.unseen_names == extract::UnseenNames::module) {
            o.demote_if([&](SymRef t) { return unimported(t); });
        }
        if (o.kind != Outcome::Kind::none && !Overloads(*this).refuses(o)) {
            return o; // else what the type of the name inherits
        }
    }
    // A receiver naming a type, or spelled as a path (`T::m`, `mod::f`), says
    // where `m` lives. Not found there — an external or unresolved T, or a T
    // without an m — is unknown: never a candidate on some other type.
    if (!own && !no_value && self_.language != "csharp") {
        types = self_.language == "scala" ? by_name(receiver, RefContext::read, enclosing)
                                          : types_named(receiver, enclosing);
        const auto module = [&](SymRef t) {
            return rec(t.file).surface().defs.kind[t.def] == DefKind::module;
        };
        if (rust && !path && std::ranges::any_of(types.targets, module)) {
            types = {}; // `mod route;` beside a variable `route`: `route.call()` is a value's
        }
        if (auto o = of_type(types); o.kind != Outcome::Kind::none) {
            o.demote_if([&](SymRef) { return self_.members_only && !path; });
            return o;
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
