#include "index/spec_fit.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ulsp::indexer {
namespace {

/// A path segment a module's name leaves out: `src/store/mod.rs` is `store`.
bool unnamed(std::string_view segment) {
    constexpr std::array<std::string_view, 10> names{
        "src", "lib", "main", "java", "kotlin", "python", "__init__", "index", "mod", "scala"};
    return std::ranges::find(names, segment) != names.end();
}

bool same_segment(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        return (x == '-' ? '_' : x) == (y == '-' ? '_' : y); // my-crate is my_crate
    });
}

/// How well `qualifiers` name the module of the file at `path`.
enum class Module : std::uint8_t {
    other,
    directory, // Go's and Java's package: the file's own name is not among them
    file,
};

Module module_named(const Segments& qualifiers, std::string_view path) {
    const auto slash = path.rfind('/');
    const auto dot = path.rfind('.');
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash + 1)) {
        path = path.substr(0, dot);
    }
    const Segments parts = split(path, '/');
    Module found = Module::file;
    std::size_t left = parts.size();
    for (auto want = qualifiers.rbegin(); want != qualifiers.rend(); ++want) {
        while (left != 0 && !same_segment(parts[left - 1], *want)) {
            if (!unnamed(parts[left - 1])) {
                if (left != parts.size()) {
                    return Module::other;
                }
                found = Module::directory;
            }
            --left;
        }
        if (left == 0) {
            return Module::other;
        }
        --left;
    }
    return found;
}

} // namespace

std::string dotted(std::string_view spec) {
    std::string out;
    for (std::size_t i = 0; i < spec.size(); ++i) {
        if (spec.substr(i, 2) == "::") {
            out += '.';
            ++i;
        } else if ((spec[i] == '#' && i != 0) || spec[i] == '\\') {
            out += '.';
        } else {
            out += spec[i];
        }
    }
    return out;
}

Segments split(std::string_view text, char separator) {
    Segments out;
    while (!text.empty()) {
        const auto at = text.find(separator);
        if (at != 0) {
            out.emplace_back(text.substr(0, at));
        }
        text.remove_prefix(at == std::string_view::npos ? text.size() : at + 1);
    }
    return out;
}

Fit fit(const Segments& spec, const Segments& name, std::string_view path) {
    const std::size_t shared = std::min(spec.size(), name.size());
    if (!std::equal(spec.end() - static_cast<std::ptrdiff_t>(shared), spec.end(),
                    name.end() - static_cast<std::ptrdiff_t>(shared))) {
        return Fit::none;
    }
    if (spec.size() <= name.size()) {
        return spec.size() == name.size() ? Fit::respelled : Fit::suffix;
    }
    Segments qualifiers(spec.begin(), spec.end() - static_cast<std::ptrdiff_t>(shared));
    // Rust names the module it stands in without its name.
    while (!qualifiers.empty() &&
           (qualifiers[0] == "crate" || qualifiers[0] == "self" || qualifiers[0] == "super")) {
        qualifiers.erase(qualifiers.begin());
    }
    switch (module_named(qualifiers, path)) {
    case Module::file:
        return Fit::module;
    case Module::directory:
        return Fit::directory;
    case Module::other:
        break;
    }
    return Fit::none;
}

} // namespace ulsp::indexer
