#include "edit/python_roots.hpp"

#include "edit/move_spelling.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ulsp::edit::detail {
namespace {

bool in_a_word(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
           c == '-';
}

constexpr std::string_view kBlank = " \t\r\n";

/// Has the packages themselves for Hatch: `src/app`, where the others have `src`.
constexpr std::string_view kPackages = "packages";

/// The settings that say where modules are found: of setuptools, Poetry (`from`), Hatch
/// (`sources`), PDM (`package-dir`), uv, maturin, pytest and tox.
constexpr std::array<std::string_view, 12> kSettings{
    "where",      "package_dir", "package-dir", "find_packages", "find_namespace_packages",
    "from",       "sources",     kPackages,     "module-root",   "python-source",
    "pythonpath", "PYTHONPATH"};

/// A TOML, INI or Python file without its comments.
std::string without_comments(std::string_view text) {
    std::string out;
    char quote = '\0';
    bool comment = false;
    bool begins = true; // nothing is before it in its line
    for (const char c : text) {
        if (c == '\n') {
            quote = '\0';
            comment = false;
        } else if (comment) {
            continue;
        } else if (quote != '\0') {
            quote = c == quote ? '\0' : quote;
        } else if (c == '#' || (c == ';' && begins)) {
            comment = true;
            continue;
        } else if (c == '"' || c == '\'') {
            quote = c;
        }
        begins = c == '\n' || (begins && kBlank.find(c) != std::string_view::npos);
        out += c;
    }
    return out;
}

/// Whether `line` belongs to the setting above it, as in an INI file: it is indented, and has no
/// name of its own.
bool goes_on(std::string_view line) {
    line = line.substr(0, line.find('\n'));
    const auto begin = line.find_first_not_of(kBlank);
    const auto equals = line.find('=');
    return begin != 0 && begin != std::string_view::npos &&
           (equals == std::string_view::npos || equals == begin);
}

/// What the setting says whose name ends where `text` begins. Empty: it is none.
std::string_view value_at(std::string_view text) {
    if (text.starts_with(']')) { // a table of TOML
        return text.substr(1, text.find("\n["));
    }
    text.remove_prefix(std::min(text.find_first_not_of(" \t"), text.size()));
    if (text.starts_with('=') && !text.starts_with("==")) {
        text.remove_prefix(1);
    } else if (!text.starts_with('(')) {
        return {};
    }
    std::size_t open = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool closes = c == ')' || c == ']' || c == '}';
        if (open == 0 && (closes || c == ',' || (c == '\n' && !goes_on(text.substr(i + 1))))) {
            return text.substr(0, i);
        }
        open += c == '(' || c == '[' || c == '{' ? 1U : 0U;
        open -= closes ? 1U : 0U;
    }
    return text;
}

/// Whether `before`, what a value has before a directory, leaves that for every module: in
/// `{"app": "src"}` it is for one package, and in `{"": "src"}` for all.
bool is_for_all(std::string_view before) {
    const auto trim = [&] { before = before.substr(0, before.find_last_not_of(kBlank) + 1); };
    if (before.ends_with('"') || before.ends_with('\'')) {
        before.remove_suffix(1);
    }
    trim();
    if (!before.ends_with('=') && !before.ends_with(':')) {
        return true;
    }
    before.remove_suffix(1);
    trim();
    return before.empty() || before.ends_with("\"\"") || before.ends_with("''");
}

/// Whether `value` has the directory src/, or with `packages` one that is in it.
bool has_src(std::string_view value, bool packages) {
    constexpr std::string_view src = "src";
    for (auto at = value.find(src); at != std::string_view::npos; at = value.find(src, at + 1)) {
        auto before = value.substr(0, at);
        if (before.ends_with("./")) {
            before.remove_suffix(2);
        } else if (before.ends_with("}/")) { // `{toxinidir}/src`
            before.remove_suffix(1);
        }
        const auto behind = value.substr(at + src.size());
        const bool below = behind.size() > 1 && behind[0] == '/' && in_a_word(behind[1]);
        const bool ends = behind.empty() || (!in_a_word(behind[0]) && behind[0] != '.' && !below);
        const bool begins = before.empty() || (!in_a_word(before.back()) && before.back() != '/' &&
                                               before.back() != '.');
        if (begins && (packages ? below : ends) && is_for_all(before)) {
            return true;
        }
    }
    return false;
}

/// Whether `text`, of a file that packages or tests a project, has a setting by which modules are
/// found in src/.
bool names_src(std::string_view text) {
    return std::ranges::any_of(kSettings, [&](std::string_view name) {
        for (auto at = text.find(name); at != std::string_view::npos;
             at = text.find(name, at + 1)) {
            if ((at == 0 || !in_a_word(text[at - 1])) &&
                has_src(value_at(text.substr(at + name.size())), name == kPackages)) {
                return true;
            }
        }
        return false;
    });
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
                                   return text && names_src(without_comments(*text));
                               });
}

} // namespace ulsp::edit::detail
