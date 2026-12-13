// Which functions of one name a C++ call can mean: those whose parameter list
// takes as many arguments as the call passes.
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::CppArity;
using extract::DefKind;

struct Takes {
    std::uint8_t least;
    std::uint8_t most;
};

/// Empty when the file's syntax does not say.
std::optional<Takes> takes(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& arity = facts.cpp->arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    return Takes{arity.least[row], arity.most[row]};
}

bool fits(Takes t, std::uint8_t passed) {
    return t.least <= passed && (passed <= t.most || t.most == extract::kAnyArity);
}

/// `a` and `b`, of one qualified name, can be one function declared twice: as
/// many parameters, or unknown.
bool same_parameters(const Workspace& ws, SymRef a, SymRef b) {
    const auto left = takes(ws.records[a.file].surface(), a.def);
    const auto right = takes(ws.records[b.file].surface(), b.def);
    return !left || !right || left->most == right->most;
}

} // namespace

bool Lookup::takes_arguments(SymRef target) const {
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
    // `void f(int a, int b) {}`: the default for `b` is in the declaration,
    // looked for by name alone, as a syntax error may have put it in another scope.
    // A declaration whose count is unknown may have one.
    const auto& record = rec(target.file);
    return std::ranges::any_of(
        ws_.names.by_name(record.def_name[target.def]), [&](const NameEntry& e) {
            const auto declared = takes(rec(e.ref.file).surface(), e.ref.def);
            if (!declared) {
                return e.family == record.family &&
                       rec(e.ref.file).def_qname[e.ref.def] == record.def_qname[target.def];
            }
            return e.family == record.family && declared->most == own->most &&
                   fits(*declared, *passed_);
        });
}

void Lookup::keep_viable(std::vector<SymRef>& targets) const {
    if (passed_ && std::ranges::any_of(targets, [&](SymRef t) { return takes_arguments(t); })) {
        std::erase_if(targets, [&](SymRef t) { return !takes_arguments(t); });
    }
}

bool Lookup::base_may_have(SymRef cls, Sid name, int depth) {
    constexpr int max_bases = 4;
    const auto& record = rec(cls.file);
    const auto bases = record.bases.find(cls.def);
    if (bases.empty() || depth > max_bases) {
        return false;
    }
    Lookup there(ws_, cls.file, record.surface(), consulted_, stems_);
    return std::ranges::any_of(bases, [&](std::uint32_t ref) {
        if (const auto base = there.proven_base(ref)) {
            return *base != cls && base_may_have(*base, name, depth + 1);
        }
        const auto& refs = record.surface().refs;
        const auto spelled = record.surface().str(refs.name[ref]);
        consult(spelled);
        return std::ranges::any_of(ws_.names.by_name(name), [&](const NameEntry& e) {
            const auto& facts = rec(e.ref.file).surface();
            const auto owner = facts.defs.parent[e.ref.def];
            return e.family == record.family && owner != extract::kNone &&
                   facts.defs.kind[owner] != DefKind::module &&
                   facts.str(facts.defs.name[owner]) == spelled;
        });
    });
}

/// A header's declaration and this file's definition are one entity, and the
/// definition is the one to land on. A header that declares more functions of
/// that name and parameter count than this file has shows overloads: they stay.
/// With no parameter there is nothing to overload, only to declare again.
void CppLookup::prefer_own(std::vector<SymRef>& targets) const {
    if (targets.size() < 2) {
        return;
    }
    const auto same = [&](SymRef a, SymRef b) {
        return rec(a.file).def_qname[a.def] == rec(b.file).def_qname[b.def] &&
               same_parameters(ws_, a, b);
    };
    const auto all = targets;
    std::erase_if(targets, [&](SymRef t) {
        const auto in = [&](FileId file) {
            return std::ranges::count_if(
                all, [&](SymRef other) { return other.file == file && same(other, t); });
        };
        const auto count = takes(rec(t.file).surface(), t.def);
        const bool one = count && count->most == 0;
        return t.file != root_ && (one ? in(root_) > 0 : in(root_) >= in(t.file));
    });
}

} // namespace ulsp::analysis::resolve
