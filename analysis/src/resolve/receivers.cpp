// Receiver typing: resolve `x.m()` from what is known about `x`:
//   self / this / $this / @ / Self -> the enclosing class (or the qualified owner of
//                              an `impl` / Go receiver method);
//   a Tier 3 type           -> the type engine proved `x: T` (types/annotate),
//                              or `x` is what a function returns whose
//                              declared type is T: `T.m`, provenance resolved;
//   a lexical binding       -> `x = new Foo()`, `x: Foo`, `Foo x` (extract's
//                              Bindings), provenance `heuristic`; bound to a
//                              type no file defines: parked;
//   an import binding       -> the module's export table;
//   a qualified path        -> `Mod::m`, `M.add` in the qualified-name table;
//   a type name             -> static access, `Foo.create()`.
// Anything else is an untyped receiver: candidate edges only, never certain —
// unless it names a type or is spelled as a path (`T::m`), when a miss is
// parked: unknown, never a candidate on another type.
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

std::optional<std::uint32_t> Lookup::binding(Sid name, std::uint32_t enclosing) const {
    const auto rows = self_.bindings.find(name);
    if (rows.empty()) {
        return std::nullopt;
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
    return ambiguous ? std::nullopt : best;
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

std::vector<SymRef> Lookup::member_of(SymRef owner, std::string_view name, RefContext context,
                                      int depth, bool static_only) {
    // Inheritance chains deeper than this are rare, and a cycle in broken
    // code must not recurse forever.
    constexpr int kMaxDepth = 4;
    if (depth > kMaxDepth) {
        return {};
    }
    const auto& o = rec(owner.file);
    std::vector<SymRef> found;
    if (o.language == "java" || o.language == "kotlin" || (static_only && o.language == "csharp")) {
        const auto& defs = o.surface().defs;
        for (const auto row : o.by_name.find(consult(name))) {
            ++ws_.candidates_examined;
            if (defs.parent[row] == owner.def && accepts(context, defs.kind[row]) &&
                (!static_only || o.is_static(row))) {
                found.push_back({owner.file, row});
            }
        }
    } else {
        std::string q(o.surface().str(o.surface().defs.qualified_name[owner.def]));
        q += o.sep;
        q += name;
        if (const auto qsid = ws_.strings.find(q)) {
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family != o.family || (e.file_local && e.ref.file != owner.file) ||
                    !accepts(context, e.kind)) {
                    continue;
                }
                if (o.members_only) {
                    const auto& facts = rec(e.ref.file).surface();
                    // In-class declarations belong to that class, even when a
                    // different class has the same qualified spelling.
                    if (in_class(facts, e.ref.def)) {
                        if (SymRef{e.ref.file, facts.defs.parent[e.ref.def]} != owner) {
                            continue;
                        }
                    } else if (e.kind != DefKind::method ||
                               (e.ref.file != owner.file &&
                                o.surface().defs.visibility[owner.def] ==
                                    extract::Visibility::file)) {
                        continue;
                    }
                }
                found.push_back(e.ref);
            }
        }
    }
    prefer_file(found, owner.file);
    const bool java_overloads = static_only && o.language == "java" && context == RefContext::call;
    if (!found.empty() && !java_overloads) {
        return found;
    }
    // Resolve bases in the owner's file, including inherited static overloads.
    Lookup there(ws_, owner.file, o.surface(), consulted_, stems_);
    there.member_depth_ = depth + 1;
    const auto& refs = o.surface().refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != RefContext::inherit || refs.enclosing[r] != owner.def) {
            continue;
        }
        Provenance ignored = Provenance::resolved;
        if (const auto base = there.type_named(o.surface().str(refs.name[r]), owner.def, ignored)) {
            if (*base == owner) {
                continue;
            }
            auto inherited = member_of(*base, name, context, depth + 1, static_only);
            if (java_overloads) {
                found.insert(found.end(), inherited.begin(), inherited.end());
            } else if (!inherited.empty()) {
                return inherited;
            }
        }
    }
    return found;
}

std::optional<SymRef> Lookup::type_named(std::string_view name, std::uint32_t enclosing,
                                         Provenance& provenance) {
    auto o = by_name(name, RefContext::type, enclosing);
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
        q += receiver;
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

Outcome Lookup::member_of_type(std::string_view type, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    Provenance p = Provenance::resolved;
    if (const auto cls = type_named(type, enclosing, p)) {
        return Outcome::of(member_of(*cls, name, context, 0), p);
    }
    // A Lua class table or a namespace: `Account.deposit` by qualified name.
    if (auto o = qualified(type, name, context, enclosing); o.certain()) {
        return o;
    }
    return {};
}

Outcome Lookup::typed(const TypeHint& hint, std::string_view name, RefContext context,
                      std::uint32_t enclosing) {
    if (hint.via == extract::TypeVia::type) {
        return member_of_type(hint.text, name, context, enclosing);
    }
    // `repo = makeRepo(); repo.find()`: the callee, proven, and its declared type.
    const auto callee = by_name(hint.text, RefContext::call, enclosing);
    if (!callee.certain() || callee.provenance != Provenance::resolved) {
        return {};
    }
    const auto target = callee.targets.front();
    if (target.def == extract::kNone) {
        return {};
    }
    const auto& facts = rec(target.file).surface();
    const auto type = facts.str(facts.defs.type[target.def]);
    if (type.empty()) {
        return {};
    }
    Lookup there(ws_, target.file, facts, consulted_, stems_);
    return there.member_of_type(type, name, context, target.def);
}

Outcome Lookup::members(Outcome o) const {
    if (!self_.members_only || !o.found()) {
        return o;
    }
    // C, C++: a value's member (`x.f`, `x.y.f`) is never a namespace's free
    // function, whatever the last name spells.
    std::erase_if(o.targets, [&](SymRef r) {
        const auto& f = rec(r.file).surface();
        return f.defs.kind[r.def] == DefKind::function && !in_class(f, r.def);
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
                for (std::uint32_t r = 0; r < o.surface().refs.size() && found.empty(); ++r) {
                    if (o.surface().refs.context[r] == RefContext::inherit &&
                        o.surface().refs.enclosing[r] == owner->def) {
                        Provenance p = Provenance::resolved;
                        if (const auto base = there.type_named(
                                o.surface().str(o.surface().refs.name[r]), owner->def, p)) {
                            found = member_of(*base, name, context, 1);
                        }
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
    if (const auto rows = self_.imports_by_name.find(receiver_sid);
        self_.language != "csharp" && !rows.empty()) {
        for (const auto i : rows) {
            const auto& imp = self_.imports[i];
            if (imp.external) {
                Outcome o;
                o.kind = Outcome::Kind::external;
                return o;
            }
            if (auto o = in_exports(imp.targets, name, context); o.found()) {
                return o;
            }
        }
    }
    // A path (`plugin::Plugin`) names a scope, never a value: a variable of
    // the same name (`const plugin::Plugin* plugin`) is not its receiver.
    if (const auto b = path ? std::nullopt : binding(receiver_sid, enclosing)) {
        Provenance p = Provenance::resolved;
        const auto type = facts_.str(facts_.bindings.type[*b]);
        if (self_.language == "kotlin" && type.find('.') != std::string_view::npos) {
            return kotlin_qualified_member(type, name, context, enclosing);
        }
        if (const auto cls = type_named(type, enclosing, p)) {
            if (auto found = member_of(*cls, name, context, 0); !found.empty()) {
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
