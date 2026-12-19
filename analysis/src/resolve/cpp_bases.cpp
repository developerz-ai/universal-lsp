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

namespace {

/// `answer()` of `cls` at `depth`, worked out once a lookup.
template <class Asked, class Answer>
typename Asked::mapped_type once(Asked& asked, SymRef cls, int depth, Answer answer) {
    const auto key = std::tuple(cls.file, cls.def, depth);
    if (const auto it = asked.find(key); it != asked.end()) {
        return it->second;
    }
    auto out = answer();
    asked.emplace(key, out);
    return out;
}

} // namespace

/// The members a class supplies. Each class's own are made once a lookup, so
/// two routes to one class give one pointer; what compares them otherwise
/// counts every element it reads.
struct Lookup::CppMembers {
    std::vector<SymRef> members;
    std::uint64_t* examined;

    friend bool operator==(const CppMembers& a, const CppMembers& b) {
        *a.examined += std::min(a.members.size(), b.members.size());
        return a.members == b.members;
    }
};

/// One lookup's answers: by (class, depth), and each class's own members by
/// class alone, whatever depth it is asked from.
struct Lookup::CppSupplyAsked {
    CppAsked<CppSupplied> by_depth;
    std::map<std::pair<FileId, std::uint32_t>, CppSupplied> own;
    CppSupplied none;
};

/// The field `name` of `cls` or of the bases that have one; one whose type is
/// not told, may not be there, or that two bases each supply another of, has an
/// empty `text`.
std::optional<Lookup::CppValue> Lookup::cpp_field(SymRef cls, std::string_view name) {
    CppAsked<std::optional<CppValue>> asked;
    return cpp_field(cls, name, 0, asked);
}

std::optional<Lookup::CppValue> Lookup::cpp_field(SymRef cls, std::string_view name, int depth,
                                                  CppAsked<std::optional<CppValue>>& asked) {
    return once(asked, cls, depth, [&]() -> std::optional<CppValue> {
        constexpr int max_depth = 4;
        ++ws_.candidates_examined; // a class asked
        const auto& record = rec(cls.file);
        const auto& facts = record.surface();
        const auto& hidden = facts.cpp->hidden;
        const auto body = facts.defs.range[cls.def].bytes;
        std::optional<CppValue> out;
        for (const auto& e : ws_.cpp_names.by_name(consult(name), CppName::Kind::hidden, cls.file,
                                                   record.def_qname[cls.def])) {
            ++ws_.candidates_examined;
            const auto at = hidden.at[e.row];
            if (hidden.scope_kind[e.row] != extract::CppScope::type || at < body.begin ||
                at > body.end || cpp().excluded(cls.file, at, at_)) {
                continue;
            }
            const auto type = facts.str(hidden.type[e.row]);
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
        if (depth > max_depth) {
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
            auto from = cpp_field(*base, name, depth + 1, asked);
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
    // A function object, or `using Base::m;` of a base that is not the one found.
    doubt = doubt || (!found.empty() && cpp_field_called(cls, name, found));
    // member_of() takes the first base that has it; another may too.
    doubt = doubt || (!found.empty() && !cpp_supplied(cls, name, context));
    return found;
}

std::optional<std::vector<SymRef>> Lookup::cpp_supplied(SymRef cls, std::string_view name,
                                                        RefContext context) {
    CppSupplyAsked asked{.by_depth = {},
                         .own = {},
                         .none = std::make_shared<const CppMembers>(
                             CppMembers{.members = {}, .examined = &ws_.candidates_examined})};
    const auto found = cpp_supplied(cls, name, context, 0, asked);
    return found ? std::optional(found->members) : std::nullopt;
}

/// Shared, not copied: a class every route reaches gives each the one answer.
Lookup::CppSupplied Lookup::cpp_supplied(SymRef cls, std::string_view name, RefContext context,
                                         int depth, CppSupplyAsked& asked) {
    return once(asked.by_depth, cls, depth, [&]() -> CppSupplied {
        constexpr int max_depth = 4;
        ++ws_.candidates_examined; // a class asked
        if (depth > max_depth) {
            return nullptr;
        }
        auto& own = asked.own[{cls.file, cls.def}];
        if (!own) {
            own = std::make_shared<const CppMembers>(
                CppMembers{.members = direct_members(cls, name, context, false),
                           .examined = &ws_.candidates_examined});
        }
        if (!own->members.empty()) {
            return own;
        }
        const auto& record = rec(cls.file);
        Lookup there(ws_, cls.file, record.surface(), consulted_, stems_);
        CppSupplied found = asked.none;
        for (const auto r : record.bases.find(cls.def)) {
            const auto base = there.proven_base(r);
            auto from = base && *base != cls ? cpp_supplied(*base, name, context, depth + 1, asked)
                                             : nullptr;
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

bool Lookup::cpp_field_called(SymRef cls, std::string_view name, std::span<const SymRef> found) {
    const auto& record = rec(cls.file);
    const auto& usings = record.surface().cpp->usings;
    const auto owner = [&](SymRef t) {
        const auto& facts = rec(t.file).surface();
        return cpp_untemplated(cpp_parent(facts.str(facts.defs.qualified_name[t.def])));
    };
    bool picked = false;
    for (const auto& e : ws_.cpp_names.by_name(consult(name), CppName::Kind::using_name, cls.file,
                                               record.def_qname[cls.def])) {
        if (usings.scope_kind[e.row] != extract::CppScope::type) {
            continue;
        }
        const auto base = cpp_untemplated(cpp_parent(record.surface().str(usings.path[e.row])));
        if (!std::ranges::all_of(found,
                                 [&](SymRef t) { return cpp_last(owner(t)) == cpp_last(base); })) {
            return true;
        }
        picked = true;
    }
    // A member of the class itself hides every base's field: it cannot have one too.
    const auto own = [&](SymRef t) {
        return t.file == cls.file && in_class(record.surface(), t.def) &&
               record.surface().defs.parent[t.def] == cls.def;
    };
    return !picked && !std::ranges::any_of(found, own) && cpp_field(cls, name).has_value();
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
    CppAsked<bool> asked;
    return cpp_plain_address(cls, 0, asked);
}

bool Lookup::cpp_plain_address(SymRef cls, int depth, CppAsked<bool>& asked) {
    return once(asked, cls, depth, [&] {
        constexpr int max_depth = 4;
        ++ws_.candidates_examined; // a class asked
        const auto& record = rec(cls.file);
        if (depth > max_depth ||
            !ws_.cpp_names
                 .by_name(consult("&"), CppName::Kind::hidden, cls.file, record.def_qname[cls.def])
                 .empty()) {
            return false;
        }
        const auto& facts = record.surface();
        Lookup there(ws_, cls.file, facts, consulted_, stems_);
        return std::ranges::all_of(record.bases.find(cls.def), [&](std::uint32_t r) {
            if (const auto base = there.proven_base(r)) {
                return *base != cls && cpp_plain_address(*base, depth + 1, asked);
            }
            return facts.str(facts.refs.receiver[r]) == "std" &&
                   cpp_std_at(cls.file, facts.refs.range[r].bytes.begin,
                              facts.defs.parent[cls.def]);
        });
    });
}

} // namespace ulsp::analysis::resolve
