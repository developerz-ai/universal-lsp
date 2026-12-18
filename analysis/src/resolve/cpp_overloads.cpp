// Which functions of one name a C++ call can mean: those whose parameter list
// takes as many arguments as the call passes.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "file_record.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <map>
#include <tuple>

namespace ulsp::analysis::resolve {
bool CppLookup::cpp_undeducible_template(SymRef candidate) {
    const auto& facts = rec(candidate.file).surface();
    const auto def = candidate.def;
    const auto& cpp = *facts.cpp;
    const auto it = std::ranges::lower_bound(cpp.template_definition, def);
    if (it == cpp.template_definition.end() || *it != def)
        return false;
    const auto arity = std::ranges::lower_bound(cpp.arity.function, def);
    if (arity == cpp.arity.function.end() || *arity != def)
        return false;
    const auto arity_row = static_cast<std::size_t>(arity - cpp.arity.function.begin());
    if (cpp.arity.parameters[arity_row] == extract::kUnknownParameters ||
        std::ranges::count(cpp.parameter_owner, def) != cpp.arity.most[arity_row])
        return false;
    const auto row = static_cast<std::size_t>(it - cpp.template_definition.begin());
    const auto kinds = facts.str(cpp.template_kinds[row]);
    for (std::size_t p = 0; p < kinds.size(); ++p) {
        if (kinds[p] != 't')
            continue;
        bool defaulted = false;
        for (std::size_t i = 0; i < cpp.template_default_owner.size(); ++i)
            defaulted |=
                cpp.template_default_owner[i] == row && cpp.template_default_parameter[i] == p;
        if (defaulted)
            continue;
        std::string_view name;
        for (std::size_t i = 0; i < cpp.template_parameter_owner.size(); ++i)
            if (cpp.template_parameter_owner[i] == row && cpp.template_parameter_index[i] == p)
                name = facts.str(cpp.template_parameter_name[i]);
        if (name.empty())
            continue;
        bool seen = false;
        for (std::size_t i = 0; i < cpp.parameter_owner.size(); ++i) {
            if (cpp.parameter_owner[i] != def)
                continue;
            const auto text = facts.str(cpp.parameter_type[i]);
            if (text.empty())
                return false;
            const auto names = cpp_names_in(text);
            seen |= std::ranges::find(names, name) != names.end();
        }
        if (!seen)
            return true;
    }
    return false;
}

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
    if (!passed_ || targets.size() != 2) {
        return;
    }
    const auto& calls = *facts_.cpp;
    const auto ref = std::ranges::lower_bound(facts_.refs.range, at_, {},
                                              [](const auto& r) { return r.bytes.begin; });
    if (ref == facts_.refs.range.end() || ref->bytes.begin != at_) {
        return;
    }
    const auto call = static_cast<std::uint32_t>(ref - facts_.refs.range.begin());
    const auto args = std::ranges::equal_range(calls.argument_call, call);
    if (static_cast<std::size_t>(args.end() - args.begin()) != *passed_) {
        return;
    }
    const auto parameters = [&](SymRef target) {
        const auto& facts = rec(target.file).surface();
        const auto& cpp = *facts.cpp;
        std::vector<std::string_view> out;
        if (std::ranges::binary_search(cpp.template_definition, target.def)) {
            return out;
        }
        for (std::size_t i = 0; i < cpp.parameter_owner.size(); ++i) {
            if (cpp.parameter_owner[i] == target.def) {
                out.push_back(facts.str(cpp.parameter_type[i]));
            }
        }
        return out;
    };
    const auto left = parameters(targets[0]);
    const auto right = parameters(targets[1]);
    if (left.size() != *passed_ || right.size() != left.size()) {
        return;
    }
    int winner = -1;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i] == right[i]) {
            continue;
        }
        const auto arg =
            facts_.str(calls.argument_type[static_cast<std::size_t>(args.begin() -
                                                                    calls.argument_call.begin()) +
                                           i]);
        const int better = arg == "@int" && left[i] == "int " && right[i] == "double "   ? 0
                           : arg == "@int" && right[i] == "int " && left[i] == "double " ? 1
                                                                                         : -1;
        if (better < 0 || (winner >= 0 && winner != better)) {
            return;
        }
        winner = better;
    }
    if (winner >= 0) {
        targets.erase(targets.begin() + (winner == 0 ? 1 : 0));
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

std::optional<bool> CppLookup::same_function(SymRef a, SymRef b) const {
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
        const auto function = [](DefKind kind) {
            return kind == DefKind::function || kind == DefKind::method;
        };
        const auto& defs = record.surface().defs;
        if (target.file == root_ || !record.header || !function(defs.kind[target.def]) ||
            defs.visibility[target.def] == extract::Visibility::file) {
            continue;
        }
        for (const auto& e : ws_.names.by_qname(record.def_qname[target.def])) {
            if (e.family == record.family && e.global && !e.file_local && function(e.kind) &&
                !rec(e.ref.file).header && !unit_->tu.first(e.ref.file, 0) &&
                same_function(target, e.ref).value_or(true)) {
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
        const auto kind = record.surface().defs.kind[t.def];
        const bool known = taken && taken->parameters != extract::kUnknownParameters;
        if (!known && (kind == DefKind::function || kind == DefKind::method)) {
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
