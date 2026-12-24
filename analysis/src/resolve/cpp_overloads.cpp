// Which functions of one name a C++ call can mean: those whose parameter list
// takes as many arguments as the call passes.
#include "cpp_lookup.hpp"
#include "lookup.hpp"
#include "overrides.hpp"

#include <algorithm>
#include <map>
#include <tuple>

namespace ulsp::analysis::resolve {
namespace {

using extract::CppArity;
using extract::DefKind;

struct Takes {
    std::uint8_t least;
    std::uint8_t most;
    std::uint32_t parameters;
};

/// Empty when the file's syntax does not say.
std::optional<Takes> takes(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& arity = facts.cpp->arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    return Takes{arity.least[row], arity.most[row], arity.parameters[row]};
}

bool fits(Takes t, std::uint8_t passed) {
    return t.least <= passed && (passed <= t.most || t.most == extract::kAnyArity);
}

} // namespace

Tri cpp_same_parameters(const extract::FileFacts& own, std::uint32_t def,
                        const extract::FileFacts& base, std::uint32_t overridden) {
    const auto mine = takes(own, def);
    const auto its = takes(base, overridden);
    if (!mine || !its || mine->parameters == extract::kUnknownParameters ||
        its->parameters == extract::kUnknownParameters) {
        return Tri::maybe;
    }
    if (mine->parameters == its->parameters) {
        return Tri::yes;
    }
    // `const std::string&` may be `Name const&`; with no parameters only a `const` differs.
    return mine->most != its->most || mine->most == 0 ? Tri::no : Tri::maybe;
}

bool Lookup::takes_arguments(SymRef target) {
    if (!passed_) {
        return true;
    }
    const auto own = takes(rec(target.file).surface(), target.def);
    if (!own || fits(*own, *passed_)) {
        return true;
    }
    if (*passed_ >= own->least) {
        return false;
    }
    // `void f(int a, int b) {}`: the default for `b` is in a declaration of the
    // same function this file reads. A syntax error may have put that one in
    // another scope; one whose count is unknown may have the default.
    const auto& record = rec(target.file);
    const auto name = record.def_qname[target.def];
    return std::ranges::any_of(
        ws_.names.by_name(record.def_name[target.def]), [&](const NameEntry& e) {
            ws_.candidates_examined.step(); // of every overload, for every one
            const auto& there = rec(e.ref.file);
            const bool same_name = there.def_qname[e.ref.def] == name;
            if (e.family != record.family || !(same_name || there.surface().syntax_errors)) {
                return false;
            }
            const auto declared = takes(there.surface(), e.ref.def);
            const bool unknown = !declared || declared->parameters == extract::kUnknownParameters;
            const bool gives =
                unknown ? same_name && (!declared || fits(*declared, *passed_))
                        : declared->parameters == own->parameters && fits(*declared, *passed_);
            // A class shows the members its bodies name before their place.
            return gives &&
                   (in_class(there.surface(), e.ref.def) ||
                    (e.ref.file == target.file && e.ref.file != file_) ||
                    cpp().visible(e.ref.file, there.surface().defs.name_range[e.ref.def].bytes.end,
                                  at_));
        });
}

void Lookup::keep_viable(std::vector<SymRef>& targets) {
    if (passed_ && std::ranges::any_of(targets, [&](SymRef t) { return takes_arguments(t); })) {
        std::erase_if(targets, [&](SymRef t) { return !takes_arguments(t); });
    }
}

std::vector<SymRef> Lookup::cpp_independent(SymRef cls, std::string_view name,
                                            extract::RefContext context,
                                            std::vector<SymRef> found) {
    const auto& record = rec(cls.file);
    const auto guarded = [&](BaseRow at) { return record.base(at).guarded; };
    const auto bases = record.bases.find(cls.def);
    if (found.empty() || std::ranges::none_of(bases, guarded) ||
        found == direct_members(cls, name, context, false)) {
        return found;
    }
    found.clear();
    Lookup there(ws_, cls.file, record.surface(), consulted_, stems_);
    for (const auto ref : bases) {
        const auto base = guarded(ref) ? std::nullopt : there.proven_base(ref);
        if (base && *base != cls && found.empty()) {
            found = member_of(*base, name, context, 1);
        }
    }
    return found;
}

bool Lookup::base_may_have(SymRef cls, Sid name, bool bare) {
    Asked<bool> asked;
    return base_may_have(cls, name, bare, asked);
}

bool Lookup::base_may_have(SymRef cls, Sid name, bool bare, Asked<bool>& asked) {
    const auto& record = rec(cls.file);
    const auto bases = record.bases.find(cls.def);
    if (bases.empty()) {
        return false;
    }
    return once(asked, cls, false, [&] {
        const OpenClass open(ws_.classes_open);
        if (open.too_deep()) {
            return true; // not asked: it may
        }
        Lookup there(ws_, cls.file, record.surface(), consulted_, stems_);
        return std::ranges::any_of(bases, [&](BaseRow ref) {
            ws_.candidates_examined.step();
            const auto written = record.base(ref);
            if (bare && written.guarded) {
                return false;
            }
            if (const auto base = there.proven_base(ref)) {
                return *base != cls && base_may_have(*base, name, false, asked);
            }
            const auto spelled = written.name;
            consult(spelled);
            return std::ranges::any_of(ws_.names.by_name(name), [&](const NameEntry& e) {
                ws_.candidates_examined.step();
                const auto& facts = rec(e.ref.file).surface();
                const auto owner = facts.defs.parent[e.ref.def];
                return e.family == record.family && owner != extract::kNone &&
                       facts.defs.kind[owner] != DefKind::module &&
                       facts.str(facts.defs.name[owner]) == spelled;
            });
        });
    });
}

std::optional<bool> CppLookup::same_function(SymRef a, SymRef b) const {
    ws_.candidates_examined.step(); // asked of every two
    if (rec(a.file).def_qname[a.def] != rec(b.file).def_qname[b.def]) {
        return false;
    }
    const auto left = takes(rec(a.file).surface(), a.def);
    const auto right = takes(rec(b.file).surface(), b.def);
    if (!left || !right || left->parameters == extract::kUnknownParameters ||
        right->parameters == extract::kUnknownParameters) {
        return std::nullopt;
    }
    return left->parameters == right->parameters;
}

void CppLookup::add_definitions(CppFound& found) const {
    const auto shown = found.targets;
    for (const auto target : shown) {
        const auto& record = rec(target.file);
        const auto& defs = record.surface().defs;
        if (target.file == root_ || !record.header || !extract::callable(defs.kind[target.def]) ||
            defs.visibility[target.def] == extract::Visibility::file) {
            continue;
        }
        for (const auto& e : ws_.names.by_qname(record.def_qname[target.def])) {
            if (e.family == record.family && e.global && !e.file_local &&
                extract::callable(e.kind) && !rec(e.ref.file).header &&
                !unit_->tu.first(e.ref.file, 0) && same_function(target, e.ref).value_or(true)) {
                found.targets.push_back(e.ref);
            }
        }
    }
}

/// A header's declaration and this file's definition are one entity, and the
/// definition is the one to land on. A header that declares more functions of
/// that name and those parameters than this file has shows overloads (by
/// their template's head): they stay. With no parameter there is nothing to
/// overload, only to declare again.
std::vector<SymRef> CppLookup::in_some_namespace(std::string_view name, const From& at) const {
    std::vector<SymRef> out;
    const auto all = ws_.names.by_name(ws_.strings.intern(name));
    if (all.size() > std::size_t{4} * kCandidateCap) {
        return out;
    }
    for (const auto& e : all) {
        ++ws_.candidates_examined;
        const auto& facts = rec(e.ref.file).surface();
        if (e.family == rec(root_).family && extract::callable(e.kind) &&
            resolve::in_namespace(facts, e.ref.def) && lookup_.takes_arguments(e.ref) &&
            shown(e.ref.file, facts.defs.name_range[e.ref.def].bytes.end, at)) {
            out.push_back(e.ref);
        }
    }
    return out;
}

void CppLookup::prefer_own(std::vector<SymRef>& targets) const {
    const auto own = [&](SymRef t) { return t.file == root_; };
    if (targets.size() < 2 || std::ranges::none_of(targets, own)) {
        return;
    }
    // Other kinds of name are never overloaded; a function with unknown
    // parameters is the same as no other.
    using Declared = std::tuple<FileId, Sid, std::uint32_t>;
    std::map<Declared, std::size_t> declared;
    const auto key = [&](FileId file, SymRef t) -> std::optional<Declared> {
        const auto& record = rec(t.file);
        const auto taken = takes(record.surface(), t.def);
        const bool known = taken && taken->parameters != extract::kUnknownParameters;
        if (!known && extract::callable(record.surface().defs.kind[t.def])) {
            return std::nullopt;
        }
        return Declared{file, record.def_qname[t.def], taken ? taken->parameters : 0};
    };
    for (const auto t : targets) {
        if (const auto mine = key(t.file, t)) {
            ++declared[*mine];
        }
    }
    std::erase_if(targets, [&](SymRef t) {
        const auto there = key(t.file, t);
        if (own(t) || !there) {
            return false;
        }
        const auto here = declared.find(*key(root_, t));
        const auto taken = takes(rec(t.file).surface(), t.def);
        return here != declared.end() &&
               ((taken && taken->most == 0) || here->second >= declared.at(*there));
    });
}

} // namespace ulsp::analysis::resolve
