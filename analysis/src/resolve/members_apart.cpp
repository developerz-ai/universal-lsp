// A method that is written in another file than its class: Go's `func (r *Repo) Find()`, Swift's
// `extension Repo`, C++'s `void Till::open() {}`. Several classes may be called so, each in a
// module of its own: it is of the one that the name means where the method is written.
#include "base_order.hpp"
#include "cpp_lookup.hpp"
#include "cpp_names.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "provided_as.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// Whether `type` is another name, `type Repo = a.Repo` or `typealias Till = A.Till`, in a file
/// that imports `from`: the type of that name there. Go's `type Repo a.Repo` has the row of an
/// alias too, and a call of what it lacks does not compile.
bool hands_on(Workspace& ws, SymRef type, FileId from, FlatSet<Sid>& consulted) {
    const auto& at = ws.records[type.file];
    if (at.surface().defs.kind[type.def] != extract::DefKind::type) {
        return false;
    }
    // Told when it imports another.
    consulted.insert(ws.strings.intern(brought_by(ws.files.path(type.file))));
    return std::ranges::any_of(at.imports, [&](const ImportResolution& each) {
        return std::ranges::find(each.targets, from) != each.targets.end();
    });
}

/// What `def` is a member as: `this.open = () => 1` in a method is of what the method is.
std::uint32_t member_around(const extract::Defs& defs, std::uint32_t def) {
    while (defs.parent[def] != extract::kNone && extract::callable(defs.kind[defs.parent[def]])) {
        def = defs.parent[def];
    }
    return def;
}

} // namespace

bool passed_over(Workspace& ws, SymRef member, MemberSide side, FileId of) {
    if (side == MemberSide::either ||
        ws.records[member.file].unseen_names != extract::UnseenNames::es_module) {
        return false;
    }
    const auto& r = ws.records[member.file];
    const auto& defs = r.surface().defs;
    const auto at = member_around(defs, member.def);
    const auto owner = defs.parent[at];
    if (owner == extract::kNone || defs.kind[owner] != extract::DefKind::class_ ||
        r.is_static(at) == (side == MemberSide::statics)) {
        return false;
    }
    if (member.file == of) { // else most likely of another class that is called so
        ws.other_side.push_back(member);
    }
    return true;
}

Outcome or_other_side(Workspace& ws, Outcome o, std::string_view name) {
    if (o.found() || ws.other_side.empty()) {
        return o;
    }
    auto members = std::exchange(ws.other_side, {});
    const auto called = ws.strings.find(name);
    std::erase_if(members, [&](SymRef m) { // of a step on the way there
        return !called || ws.records[m.file].def_name[m.def] != *called;
    });
    if (members.empty()) {
        return o;
    }
    const auto owner = [&](SymRef m) {
        const auto& defs = ws.records[m.file].surface().defs;
        return SymRef{m.file, defs.parent[member_around(defs, m.def)]};
    };
    const auto nearest = owner(members.front()); // which hides those of its bases
    std::erase_if(members, [&](SymRef m) { return owner(m) != nearest; });
    o = Outcome::of(std::move(members), graph::Provenance::heuristic);
    o.demote();
    return o;
}

MemberSide side_of_this(const FileRecord& r, std::uint32_t owner, std::uint32_t enclosing) {
    if (r.unseen_names != extract::UnseenNames::es_module) {
        return MemberSide::either;
    }
    const auto& defs = r.surface().defs;
    auto at = enclosing;
    while (at != extract::kNone && at != owner && defs.parent[at] != owner) {
        at = defs.parent[at];
    }
    if (at == owner) {
        return MemberSide::either;
    }
    return at == extract::kNone || r.is_static(at) ? MemberSide::statics : MemberSide::instances;
}

std::vector<SymRef> Lookup::above(SymRef owner, std::string_view name,
                                  extract::RefContext context) {
    const auto& o = rec(owner.file);
    Lookup there(ws_, owner.file, o.surface(), consulted_, stems_);
    const BaseOrder order(*this, owner);
    if (o.language == "scala") {
        return order.linear(name, context, false, {}, BaseOrder::For::super)
            .value_or(std::vector<SymRef>{});
    }
    const auto parents = order.rows(BaseOrder::For::super);
    bool hidden = false;
    for (const auto r : parents) {
        const auto base = there.proven_base(r);
        auto inherited = base ? find_member(*base, name, context, 1) : std::nullopt;
        if (!base || !inherited) {
            hidden = hidden || order.hides(r);
            if (hidden && !guesses_past(o.language)) {
                break;
            }
            continue;
        }
        if (order.asks(r, *inherited)) {
            continue; // `super.open()` runs what is written
        }
        if (hidden && !inherited->empty()) {
            ws_.behind = std::move(*inherited);
            break;
        }
        if (!inherited->empty()) {
            return ordered_python_member(o.language, parents.size(), *base, *inherited)
                       ? std::move(*inherited)
                       : std::vector<SymRef>{};
        }
    }
    return {};
}

Outcome Lookup::of_this(SymRef owner, bool super, std::string_view name,
                        extract::RefContext context, std::uint32_t enclosing) {
    const auto on = [&](MemberSide side) {
        const OfSide of(side_, side);
        return Outcome::of(super ? above(owner, name, context) : called_on(owner, name, context),
                           graph::Provenance::resolved);
    };
    const auto side = side_of_this(self_, owner.def, enclosing);
    if (side != MemberSide::either || self_.unseen_names != extract::UnseenNames::es_module) {
        return on(side);
    }
    // `[Symbol.iterator]() { this.open(); }` is of an instance and `static { this.open(); }` of the
    // class: neither has a name, and nothing says which of them it is.
    auto o = on(MemberSide::instances);
    auto statics = on(MemberSide::statics);
    const bool of_the_class = std::ranges::any_of(statics.targets, [&](SymRef member) {
        const auto& there = rec(member.file); // an interface's are of its objects alone
        return there.is_static(member_around(there.surface().defs, member.def));
    });
    if (!o.found() || !of_the_class) {
        return o.found() ? o : statics;
    }
    o.targets.insert(o.targets.end(), statics.targets.begin(), statics.targets.end());
    o = Outcome::of(std::move(o.targets), graph::Provenance::resolved);
    o.demote();
    return o;
}

bool of_another_package(Workspace& ws, FileId file, SymRef member, Sid called) {
    const auto& there = ws.records[member.file];
    const auto& parent = there.surface().defs.parent;
    auto top = member.def;
    while (top != extract::kNone && parent[top] != extract::kNone) {
        top = parent[top];
    }
    if (member.file == file || top == extract::kNone || there.def_name[top] != called) {
        return false;
    }
    const auto& self = ws.records[file];
    return std::ranges::none_of(self.imports_by_name.find(called), [&](std::uint32_t row) {
        return std::ranges::any_of(self.imports[row].targets, [&](FileId from) {
            return ws.records[from].package == there.package;
        });
    });
}

/// Leaves of `members`, which are in other files than `owner` and qualified with its name, those
/// that are not another's of that name.
void Lookup::drop_of_another(std::vector<SymRef>& members, SymRef owner) {
    const auto& o = rec(owner.file);
    const auto name = o.def_name[owner.def];
    const auto whole = o.def_qname[owner.def];
    const bool by_import = o.unseen_names == extract::UnseenNames::module ||
                           o.unseen_names == extract::UnseenNames::es_module;
    const bool go = o.language == "go";
    // A directory has one package in Go, and `a_test` beside `a`.
    const auto one_package = [&](SymRef member) {
        return rec(member.file).package == o.package &&
               paths::dirname(ws_.files.path(member.file)) ==
                   paths::dirname(ws_.files.path(owner.file));
    };
    std::erase_if(members, [&](SymRef member) {
        const auto& there = rec(member.file);
        const auto& defs = there.surface().defs;
        // `const Kit = { gone() {} }`, `def Kit(): def gone(): ..`: where a file sees of another
        // what it imports, that is the constant's and the function's. Ruby's
        // `Shelf = Struct.new do ..` is a class, and one opened again.
        const auto in = defs.parent[member.def];
        if (by_import && in != extract::kNone && there.def_qname[in] == whole) {
            return true;
        }
        if (go && !one_package(member) && !hands_on(ws_, owner, member.file, consulted_)) {
            return true;
        }
        if (in != extract::kNone && detail::in_parts(o, owner.def) &&
            there.def_qname[in] == whole) {
            consulted_.insert(name); // told when that one is a part no more
            return !detail::parts_of_one(ws_, owner, {member.file, in});
        }
        // A member belongs to its own class declaration even when qualified names coincide.
        return std::ranges::any_of(there.by_name.find(name), [&](std::uint32_t row) {
            ++ws_.candidates_examined;
            return extract::owns_members(defs.kind[row]) && there.def_qname[row] == whole;
        });
    });
    const bool cpp = o.language == "cpp";
    // Of more than the cap none is an answer.
    if (members.empty() || members.size() > kCandidateCap || (!cpp && o.language != "swift")) {
        return;
    }
    consult(ws_.strings.str(name)); // another one that comes may be what is meant
    std::vector<SymRef> called;
    for (const auto& e : ws_.names.by_qname(whole)) {
        ++ws_.candidates_examined;
        if (e.family == o.family && extract::owns_members(e.kind) &&
            (!cpp || cpp_has_body(rec(e.ref.file).surface(), e.ref.def))) {
            called.push_back(e.ref);
        }
    }
    if (called.size() < 2 || std::ranges::find(called, owner) == called.end()) {
        return; // the only one, or a declaration `class Till;` of whichever
    }
    called = in_own_order(ws_, std::move(called));
    const auto reads = [&](FileId file, FileId other) {
        Lookup at(ws_, file, rec(file).surface(), consulted_, stems_);
        const auto& unit = at.cpp().unit();
        for (const auto each : unit.files()) { // told when one of them includes another
            consult(brought_by(ws_.files.path(each)));
        }
        return unit.first(other, 0).has_value();
    };
    std::erase_if(members, [&](SymRef member) {
        if (cpp) { // it includes the class, or stands in a `till.inl` that the class's file does
            return !reads(member.file, owner.file) && !reads(owner.file, member.file);
        }
        Lookup from(ws_, member.file, rec(member.file).surface(), consulted_, stems_);
        consult(brought_by(ws_.files.path(member.file)));
        auto meant = called;
        // Where that file is in a module and shows none, nothing says whose it is.
        return !from.prefer_swift_module(meant) || std::ranges::none_of(meant, [&](SymRef t) {
            return t == owner || hands_on(ws_, t, owner.file, consulted_) ||
                   hands_on(ws_, owner, t.file, consulted_);
        });
    });
}

} // namespace ulsp::analysis::resolve
