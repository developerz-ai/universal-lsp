// Resolve members through proven types, lexical bindings, or qualified paths.
#include "cpp_namespace_lookup.hpp"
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

Lookup::ValueBinding Lookup::binding(Sid name, std::uint32_t enclosing) const {
    const auto rows = self_.bindings.find(name);
    if (rows.empty()) {
        return {};
    }
    const auto& b = facts_.bindings;
    std::optional<std::uint32_t> best;
    int best_depth = -1;
    bool ambiguous = false;
    for (const auto row : rows) {
        const auto scope = b.scope[row];
        if (!visible_from(scope, enclosing)) {
            continue;
        }
        int depth = 0;
        for (auto p = scope; p != extract::kNone; p = facts_.defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth) {
            best = row;
            best_depth = depth;
            ambiguous = false;
        } else if (best && depth == best_depth &&
                   self_.surface().str(b.type[row]) != self_.surface().str(b.type[*best])) {
            // Two blocks or lambdas of one function bind the name to different
            // types: which one the reference sees is not known here.
            ambiguous = true;
        }
    }
    return {.type_row = ambiguous ? std::nullopt : best, .visible = best.has_value()};
}

std::optional<SymRef> Lookup::owner_of(std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (class_like(defs.kind[p])) {
            return SymRef{file_, p};
        }
        if (defs.kind[p] != DefKind::method) {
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
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            if (e.family == self_.family && class_like(e.kind)) {
                owners.push_back(e.ref);
            }
        }
        prefer_file(owners, file_);
        if (owners.size() == 1) {
            return owners.front();
        }
    }
    return std::nullopt;
}

std::optional<SymRef> Lookup::type_named(std::string_view name, std::uint32_t enclosing,
                                         Provenance& provenance) {
    auto o = by_name(name, RefContext::type, enclosing);
    if (!o.certain()) {
        // A C++ parameter typed by a using-directive is certified by the
        // include closure, not by by_name()'s workspace-wide name search.
        // Without this hop `store.size()` falls through to a global search
        // and picks up every same-named class's method as a candidate.
        const auto& directives = facts_.namespace_directives;
        if (self_.language == "cpp" && directives.size() == 1) {
            for (const auto ref : directives.signature_types) {
                if (facts_.str(facts_.refs.name[ref]) != name ||
                    facts_.refs.enclosing[ref] != enclosing) {
                    continue;
                }
                o = cpp_namespace_lookup(ws_, facts_, file_, consult(name),
                                         consult(facts_.str(directives.name.front())), ref);
                if (o.certain()) {
                    break;
                }
            }
        }
    }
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
    for (;;) {
        std::string q(scope == extract::kNone ? std::string_view{}
                                              : facts_.str(defs.qualified_name[scope]));
        if (!q.empty()) {
            q += self_.sep;
        }
        q += self_.language == "cpp" && reference_offset_
                 ? cpp_namespace_alias(receiver, *reference_offset_)
                 : std::string(receiver);
        q += self_.sep;
        q += name;
        if (const auto qsid = ws_.strings.find(q)) {
            std::vector<SymRef> found;
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && reachable(e) &&
                    accepts(context, e.kind)) {
                    found.push_back(e.ref);
                }
            }
            prefer_file(found, file_);
            if (auto o = Outcome::of(std::move(found), Provenance::resolved);
                o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        if (scope == extract::kNone) {
            return {};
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
    return TypeIn{.type = type, .file = target.file, .enclosing = target.def};
}

std::optional<Lookup::TypeIn> Lookup::step(const TypeIn& in, std::string_view member) {
    // `find()`: what the method returns; `store`: the field's type.
    const bool called = member.ends_with("()");
    const auto name = called ? member.substr(0, member.size() - 2) : member;
    Lookup there(ws_, in.file, rec(in.file).surface(), consulted_, stems_);
    const auto o = there.member_of_type(in.type, name, called ? RefContext::call : RefContext::read,
                                        in.enclosing);
    if (!o.certain() || o.provenance != Provenance::resolved) {
        return std::nullopt;
    }
    const auto target = o.targets.front();
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    const auto kind = rec(target.file).surface().defs.kind[target.def];
    const bool callable = kind == DefKind::function || kind == DefKind::method;
    if (callable != called) {
        return std::nullopt; // a method's value, or a field called: not a type read here
    }
    return type_of(target);
}

Outcome Lookup::typed(const TypeHint& hint, std::string_view name, RefContext context,
                      std::uint32_t enclosing) {
    if (hint.via == extract::TypeVia::type) {
        return member_of_type(hint.text, name, context, enclosing);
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
    } else {
        at = TypeIn{.type = base, .file = file_, .enclosing = enclosing};
    }
    while (at && !path.empty()) {
        const auto next = path.find(' ');
        at = step(*at, path.substr(0, next));
        path = next == std::string_view::npos ? std::string_view{} : path.substr(next + 1);
    }
    if (!at) {
        return {};
    }
    Lookup there(ws_, at->file, rec(at->file).surface(), consulted_, stems_);
    return there.member_of_type(at->type, name, context, at->enclosing);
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
               cpp_namespace_function(r);
    });
    return Outcome::of(std::move(o.targets), o.provenance);
}

Outcome Lookup::member(std::string_view receiver, bool path, std::string_view name,
                       RefContext context, std::uint32_t enclosing, const TypeHint& hint) {
    const auto name_sid = consult(name);
    if (hint.via != extract::TypeVia::none) {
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
                return with(std::move(found), Provenance::resolved);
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
    const auto receiver_sid = consult(receiver);
    if (self_.language == "cpp" && path && reference_offset_ &&
        cpp_namespace_alias(receiver, *reference_offset_) != receiver) {
        auto result = qualified(receiver, name, context, enclosing);
        std::erase_if(result.targets, [&](SymRef target) {
            NameEntry entry{};
            entry.ref = target;
            entry.file_local = true;
            return !reachable(entry);
        });
        return Outcome::of(std::move(result.targets), Provenance::resolved);
    }
    if (self_.language != "csharp") {
        if (auto imported = imported_member(receiver_sid, name, context);
            imported.kind != Outcome::Kind::none) {
            return imported;
        }
    }
    // A path (`plugin::Plugin`) names a scope, never a value: a variable of
    // the same name (`const plugin::Plugin* plugin`) is not its receiver.
    const auto receiver_binding = path ? ValueBinding{} : binding(receiver_sid, enclosing);
    if (const auto b = receiver_binding.type_row) {
        Provenance p = Provenance::resolved;
        auto type = facts_.str(facts_.bindings.type[*b]);
        if (self_.language == "kotlin" && type.find('.') != std::string_view::npos) {
            return kotlin_qualified_member(type, name, context, enclosing);
        }
        if (self_.language == "java") {
            // Java's receiver heuristics still use the simple class name.
            type = type.substr(type.rfind('.') + 1);
        }
        if (const auto cls = type_named(type, enclosing, p)) {
            if (auto found = member_of(*cls, name, context, 0); !found.empty()) {
                if (self_.language == "cpp" && cpp_member_using(*cls, name, found)) {
                    return with(std::move(found), Provenance::resolved);
                }
                return with(std::move(found), Provenance::heuristic);
            }
            return self_.language == "csharp" ? Outcome{} : global(name_sid, context, true);
        }
        if (self_.language == "csharp") {
            // A visible value shadows the alias even if its type is unresolved.
            return {};
        }
        const auto defined = ws_.names.by_name(consult(type));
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
    if (self_.language == "rust") {
        // `util::double()` after `mod util;`: the receiver is a child module
        // file; `crate::util::double()` spells the module path whole.
        const bool rooted = receiver.starts_with("crate::") || receiver.starts_with("self::") ||
                            receiver.starts_with("super::");
        const auto spec = (rooted ? "" : "self::") + std::string(receiver);
        const auto mod = resolve_import(
            {.language = "rust", .importer = ws_.files.path(file_), .spec = spec, .bound = {}},
            ws_);
        if (!mod.targets.empty() && mod.targets.front() != file_) {
            if (auto o = in_exports(mod.targets, name, context); o.found()) {
                return o;
            }
        }
    }
    if (auto o = path ? qualified(receiver, name, context, enclosing)
                      : members(qualified(receiver, name, context, enclosing));
        o.kind != Outcome::Kind::none) {
        return o;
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
