// Rust names: the items of an `impl` or a trait belong to the type and are
// reached through a path, and a `use` inside a function is that function's own.
#include "lookup.hpp"
#include "records.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;

bool rust_associated(const FileRecord& r, std::uint32_t def) {
    if (r.language != "rust") {
        return false;
    }
    const auto& facts = r.surface();
    const auto parent = facts.defs.parent[def];
    if (parent == kNone) { // an `impl` is no definition: its type is the qualifier
        return facts.str(facts.defs.qualified_name[def]) != facts.str(facts.defs.name[def]);
    }
    const auto name = facts.str(facts.defs.qualified_name[def]);
    return facts.defs.kind[parent] == DefKind::interface ||
           name.substr(0, name.rfind(r.sep)) != facts.str(facts.defs.qualified_name[parent]);
}

std::span<const std::uint32_t> Lookup::imports_in_view(Sid name, std::uint32_t enclosing,
                                                       std::vector<std::uint32_t>& out) const {
    const auto rows = self_.imports_by_name.find(name);
    if (self_.language != "rust" || rows.empty()) {
        return rows;
    }
    out.assign(rows.begin(), rows.end());
    const auto in = [&](std::uint32_t scope) {
        return [&, scope](std::uint32_t row) { return self_.import_scopes[row] == scope; };
    };
    auto scope = enclosing;
    while (scope != kNone && std::ranges::none_of(out, in(scope))) {
        scope = facts_.defs.parent[scope];
    }
    std::erase_if(out, [&](std::uint32_t row) { return self_.import_scopes[row] != scope; });
    return out;
}

Outcome Lookup::rust_own_type(std::string_view receiver, Outcome found) const {
    if (self_.language != "rust" || !found.found()) {
        return found;
    }
    const auto name = ws_.strings.find(receiver);
    const auto defines = [&](FileId file) {
        const auto& r = rec(file);
        return name && std::ranges::any_of(r.by_name.find(*name), [&](std::uint32_t row) {
                   return accepts(extract::RefContext::type, r.surface().defs.kind[row]) &&
                          !rust_associated(r, row);
               });
    };
    if (!defines(file_) || std::erase_if(found.targets, [&](SymRef target) {
                               return target.file != file_ && defines(target.file);
                           }) == 0) {
        return found;
    }
    return Outcome::of(std::move(found.targets), found.provenance);
}

Outcome Lookup::rust_use(Sid name, std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    const auto items = self_.by_name.find(name);
    const auto uses = self_.imports_by_name.find(name);
    for (auto scope = uses.empty() ? kNone : enclosing; scope != kNone;
         scope = defs.parent[scope]) {
        if (std::ranges::any_of(items,
                                [&](std::uint32_t item) { return defs.parent[item] == scope; })) {
            break;
        }
        const auto kind = defs.kind[scope];
        if ((kind == DefKind::function || kind == DefKind::method) &&
            std::ranges::any_of(
                uses, [&](std::uint32_t use) { return self_.import_scopes[use] == scope; })) {
            return imported(name, text, context, enclosing);
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
