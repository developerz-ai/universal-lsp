// Resolve members through proven types, lexical bindings, or qualified paths.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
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

} // namespace

std::optional<SymRef> Lookup::owner_of(std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (class_like(defs.kind[p])) {
            return SymRef{file_, p};
        }
        // A Swift extension's computed property, a Kotlin extension function.
        if (!member_kind(defs.kind[p]) && defs.kind[p] != DefKind::function) {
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
        const auto qsid = ws_.strings.find(q.substr(0, cut));
        if (!qsid) {
            continue;
        }
        std::vector<SymRef> owners;
        // `class X;` of a header is not the owner.
        const bool cpp = self_.language == "cpp";
        if (cpp) {
            consult(cpp_last(q.substr(0, cut)));
        }
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            if (e.family == self_.family && class_like(e.kind) &&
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

std::optional<SymRef> Lookup::type_named(std::string_view name, std::uint32_t enclosing,
                                         Provenance& provenance) {
    if (self_.language != "cpp" && name.starts_with("::")) { // from the root, whatever is nearer
        const auto path = name.substr(2);
        consult(cpp_last(path));
        const auto o =
            qualified(cpp_parent(path), cpp_last(path), RefContext::type, extract::kNone);
        if (!o.certain()) {
            return std::nullopt;
        }
        provenance = o.provenance;
        return o.targets.front();
    }
    // `A::B`, as C++, Ruby and Rust spell it; C++'s `::B` is in the global namespace.
    const bool global = self_.language == "cpp" && name.starts_with("::") && name.rfind("::") == 0;
    const auto parent = global ? name.substr(0, 2) : cpp_parent(name);
    auto o = [&] {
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
    if (!o.certain()) {
        return std::nullopt;
    }
    provenance = o.provenance;
    return o.targets.front();
}

Outcome Lookup::qualified(std::string_view receiver, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    auto scope = enclosing;
    while (scope != extract::kNone && !class_like(defs.kind[scope])) {
        scope = defs.parent[scope];
    }
    // What the enclosing scope, the receiver and the name are joined by:
    // `Acme::Shape::area`, and in PHP a namespace in a namespace.
    const auto in = [&](std::string_view joint) {
        std::string q(scope == extract::kNone ? std::string_view{}
                                              : facts_.str(defs.qualified_name[scope]));
        if (!q.empty()) {
            q += joint;
        }
        if (!receiver.empty()) {
            q += receiver;
            q += self_.sep;
        }
        q += name;
        std::vector<SymRef> found;
        if (const auto qsid = ws_.strings.find(q)) {
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && reachable(e) &&
                    accepts(context, e.kind)) {
                    found.push_back(e.ref);
                }
            }
            prefer_file(found, file_);
        }
        const bool seen = self_.language != "swift" || prefer_swift_module(found);
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        if (!seen) {
            o.demote(); // of a module this file does not import
        }
        return o;
    };
    for (;;) {
        auto o = in(self_.sep);
        if (o.kind == Outcome::Kind::none && self_.language == "php" && scope != extract::kNone) {
            o = in("\\");
        }
        // PHP reads a relative name in the current namespace and nowhere else.
        const bool last = scope == extract::kNone ||
                          (self_.language == "php" && defs.kind[scope] == DefKind::module);
        if (o.kind != Outcome::Kind::none || last) {
            return o;
        }
        do {
            scope = defs.parent[scope];
        } while (scope != extract::kNone && !class_like(defs.kind[scope]));
    }
}

Outcome Lookup::kotlin_qualified_member(std::string_view type, std::string_view member,
                                        RefContext context, std::uint32_t enclosing) {
    const auto first_dot = type.find('.');
    const auto first = type.substr(0, first_dot);
    const auto lexical = by_name(first, RefContext::type, enclosing);
    if (lexical.certain() && lexical.provenance == Provenance::resolved) {
        auto owner = lexical.targets.front();
        for (auto rest = type.substr(first_dot + 1); !rest.empty();) {
            const auto dot = rest.find('.');
            const auto nested = member_of(owner, rest.substr(0, dot), RefContext::type, 0);
            if (nested.size() != 1) {
                Outcome parked;
                parked.kind = Outcome::Kind::parked;
                return parked;
            }
            owner = nested.front();
            if (dot == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(dot + 1);
        }
        auto result = Outcome::of(member_of(owner, member, context, 0), Provenance::heuristic);
        if (result.kind == Outcome::Kind::none) {
            result.kind = Outcome::Kind::parked;
        }
        return result;
    }
    // Use the same source-root search and declaration check as Kotlin imports.
    // A qualified annotation cannot be satisfied by the bound short name.
    const auto resolution = resolve_import(
        {.language = self_.language, .importer = ws_.files.path(file_), .spec = type, .bound = {}},
        ws_);
    for (auto& stem : import_stems(type)) {
        stems_.push_back(std::move(stem));
    }
    const auto leaf = consult(type.substr(type.rfind('.') + 1));
    std::vector<SymRef> owners;
    for (const auto file : resolution.targets) {
        const auto& target = rec(file);
        for (const auto row : target.by_name.find(leaf)) {
            ++ws_.candidates_examined;
            if (class_like(target.surface().defs.kind[row]) && target.declares_import(type, row)) {
                owners.push_back({file, row});
            }
        }
    }
    std::vector<SymRef> members;
    if (owners.size() == 1) {
        members = member_of(owners.front(), member, context, 0);
    }
    auto result = Outcome::of(std::move(members), Provenance::heuristic);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    }
    return result;
}

bool Lookup::unimported(const Outcome& o) const {
    return (self_.unseen_names == extract::UnseenNames::module ||
            self_.unseen_names == extract::UnseenNames::es_module) &&
           o.targets.front().file != file_;
}

Outcome Lookup::member_of_type(std::string_view type, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    Provenance p = Provenance::resolved;
    if (const auto cls = type_named(type, enclosing, p)) {
        return Outcome::of(member_of(*cls, name, context, 0), p);
    }
    // Rust shows a type a file can spell: one not found comes from a crate.
    if (self_.language == "rust") {
        return {};
    }
    // A Lua class table or a namespace: `Account.deposit` by qualified name.
    if (auto o = qualified(type, name, context, enclosing); o.certain() && !unimported(o)) {
        return o;
    }
    return {};
}

Outcome Lookup::cpp_path(std::string_view receiver, std::string_view name, RefContext context,
                         std::uint32_t enclosing) {
    if (cpp_unheard(consult(name))) {
        Outcome o;
        o.kind = Outcome::Kind::parked;
        return o;
    }
    std::string space;
    const CppLookup::Site site{.offset = at_, .enclosing = enclosing};
    const bool hidden = cpp_hidden_head(cpp_join(receiver, name));
    if (auto found = cpp().qualified(receiver, name, context, site, &space); found.any()) {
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

Outcome Lookup::member(std::string_view receiver, bool path, std::string_view name,
                       RefContext context, std::uint32_t enclosing, const TypeHint& hint) {
    const auto name_sid = consult(name);
    if (self_.language == "cpp" && hint.text == "?") { // an `#if` decides whose member it is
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
        }
    }
    if (receiver == "?") {
        return global(name_sid, context, true);
    }
    const bool rust = self_.language == "rust";
    if (rust && path && receiver != "Self") {
        return rust_path(receiver, name, context, enclosing);
    }
    if (receiver == extract::kCaseLabel) {
        auto o = global(name_sid, context, true);
        auto constant = by_name(name, context, enclosing);
        o.targets.insert(o.targets.end(), constant.targets.begin(), constant.targets.end());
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
        if (receiver.starts_with('\\')) { // `\Acme\area()`: from the global namespace, whole
            auto o = qualified(receiver.substr(1), name, context, extract::kNone);
            if (o.kind == Outcome::Kind::none) {
                o.kind = Outcome::Kind::parked;
            }
            return o;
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
                const bool is_enum =
                    rec(owner->file).surface().defs.kind[owner->def] == DefKind::type;
                if (late && o.certain() && !is_enum && !is_final(*owner) &&
                    !is_final(o.targets.front())) {
                    o.demote();
                }
                return o;
            }
        }
        return global(name_sid, context, true);
    }
    if (const auto cut = receiver.find_last_of(".>"); !path && cut != std::string_view::npos) {
        // A chain of names (`other.repo.m`, `data.aws_ami.m`): not a local,
        // an import or self. Only its last name may still be a qualified
        // owner (`aws_ami.ubuntu`), looked up from the top level: the
        // enclosing scopes' `repo` is not the chain's.
        if (auto o = members(qualified(receiver.substr(cut + 1), name, context, extract::kNone));
            o.kind != Outcome::Kind::none) {
            return o;
        }
        return global(name_sid, context, true);
    }
    if (self_.language == "cpp" && path) {
        return cpp_path(receiver, name, context, enclosing);
    }
    const auto receiver_sid = consult(receiver);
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
        if (self_.language == "java") {
            // Java's receiver heuristics still use the simple class name.
            type = type.substr(type.rfind('.') + 1);
        }
        const auto here = at_;
        at_ = facts_.bindings.at.empty() ? at_ : facts_.bindings.at[*b];
        const auto cls = type_named(type, enclosing, p);
        at_ = here;
        if (cls) {
            if (auto found = member_of(*cls, name, context, 0); !found.empty()) {
                // `using Base::f;` in the class names the member it means.
                const bool named = self_.language == "cpp" && cpp().member_using(*cls, name);
                return with(std::move(found), named ? Provenance::resolved : Provenance::heuristic);
            }
            return self_.language == "csharp" ? Outcome{} : global(name_sid, context, true);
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
            return e.family == self_.family && reachable(e) && class_like(e.kind);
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
            return global(name_sid, context, true, /*instance_only=*/true);
        }
        if (auto alias = csharp_alias_member(receiver_sid, receiver, name, context, enclosing);
            alias.kind != Outcome::Kind::none) {
            return alias;
        }
    }
    if (!rust) {
        auto o = qualified(receiver, name, context, enclosing);
        o = path ? std::move(o) : members(std::move(o));
        if (o.certain() && unimported(o) && self_.imports_by_name.find(receiver_sid).empty()) {
            o.demote();
        }
        if (o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    // A receiver naming a type, or spelled as a path (`T::m`, `mod::f`), says
    // where `m` lives. Not found there — an external or unresolved T, or a T
    // without an m — is unknown: never a candidate on some other type.
    Provenance p = Provenance::resolved;
    const auto cls = type_named(receiver, enclosing, p);
    if (cls) {
        if (auto found = member_of(*cls, name, context, 0); !found.empty()) {
            return with(std::move(found), p);
        }
    }
    if (cls || path) {
        Outcome o;
        o.kind = Outcome::Kind::parked;
        return o;
    }
    return global(name_sid, context, true);
}

} // namespace ulsp::analysis::resolve
