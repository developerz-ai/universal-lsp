#include "python_uses.hpp"

#include "lookup.hpp"
#include "quoted_programs.hpp"

#include <algorithm>
#include <optional>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

bool PythonUses::of_instances(SymRef member) const {
    const auto& there = in_.rec(member.file);
    return there.language == "python" &&
           (there.surface().defs.modifiers[member.def] & extract::modifier::handed) != 0;
}

bool PythonUses::declared(std::span<const SymRef> found) const {
    return std::ranges::any_of(found, [&](SymRef member) { return !assigned(member); });
}

bool PythonUses::assigned(SymRef member) const {
    const auto& defs = in_.rec(member.file).surface().defs;
    const auto cls = defs.parent[member.def];
    const auto at = defs.name_range[member.def].bytes.begin;
    // In document order: the method it is written in is the last of the class before it.
    for (auto next = member.def; next > 0 && next - 1 != cls; --next) {
        const auto d = next - 1;
        if (defs.parent[d] == cls && extract::callable(defs.kind[d])) {
            return at < defs.range[d].bytes.end;
        }
    }
    return false;
}

Outcome PythonUses::value(std::uint32_t ref) {
    const auto& refs = in_.facts_.refs;
    const auto context = refs.context[ref];
    if (context != RefContext::type && context != RefContext::inherit) {
        return {};
    }
    const auto name = in_.facts_.str(refs.name[ref]);
    const auto receiver = in_.facts_.str(refs.receiver[ref]);
    const auto enclosing = scope_of(in_.facts_, ref);
    in_.at_ = refs.range[ref].bytes.begin;
    auto o = receiver.empty() ? in_.by_name(name, RefContext::read, enclosing)
                              : in_.member(receiver, false, name, RefContext::read, enclosing, {});
    const auto variable = [&](SymRef target) {
        if (target.def == extract::kNone) {
            return false;
        }
        const auto kind = in_.rec(target.file).surface().defs.kind[target.def];
        return kind == DefKind::variable || kind == DefKind::constant;
    };
    return o.certain() && o.provenance == graph::Provenance::resolved && variable(o.targets.front())
               ? o
               : Outcome{};
}

std::optional<SymRef> PythonUses::constructor(SymRef cls, std::string_view keyword) {
    constexpr std::string_view init = "__init__";
    in_.consult(init);
    const auto found = in_.find_member(cls, init, RefContext::call, 0);
    if (!found || found->size() != 1) {
        return std::nullopt;
    }
    const auto made = found->front();
    const SymRef owner{made.file, in_.rec(made.file).surface().defs.parent[made.def]};
    const auto fields = in_.direct_members(cls, keyword, RefContext::write, false);
    const bool generated =
        owner != cls && std::ranges::any_of(fields, [&](SymRef f) { return !of_instances(f); });
    return generated ? std::nullopt : std::optional(made);
}

} // namespace ulsp::analysis::resolve
