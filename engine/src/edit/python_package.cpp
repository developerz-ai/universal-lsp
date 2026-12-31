#include "edit/move_spelling.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::edit::detail {

bool package_gives(const Layouts& layouts, std::string_view file, std::string_view name) {
    const auto* facts = name_of(file) == "__init__.py" ? layouts.facts(file) : nullptr;
    if (facts == nullptr) {
        return false;
    }
    const auto& defs = facts->defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.parent[d] == analysis::extract::kNone && facts->str(defs.name[d]) == name) {
            return true;
        }
    }
    const auto& imports = facts->imports;
    const auto takes_the_module = [&](std::uint32_t row, std::uint32_t bound) {
        const auto called = facts->str(imports.exported_names[bound]);
        const auto from = layouts.before
                              .named({.language = "python",
                                      .importer = file,
                                      .spec = facts->str(imports.spec[row]),
                                      .taken = {},
                                      .facts = facts})
                              .files;
        return (called.empty() || called == name) &&
               std::ranges::find(from, file) != from.end(); // from the package itself
    };
    for (std::uint32_t row = 0; row < imports.size(); ++row) {
        const auto first = imports.first_bound[row];
        for (auto bound = first; bound < first + imports.bound_count[row]; ++bound) {
            if (facts->str(imports.bound_names[bound]) == name && !takes_the_module(row, bound)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace ulsp::edit::detail
