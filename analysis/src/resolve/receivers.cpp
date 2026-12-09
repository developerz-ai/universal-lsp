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
    const auto& b = self_.facts().bindings;
    std::optional<std::uint32_t> best;
    int best_depth = -1;
    for (const auto row : rows) {
        const auto scope = b.scope[row];
        if (!visible_from(scope, enclosing)) {
            continue;
        }
        int depth = 0;
        for (auto p = scope; p != extract::kNone; p = self_.facts().defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth) {
            best = row;
            best_depth = depth;
        }
    }
    return best;
}

std::optional<SymRef> Lookup::owner_of(std::uint32_t enclosing) {
    const auto& defs = self_.facts().defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (class_like(defs.kind[p])) {
            return SymRef{file_, p};
        }
        if (defs.kind[p] != DefKind::method) {
            continue;
        }
        // An explicit qualifier names the owner when the nesting does not:
        // its prefix differs from the parent's qualified name.
        const auto q = self_.facts().str(defs.qualified_name[p]);
        const auto cut = q.rfind(self_.sep);
        const auto parent = defs.parent[p];
        const auto parent_q = parent == extract::kNone
                                  ? std::string_view{}
                                  : self_.facts().str(defs.qualified_name[parent]);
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

std::optional<SymRef> Lookup::proven_base(std::uint32_t ref) {
    const auto& facts = self_.facts();
    const auto& refs = facts.refs;
    // A qualified base must not bind through its bare name. A workspace-
    // unique guess also cannot prove an inherited member or a return type.
    if (refs.receiver[ref].length != 0) {
        return std::nullopt;
    }
    Provenance provenance = Provenance::resolved;
    const auto base = type_named(facts.str(refs.name[ref]), refs.enclosing[ref], provenance);
    return provenance == Provenance::resolved ? base : std::nullopt;
}

std::vector<SymRef> Lookup::member_of(SymRef owner, std::string_view name, RefContext context,
                                      int depth) {
    return find_member(owner, name, context, depth).value_or(std::vector<SymRef>{});
}

std::optional<std::vector<SymRef>> Lookup::find_member(SymRef owner, std::string_view name,
                                                       RefContext context, int depth) {
    // Inheritance chains deeper than this are rare, and a cycle in broken
    // code must not recurse forever.
    constexpr int kMaxDepth = 4;
    if (depth > kMaxDepth) {
        return std::nullopt;
    }
    const auto& o = rec(owner.file);
    const auto owner_q = o.facts().str(o.facts().defs.qualified_name[owner.def]);
    std::string q(owner_q);
    q += o.sep;
    q += name;
    if (const auto qsid = ws_.strings.find(q)) {
        std::vector<SymRef> local;
        std::vector<SymRef> out_of_line;
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family != o.family || (e.file_local && e.ref.file != owner.file) ||
                !accepts(context, e.kind)) {
                continue;
            }
            if (o.members_only) {
                const auto& facts = rec(e.ref.file).facts();
                // In-class declarations belong to that class, even when a
                // different class has the same qualified spelling.
                if (in_class(facts, e.ref.def)) {
                    if (SymRef{e.ref.file, facts.defs.parent[e.ref.def]} != owner) {
                        continue;
                    }
                } else if (e.kind != DefKind::method ||
                           (e.ref.file != owner.file &&
                            o.facts().defs.visibility[owner.def] == extract::Visibility::file)) {
                    continue;
                }
            }
            (e.ref.file == owner.file ? local : out_of_line).push_back(e.ref);
        }
        if (!local.empty()) {
            return local;
        }
        // A file declaring its own class of this name holds its own
        // members, not out-of-line definitions of the selected owner.
        std::erase_if(out_of_line, [&](SymRef member) {
            const auto& target = rec(member.file);
            const auto& facts = target.facts();
            return std::ranges::any_of(target.by_name.find(o.def_name[owner.def]),
                                       [&](std::uint32_t row) {
                                           ++ws_.candidates_examined;
                                           return class_like(facts.defs.kind[row]) &&
                                                  target.def_qname[row] == o.def_qname[owner.def];
                                       });
        });
        if (!out_of_line.empty()) {
            return out_of_line;
        }
    }
    // Not declared here: the bases, resolved from the owner's own file.
    Lookup there(ws_, owner.file, consulted_, stems_);
    const auto& refs = o.facts().refs;
    std::vector<std::uint32_t> parents;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] == RefContext::inherit && refs.enclosing[r] == owner.def) {
            parents.push_back(r);
        }
    }
    for (const auto r : parents) {
        const auto base = there.proven_base(r);
        if (!base || *base == owner) {
            return std::nullopt;
        }
        auto inherited = find_member(*base, name, context, depth + 1);
        if (!inherited) {
            return std::nullopt; // an unknown earlier base could supply this member
        }
        if (!inherited->empty()) {
            if (o.language == "python" && parents.size() > 1) {
                const auto& parent = rec(base->file);
                const auto qualified =
                    std::string(parent.facts().str(parent.facts().defs.qualified_name[base->def])) +
                    parent.sep + std::string(name);
                if (std::ranges::any_of(*inherited, [&](SymRef member) {
                        const auto& facts = rec(member.file).facts();
                        return facts.str(facts.defs.qualified_name[member.def]) != qualified;
                    })) {
                    return std::nullopt; // the remaining bases can precede a grandparent in C3
                }
            }
            return inherited;
        }
    }
    return std::vector<SymRef>{};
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
    const auto& defs = self_.facts().defs;
    auto scope = enclosing;
    while (scope != extract::kNone && !class_like(defs.kind[scope])) {
        scope = defs.parent[scope];
    }
    for (;;) {
        std::string q(scope == extract::kNone ? std::string_view{}
                                              : self_.facts().str(defs.qualified_name[scope]));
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

std::optional<Lookup::TypeIn> Lookup::type_of(SymRef target) const {
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    const auto& facts = rec(target.file).facts();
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
    Lookup there(ws_, in.file, consulted_, stems_);
    const auto o = there.member_of_type(in.type, name, called ? RefContext::call : RefContext::read,
                                        in.enclosing);
    if (!o.certain() || o.provenance != Provenance::resolved) {
        return std::nullopt;
    }
    const auto target = o.targets.front();
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    const auto kind = rec(target.file).facts().defs.kind[target.def];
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
    Lookup there(ws_, at->file, consulted_, stems_);
    return there.member_of_type(at->type, name, context, at->enclosing);
}

Outcome Lookup::members(Outcome o) const {
    if (!self_.members_only || !o.found()) {
        return o;
    }
    // C, C++: a value's member (`x.f`, `x.y.f`) is never a namespace's free
    // function, whatever the last name spells.
    std::erase_if(o.targets, [&](SymRef r) {
        const auto& f = rec(r.file).facts();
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
                Lookup there(ws_, owner->file, consulted_, stems_);
                const auto& o = rec(owner->file);
                for (std::uint32_t r = 0; r < o.facts().refs.size() && found.empty(); ++r) {
                    if (o.facts().refs.context[r] == RefContext::inherit &&
                        o.facts().refs.enclosing[r] == owner->def) {
                        const auto base = there.proven_base(r);
                        if (!base) {
                            break;
                        }
                        auto inherited = find_member(*base, name, context, 1);
                        if (!inherited) {
                            break;
                        }
                        found = std::move(*inherited);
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
    if (const auto rows = self_.imports_by_name.find(receiver_sid); !rows.empty()) {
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
        const auto type = self_.facts().str(self_.facts().bindings.type[*b]);
        if (const auto cls = type_named(type, enclosing, p)) {
            if (auto found = member_of(*cls, name, context, 0); !found.empty()) {
                return with(std::move(found), Provenance::heuristic);
            }
            return global(name_sid, context, true); // typed, but no such member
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
    }
    if (self_.language == "rust") {
        // `util::double()` after `mod util;`: the receiver is a child module
        // file; `crate::util::double()` spells the module path whole.
        const bool rooted = receiver.starts_with("crate::") || receiver.starts_with("self::") ||
                            receiver.starts_with("super::");
        const auto spec = (rooted ? "" : "self::") + std::string(receiver);
        const auto mod = resolve_import(
            {.language = "rust", .importer = ws_.files.path(file_), .spec = spec, .bound = {}},
            ws_.files, ws_.config);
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
