// What a C++ class has of one name, asked of every base: a field, members, an
// `operator&` (cpp_receivers.cpp). Which of two bases dominates is not worked
// out; a name two of them supply leaves the receiver unknown.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "cpp_value.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::RefContext;

/// The members a class supplies. Each class's own are made once a lookup, so
/// two routes to one class give one pointer; what compares them otherwise
/// counts every element it reads.
struct Lookup::CppMembers {
    std::vector<SymRef> members;
    WorkCount* examined;

    friend bool operator==(const CppMembers& a, const CppMembers& b) {
        *a.examined += std::min(a.members.size(), b.members.size());
        return a.members == b.members;
    }
};

/// One lookup's answers.
struct Lookup::CppSupplyAsked {
    bool bare;
    Asked<CppSupplied> supplied;
    CppSupplied none;
};

/// The field `name` of `cls` or of the bases that have one; one whose type is
/// not told, may not be there, or that two bases each supply another of, has an
/// empty `text`.
std::optional<Lookup::CppValue> Lookup::cpp_field(SymRef cls, std::string_view name) {
    Asked<std::optional<CppValue>> asked;
    return cpp_field(cls, name, asked);
}

std::optional<Lookup::CppValue> Lookup::cpp_field(SymRef cls, std::string_view name,
                                                  Asked<std::optional<CppValue>>& asked) {
    return once(asked, cls, std::optional(CppValue{}), [&]() -> std::optional<CppValue> {
        ++ws_.candidates_examined; // a class asked
        const auto& record = rec(cls.file);
        const auto& facts = record.surface();
        const auto& defs = facts.defs;
        std::optional<CppValue> out;
        consult(name);
        const auto whole =
            ws_.strings.find(cpp_join(facts.str(defs.qualified_name[cls.def]), name));
        for (const auto& e : whole ? ws_.names.by_qname(*whole) : std::span<const NameEntry>{}) {
            ++ws_.candidates_examined;
            const auto row = e.ref.def;
            if (e.ref.file != cls.file || e.kind != extract::DefKind::field ||
                defs.parent[row] != cls.def) {
                continue;
            }
            const auto at = defs.name_range[row].bytes.begin;
            if (cpp().excluded(cls.file, at, at_)) {
                continue;
            }
            const auto type = facts.str(defs.type[row]);
            if ((out && out->text != type) || cpp().conditional(cls.file, at, at_)) {
                return CppValue{}; // an `#if` has two, or this one and a base's
            }
            out = CppValue{.text = std::string(type),
                           .file = cls.file,
                           .at = at,
                           .enclosing = cls.def,
                           .cls = std::nullopt};
        }
        if (!out && cpp().member_using(cls, name)) {
            return CppValue{}; // `using Base::f;`: not the first base's
        }
        const auto bases = record.bases.find(cls.def);
        if (out || bases.empty()) {
            return out;
        }
        const OpenClass open(ws_.classes_open);
        if (open.too_deep()) {
            return CppValue{}; // a base not asked may have it, and hide a shallower one's
        }
        // Every base is asked: which of two dominates is not worked out.
        Lookup there(ws_, cls.file, facts, consulted_, stems_);
        bool unseen = false;
        std::optional<CppValue> found;
        for (const auto r : bases) {
            const auto base = there.proven_base(r);
            if (!base || *base == cls) {
                unseen = true; // what it has is not known
                continue;
            }
            auto from = cpp_field(*base, name, asked);
            if (!from) {
                continue;
            }
            if (found && (from->file != found->file || from->at != found->at)) {
                return CppValue{};
            }
            found = std::move(from);
        }
        return found && unseen ? std::optional(CppValue{}) : found;
    });
}

/// The members `name` of `cls`. `doubt`: another class's may be meant.
std::vector<SymRef> Lookup::cpp_members(SymRef cls, std::string_view name, RefContext context,
                                        bool& doubt) {
    auto found = member_of(cls, name, context, 0);
    const auto begin = [&](SymRef t) {
        return rec(t.file).surface().defs.range[t.def].bytes.begin;
    };
    const auto excluded = [&](SymRef t) { return cpp().excluded(t.file, begin(t), at_); };
    if (!std::ranges::all_of(found, excluded)) {
        std::erase_if(found, excluded);
    }
    // What is declared in an `#if` may not hide a base's. A body outside the
    // class hides nothing.
    const auto inside = [&](SymRef t) { return in_class(rec(t.file).surface(), t.def); };
    const bool declared = std::ranges::any_of(found, inside);
    doubt = doubt || std::ranges::any_of(found, [&](SymRef t) {
                return (inside(t) || !declared) && cpp().conditional(t.file, begin(t), at_);
            });
    // `template <> void Box<int>::m() {}`.
    const auto specialized = ws_.cpp_names.by_name(consult(name), CppName::Kind::specialization);
    doubt = doubt || std::ranges::any_of(found, [&](SymRef t) {
                return std::ranges::find(specialized, rec(t.file).def_qname[t.def],
                                         &CppName::owner) != specialized.end();
            });
    doubt = doubt || (!found.empty() && cpp_using_other(cls, name, found));
    // member_of() takes the first base that has it; another may too.
    doubt = doubt || (!found.empty() && !cpp_supplied(cls, name, context));
    return found;
}

std::optional<std::vector<SymRef>> Lookup::cpp_supplied(SymRef cls, std::string_view name,
                                                        RefContext context, bool bare) {
    CppSupplyAsked asked{.bare = bare,
                         .supplied = {},
                         .none = std::make_shared<const CppMembers>(
                             CppMembers{.members = {}, .examined = &ws_.candidates_examined})};
    const auto found = cpp_supplied(cls, name, context, asked);
    return found ? std::optional(found->members) : std::nullopt;
}

/// Shared, not copied: a class every route reaches gives each the one answer.
Lookup::CppSupplied Lookup::cpp_supplied(SymRef cls, std::string_view name, RefContext context,
                                         CppSupplyAsked& asked) {
    return once(asked.supplied, cls, CppSupplied{}, [&]() -> CppSupplied {
        ++ws_.candidates_examined; // a class asked
        const OpenClass open(ws_.classes_open);
        if (open.too_deep()) {
            return nullptr;
        }
        if (auto own = direct_members(cls, name, context, false); !own.empty()) {
            return std::make_shared<const CppMembers>(
                CppMembers{.members = std::move(own), .examined = &ws_.candidates_examined});
        }
        const auto& record = rec(cls.file);
        Lookup there(ws_, cls.file, record.surface(), consulted_, stems_);
        CppSupplied found = asked.none;
        for (const auto r : record.bases.find(cls.def)) {
            if (asked.bare && record.base(r).guarded) {
                continue;
            }
            const auto base = there.proven_base(r);
            auto from = base && *base != cls ? cpp_supplied(*base, name, context, asked) : nullptr;
            if (!from) {
                return nullptr; // out of sight
            }
            if (from->members.empty() || from == found) {
                continue; // nothing, or what another route already gave
            }
            if (!found->members.empty() && *from != *found) {
                return nullptr; // two bases that each have one
            }
            found = std::move(from);
        }
        return found;
    });
}

/// The type that `Square() : Shape(1)` of `cls` makes a part of itself with, where no field of
/// `cls` is called `name`: the base its head calls so, or itself, whose other constructor is
/// meant. A base that is not here is nothing, whatever else has the name. nullopt: neither.
std::optional<Outcome> Lookup::cpp_initialized(SymRef cls, std::string_view name) {
    const auto& record = rec(cls.file);
    const auto& facts = record.surface();
    if (facts.str(facts.defs.name[cls.def]) == name) {
        return Outcome::of({cls}, graph::Provenance::resolved);
    }
    Lookup there(ws_, cls.file, facts, consulted_, stems_);
    for (const auto row : record.bases.find(cls.def)) {
        if (const auto written = record.base(row); written.name == name) {
            const auto base = there.named_base(written);
            return base ? Outcome::of({*base}, graph::Provenance::resolved) : Outcome::park();
        }
    }
    return std::nullopt;
}

/// `using Base::m;` in `cls` names the member of another base than `found`'s.
bool Lookup::cpp_using_other(SymRef cls, std::string_view name, std::span<const SymRef> found) {
    const auto& record = rec(cls.file);
    const auto& usings = record.surface().cpp->usings;
    const auto owner = [&](SymRef t) {
        const auto& facts = rec(t.file).surface();
        return cpp_untemplated(cpp_parent(facts.str(facts.defs.qualified_name[t.def])));
    };
    return std::ranges::any_of(
        ws_.cpp_names.by_name(consult(name), CppName::Kind::using_name, cls.file,
                              record.def_qname[cls.def]),
        [&](const CppName& e) {
            const auto base = cpp_untemplated(cpp_parent(record.surface().str(usings.path[e.row])));
            return usings.scope_kind[e.row] == extract::CppScope::type &&
                   !std::ranges::all_of(
                       found, [&](SymRef t) { return cpp_last(owner(t)) == cpp_last(base); });
        });
}

/// A function outside any class declares an `operator&` that may be unary
/// (extract/cpp_scopes.cpp): of which types, is not asked.
bool Lookup::cpp_free_address() {
    const auto free = [&](const CppName& e) {
        return rec(e.file).surface().cpp->hidden.scope_kind[e.row] != extract::CppScope::type;
    };
    return std::ranges::any_of(ws_.cpp_names.by_name(consult("&"), CppName::Kind::hidden), free);
}

/// `&x` of a `cls` is a pointer to it: neither the class nor a base says
/// otherwise. A base out of sight may, unless it is the standard library's.
bool Lookup::cpp_plain_address(SymRef cls) {
    Asked<bool> asked;
    return cpp_plain_address(cls, asked);
}

bool Lookup::cpp_plain_address(SymRef cls, Asked<bool>& asked) {
    return once(asked, cls, false, [&] {
        ++ws_.candidates_examined; // a class asked
        const auto& record = rec(cls.file);
        const OpenClass open(ws_.classes_open);
        if (open.too_deep() ||
            !ws_.cpp_names
                 .by_name(consult("&"), CppName::Kind::hidden, cls.file, record.def_qname[cls.def])
                 .empty()) {
            return false;
        }
        const auto& facts = record.surface();
        Lookup there(ws_, cls.file, facts, consulted_, stems_);
        return std::ranges::all_of(record.bases.find(cls.def), [&](BaseRow r) {
            if (const auto base = there.proven_base(r)) {
                return *base != cls && cpp_plain_address(*base, asked);
            }
            const auto written = record.base(r);
            return written.receiver == "std" &&
                   cpp_std_at(cls.file, written.begin, facts.defs.parent[cls.def]);
        });
    });
}

} // namespace ulsp::analysis::resolve
