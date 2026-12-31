#include "python_scopes.hpp"

#include "analysis/extract/python_names.hpp"

#include <algorithm>
#include <iterator>

namespace ulsp::analysis::resolve {

bool python_past_class(Workspace& ws, const FileRecord& r, std::uint32_t at,
                       std::uint32_t enclosing) {
    const auto name = at == extract::kNone ? std::nullopt : ws.strings.find(extract::kInClassBody);
    if (!name) {
        return false;
    }
    const auto rows = r.module_words->find(*name);
    if (rows.empty()) {
        return false;
    }
    const auto& facts = r.surface();
    const auto def = extract::read_in(facts, at, enclosing);
    if (def == extract::kNone || !extract::names_type(facts.defs.kind[def])) {
        return false; // most code is a function's, which sees no class's names anyway
    }
    const auto begin = [&](std::uint32_t k) { return facts.literals.range[k].bytes.begin; };
    const auto after = std::ranges::upper_bound(rows, at, {}, begin);
    return after != rows.begin() && at < facts.literals.range[*std::prev(after)].bytes.end;
}

bool python_unbound_yet(const FileRecord& r, std::uint32_t def, std::uint32_t at,
                        extract::RefContext context) {
    const auto& defs = r.surface().defs;
    const auto cls = defs.parent[def];
    if (context == extract::RefContext::type || cls == extract::kNone ||
        !extract::names_type(defs.kind[cls]) || at >= defs.range[def].bytes.end) {
        return false;
    }
    // `@size.setter` above the second `def size` reads the first: they are one property.
    return std::ranges::none_of(r.by_name.find(r.def_name[def]), [&](std::uint32_t other) {
        return defs.parent[other] == cls && defs.range[other].bytes.end <= at;
    });
}

} // namespace ulsp::analysis::resolve
