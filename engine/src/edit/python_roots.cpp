#include "edit/python_roots.hpp"

#include "edit/move_spelling.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::edit::detail {
namespace {

bool in_a_word(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
           c == '-';
}

bool has_word(std::string_view text, std::string_view word) {
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        const auto end = at + word.size();
        if ((at == 0 || !in_a_word(text[at - 1])) &&
            (end == text.size() || !in_a_word(text[end]))) {
            return true;
        }
    }
    return false;
}

} // namespace

std::string module_path(std::string_view file) {
    if (file.ends_with(".py")) {
        file.remove_suffix(3);
    }
    return std::string(name_of(file) == "__init__" ? directory_of(file) : file);
}

std::optional<PythonPlace> python_place(std::string_view file, std::string_view spec,
                                        std::span<const std::string_view> taken) {
    std::string module(spec);
    std::ranges::replace(module, '.', '/');
    const auto found = [&](std::string_view path) -> std::optional<PythonPlace> {
        if (path == module) {
            return PythonPlace{module, ""};
        }
        if (path.size() <= module.size() || !path.ends_with(module) ||
            path[path.size() - module.size() - 1] != '/') {
            return std::nullopt;
        }
        return PythonPlace{std::string(path),
                           std::string(path.substr(0, path.size() - module.size() - 1))};
    };
    const auto path = module_path(file);
    if (std::ranges::find(taken, name_of(path)) != taken.end()) { // `from app import till`
        if (auto place = found(directory_of(path))) {
            return place;
        }
    }
    return found(path);
}

std::vector<std::string> python_roots(const std::vector<std::string>& files, std::string_view spec,
                                      std::span<const std::string_view> taken) {
    std::vector<std::string> out;
    for (const auto& file : files) {
        if (auto place = python_place(file, spec, taken)) {
            out.push_back(std::move(place->root));
        }
    }
    std::ranges::sort(out);
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

std::optional<std::string> package_holder(const analysis::resolve::ImportFiles& files,
                                          std::string_view path) {
    auto dir = std::string(directory_of(path));
    const auto packaged = [&] { return !dir.empty() && files.has(dir + "/__init__.py"); };
    if (!packaged()) {
        return std::nullopt;
    }
    while (packaged()) {
        dir = directory_of(dir);
    }
    return dir;
}

bool searches_src(const std::filesystem::path& root) {
    return std::ranges::any_of(std::initializer_list<const char*>{"pyproject.toml", "setup.cfg",
                                                                  "setup.py", "pytest.ini",
                                                                  "tox.ini"},
                               [&](const char* name) {
                                   const auto text = workspace::read_text_beneath(root, name);
                                   return text && has_word(*text, "src");
                               });
}

} // namespace ulsp::edit::detail
