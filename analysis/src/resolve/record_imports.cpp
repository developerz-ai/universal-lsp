// What the import statements of a file bind, and which of that the file hands on.
#include "lua_modules.hpp"
#include "records.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

std::vector<std::string_view> bound_names(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    std::vector<std::string_view> bound;
    for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
        bound.push_back(facts.str(im.bound_names[im.first_bound[i] + k]));
    }
    return bound;
}

std::vector<std::string_view> python_members(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    std::vector<std::string_view> out;
    for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
        if (im.exported_names[k].length != 0) {
            out.push_back(facts.str(im.exported_names[k]));
        } else if (facts.str(im.bound_names[k]) == "*") {
            out.emplace_back("*");
        }
    }
    return out;
}

std::string_view exported_name(const FileRecord& r, std::uint32_t i, Sid bound) {
    const auto& im = r.surface().imports;
    const auto places = r.bound.find(bound);
    const auto at = std::ranges::lower_bound(places, im.first_bound[i]);
    return at != places.end() && *at < im.first_bound[i] + im.bound_count[i]
               ? r.surface().str(im.exported_names[*at])
               : std::string_view{};
}

bool takes_default(const extract::FileFacts& facts, std::uint32_t i, std::string_view exported) {
    return exported == kDefaultExport ||
           (exported.empty() && (facts.imports.conditional[i] & extract::Imports::kDefault) != 0);
}

std::uint32_t import_of(const extract::Imports& imports, std::uint32_t at) {
    // One that binds nothing starts where the next one does.
    const auto after = std::ranges::upper_bound(imports.first_bound, at);
    return static_cast<std::uint32_t>(after - imports.first_bound.begin()) - 1;
}

bool exports_import(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    if (im.reexport[i] != 0 || returns_import(facts, i)) {
        return true;
    }
    if (facts.language != "python" || im.bound_count[i] == 0) {
        return false;
    }
    const auto k = im.first_bound[i];
    return im.bound_visible[k].empty() &&
           (im.exported_names[k].length != 0 || facts.str(im.bound_names[k]) == "*");
}

bool exports_all(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    return im.bound_count[i] == 0 || returns_import(facts, i) ||
           (facts.language == "python" && facts.str(im.bound_names[im.first_bound[i]]) == "*");
}

std::vector<ImportBinding> import_bindings(const extract::FileFacts& facts) {
    std::vector<ImportBinding> out;
    FlatMap<std::string_view, std::uint32_t> above;
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto first = facts.imports.first_bound[i];
        for (std::uint32_t k = 0; k < facts.imports.bound_count[i]; ++k) {
            const auto b = facts.str(facts.imports.bound_names[first + k]);
            out.emplace_back(b, facts.str(facts.imports.spec[i]),
                             facts.str(facts.imports.exported_names[first + k]),
                             facts.imports.bound_visible[first + k].empty(), above[b]++);
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace ulsp::analysis::resolve
