#include "edit/move_spelling.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>

namespace ulsp::edit::detail {

bool package_gives(const Layouts& layouts, std::string_view file, std::string_view name,
                   std::string_view module) {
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
        const auto spec = facts->str(imports.spec[row]);
        const auto leads_to = [&](std::span<const std::string_view> taken, std::string_view where) {
            const auto files = layouts.before
                                   .named({.language = "python",
                                           .importer = file,
                                           .spec = spec,
                                           .taken = taken,
                                           .facts = facts})
                                   .files;
            return std::ranges::find(files, where) != files.end();
        };
        if ((called.empty() || called == name) && leads_to({}, file)) { // from the package itself
            return true;
        }
        if (module.empty()) {
            return false;
        }
        if (called.empty()) { // `import app.core.till as till`, but `import till.lamp` is a package
            return leads_to({}, module) && !spec.starts_with(std::string(name) + ".");
        }
        // `from .core import till`. Of `from .core.till import till` it is a name in the module.
        return leads_to(std::span(&called, 1), module) && !leads_to({}, module);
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
