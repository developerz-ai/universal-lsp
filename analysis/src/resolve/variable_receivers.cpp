// A receiver spelled like a class that may be a variable instead. Java reads
// `Repo.create()` as the class's static method only when no variable named
// `Repo` is in scope (JLS 6.5.2); in Kotlin a property of an implicit receiver
// comes before an imported or same-package class. A field the class inherits,
// or one a Java static import brings in, wins over the class: never certain.
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;

bool a_value(DefKind kind) {
    return kind == DefKind::field || kind == DefKind::constant || kind == DefKind::variable;
}

} // namespace

bool Lookup::variable_named(std::string_view text, std::uint32_t enclosing) {
    const bool java = self_.language == "java";
    if (!java && self_.language != "kotlin") {
        return false;
    }
    const auto name = consult(text);
    // This file's own local, parameter or field: its binding decides elsewhere.
    if (facts_.binding_at(bindings_around(name, enclosing), enclosing, at_).row) {
        return false;
    }
    const auto values = [&](std::span<const SymRef> found) {
        return std::ranges::any_of(
            found, [&](SymRef m) { return a_value(rec(m.file).surface().defs.kind[m.def]); });
    };
    if (java) {
        // `import static shop.Holder.Repo;`: a field, or a nested class: not this one.
        std::vector<std::uint32_t> held;
        for (const auto row : imports_in_view(name, enclosing, held)) {
            if (self_.surface().str(self_.surface().imports.spec[row]).starts_with("static ")) {
                return true;
            }
        }
        // `import static shop.Holder.*;` of an indexed class with a field of the name.
        for (const auto row : self_.wildcard_imports) {
            const auto& imp = self_.imports[row];
            const auto spec = self_.surface().str(self_.surface().imports.spec[row]);
            if (spec.starts_with("static ") && !imp.external &&
                values(java_static_members(imp.targets, imp.original, text, RefContext::read))) {
                return true;
            }
        }
    }
    // A field of a class around the name, its own or inherited from an indexed base.
    const auto& defs = facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        const auto kind = defs.kind[p];
        if (kind != DefKind::class_ && kind != DefKind::interface && kind != DefKind::type) {
            continue;
        }
        if (const auto found = find_member({file_, p}, text, RefContext::read, 0);
            found && values(*found)) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::resolve
