#include "analysis/resolve/accessors.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::size_t kPrefix = 3; // `get`, `set`

bool lower(char c) {
    return c >= 'a' && c <= 'z';
}

/// `isOpen`, and not `island`.
bool asks(std::string_view name) {
    return name.starts_with("is") && name.size() > 2 && !lower(name[2]);
}

/// `name` with its first `count` letters as capitals.
std::string raised(std::string_view name, std::size_t count) {
    std::string out(name);
    for (std::size_t i = 0; i < count && i < out.size(); ++i) {
        out[i] = lower(out[i]) ? static_cast<char>(out[i] - 'a' + 'A') : out[i];
    }
    return out;
}

/// `prefix` and the property: `Url` and `URL` for `url`, `HtmlPage` and `HTMLPage`.
std::vector<std::string> behind(std::string_view prefix, std::string_view property) {
    const auto run = std::ranges::find_if_not(property, lower) - property.begin();
    std::vector<std::string> out{std::string(prefix) + raised(property, 1)};
    if (run > 1) {
        out.push_back(std::string(prefix) + raised(property, static_cast<std::size_t>(run)));
    }
    return out;
}

} // namespace

std::vector<std::string> properties_of(std::string_view method) {
    if (asks(method)) {
        return {std::string(method)};
    }
    const bool writes = names_setter(method);
    if ((!writes && !method.starts_with("get")) || method.size() == kPrefix ||
        lower(method[kPrefix])) {
        return {};
    }
    const auto rest = method.substr(kPrefix);
    std::string first(rest);
    first.front() = first.front() >= 'A' && first.front() <= 'Z'
                        ? static_cast<char>(first.front() - 'A' + 'a')
                        : first.front();
    std::vector<std::string> out{first};
    if (first != rest) {
        out.emplace_back(rest);
    }
    if (writes) {
        out.push_back("is" + std::string(rest));
    }
    return out;
}

std::vector<std::string> getters_of(std::string_view name) {
    auto out = name.empty() ? std::vector<std::string>{} : behind("get", name);
    if (asks(name)) {
        out.emplace_back(name);
    }
    return out;
}

std::vector<std::string> setters_of(std::string_view name) {
    auto out = name.empty() ? std::vector<std::string>{} : behind("set", name);
    if (asks(name)) {
        out.push_back("set" + std::string(name.substr(2)));
    }
    return out;
}

bool accessor_of(std::string_view method, std::string_view property) {
    const auto one_of = [&](const std::vector<std::string>& names, std::string_view name) {
        return std::ranges::find(names, name) != names.end();
    };
    return one_of(properties_of(method), property) || one_of(getters_of(property), method) ||
           one_of(setters_of(property), method);
}

} // namespace ulsp::analysis::resolve
