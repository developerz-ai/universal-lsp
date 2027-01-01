#include "edit/python_names.hpp"

#include "edit/move_leads.hpp"

#include <algorithm>

namespace ulsp::edit::detail {
namespace {

bool is_in(std::string_view path, std::string_view directory) {
    return path.starts_with(directory) &&
           (path.size() == directory.size() || path[directory.size()] == '/');
}

} // namespace

PythonNames::PythonNames(const analysis::extract::FileFacts& facts, std::string_view path) {
    const auto& im = facts.imports;
    for (std::uint32_t row = 0; row < im.size(); ++row) {
        const auto spec = facts.str(im.spec[row]);
        const auto found =
            python_path(spec.starts_with('.') ? path : std::string_view{},
                        spec.starts_with('.') ? std::string(spec) : "." + std::string(spec));
        if (!found) {
            continue;
        }
        const std::string& module = *found;
        for (auto k = im.first_bound[row]; k < im.first_bound[row] + im.bound_count[row]; ++k) {
            const auto name = facts.str(im.bound_names[k]);
            const auto taken = facts.str(im.exported_names[k]);
            if (!taken.empty()) { // `from app import core as c`
                packages_.emplace_back(name, module.empty() ? std::string(taken)
                                                            : module + "/" + std::string(taken));
            } else if (const auto first = name.substr(0, name.find('.'));
                       spec == first || spec.starts_with(std::string(first) + ".")) {
                packages_.emplace_back(first, first);
                loaded_.push_back(module);
            } else { // `import app.core as c`
                packages_.emplace_back(name, module);
            }
        }
    }
}

bool PythonNames::say(std::string_view name, std::string_view module) const {
    const auto dot = name.find('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const auto called = name.substr(0, dot);
    if (std::ranges::any_of(loaded_, [&](std::string_view each) {
            return is_in(each, called) && is_in(each, module);
        })) {
        return false;
    }
    std::string path(name);
    std::ranges::replace(path, '.', '/');
    // `app.run()` is a variable's as often as not.
    const bool whole = module.find('/') != std::string_view::npos && is_in(path, module);
    return whole || std::ranges::any_of(packages_, [&](const auto& each) {
               const auto& [bound, package] = each;
               return bound == called && package != module && is_in(module, package) &&
                      is_in(package + path.substr(dot), module);
           });
}

} // namespace ulsp::edit::detail
