// The open members that a type rests on (Doubts::rests), named for the resolver; and the names
// that an import shares with another value.
#include "analysis/types/infer.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ulsp::analysis::types {

std::uint64_t FileTypes::rests(TermId type, int depth) const {
    constexpr int kDeepest = 8; // longer than any foreign path (Solver::foreign)
    const auto& marks = solver_.doubts().rests;
    std::uint64_t on = 0;
    if (const Term& term = store_.term(type); term.kind == TermKind::var && !marks.empty()) {
        on = marks[term.name];
        type = store_.shallow_const(type);
    }
    // `repo` of `self.far.repo`, `Api` of `Api | None`.
    if (const auto kind = store_.term(type).kind;
        depth < kDeepest && (kind == TermKind::foreign || kind == TermKind::union_)) {
        for (const auto part : store_.args(type)) {
            on |= rests(part, depth + 1);
        }
    }
    return on;
}

std::string FileTypes::rests_on(TermId type) const {
    const auto on = exhausted() ? 0 : rests(type, 0);
    const auto& members = solver_.doubts().members;
    std::vector<std::string> names;
    for (std::size_t i = 0; on != 0 && i < members.size(); ++i) {
        const auto& m = members[i];
        if ((on >> (i % 64U) & 1U) != 0) {
            std::string klass;
            if (m.klass != kNoId) {
                // A class in a function or another class: by its own name.
                const auto sym = solver_.is_self(m.klass) ? solver_.real(m.klass) : m.klass;
                klass = store_.is_scoped(sym) ? store_.display_name(sym) : path_name(sym);
                klass = klass.empty() ? "?" : klass;
            }
            names.push_back(klass + "." + std::string(store_.name(m.name)));
        }
    }
    std::ranges::sort(names);
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i == 0 || names[i] != names[i - 1]) {
            out += (out.empty() ? "" : ",") + names[i];
        }
    }
    return out;
}

Beside FileTypes::beside_import(std::string_view path, std::string_view name,
                                std::size_t given) const {
    const auto dot = path.find('.');
    const auto rest = dot == std::string_view::npos ? name : path.substr(dot + 1);
    const auto member = rest.substr(0, rest.find('.'));
    const auto& all = solver_.doubts().beside_import;
    const auto beside = std::ranges::find_if(
        all, [&](const auto& each) { return store_.name(each.first) == path.substr(0, dot); });
    if (beside == all.end()) {
        return Beside::nothing;
    }
    const auto& values = beside->second;
    if (!std::ranges::all_of(values, [&](TermId value) { return solver_.lacks(value, member); })) {
        return Beside::may_have;
    }
    return values.size() == given ? Beside::lacks : Beside::nothing;
}

} // namespace ulsp::analysis::types
