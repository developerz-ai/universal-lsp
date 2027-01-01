// Paths as text, and the imports that are paths: C and C++ includes, and what a plugin's
// `imports.resolvers` read (Ruby, PHP, Lua, SCSS).
#include "edit/move_spelling.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/plugin/compile_rules.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

namespace ulsp::edit::detail {

using analysis::resolve::ProjectConfig;

ImportStyle import_style(std::string_view language) noexcept {
    if (language == "python") {
        return ImportStyle::python;
    }
    if (language == "c" || language == "cpp") {
        return ImportStyle::include;
    }
    constexpr std::array<std::string_view, 6> scripts{"typescript", "tsx",    "javascript",
                                                      "vue",        "svelte", "astro"};
    constexpr std::array<std::string_view, 6> paths{"ruby", "php", "lua", "scss", "css", "html"};
    return std::ranges::find(scripts, language) != scripts.end() ? ImportStyle::script
           : std::ranges::find(paths, language) != paths.end()   ? ImportStyle::path
                                                                 : ImportStyle::none;
}

std::string_view import_language(std::string_view language) noexcept {
    return import_style(language) == ImportStyle::script ? "typescript" : language;
}

std::string_view directory_of(std::string_view path) noexcept {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

std::string_view name_of(std::string_view path) noexcept {
    return path.substr(path.rfind('/') + 1); // npos + 1 is 0
}

namespace {

/// Takes the first component off `path`.
std::string_view take_first(std::string_view& path) {
    const auto slash = path.find('/');
    const auto first = path.substr(0, slash);
    path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    return first;
}

/// The rest of `path` below `dir`; nullopt: it is not below it.
std::optional<std::string_view> below(std::string_view path, std::string_view dir) {
    if (dir.empty()) {
        return path;
    }
    if (!path.starts_with(dir) || !path.substr(dir.size()).starts_with('/')) {
        return std::nullopt;
    }
    return path.substr(dir.size() + 1);
}

/// Sass's `theme/_colors.scss` for `theme/colors.scss`.
std::string partial_of(std::string path) {
    return path.insert(path.size() - name_of(path).size(), 1, '_');
}

void add(std::vector<std::string>& out, std::string spec) {
    if (!spec.empty() && std::ranges::find(out, spec) == out.end()) {
        out.push_back(std::move(spec));
    }
}

} // namespace

std::string dotted_like(std::string_view like, const std::string& path) {
    return like.starts_with("./") && !path.starts_with("../") ? "./" + path : path;
}

bool is_from_here(const analysis::resolve::ImportText& text) {
    return text.language == "php" && std::ranges::find(text.taken, kHere) != text.taken.end();
}

std::string php_path(const analysis::resolve::ImportText& was, const std::string& path) {
    const bool up = path.starts_with("../");
    if (is_from_here(was) || (up && !was.spec.starts_with('.'))) {
        return std::string(kHere) + "/" + path;
    }
    return was.spec.starts_with('.') && !up ? "./" + path : path;
}

bool is_own_name(std::string_view spec, std::string_view importer) noexcept {
    const auto name = name_of(importer);
    return name.ends_with(".py") && name.substr(0, name.size() - 3) == spec;
}

bool is_url(std::string_view language) noexcept {
    return import_style(language) == ImportStyle::script || language == "html" ||
           language == "css" || language == "scss";
}

std::string path_before(const std::vector<PathMove>& moves, std::string_view path) {
    for (const auto& move : moves) {
        if (auto old = path_after({{move.to, move.from}}, path); old != path) {
            return old;
        }
    }
    return std::string(path);
}

std::optional<std::string> joined(std::string_view dir, std::string_view path) {
    std::vector<std::string_view> parts;
    for (auto rest : {dir, path}) {
        while (!rest.empty()) {
            const auto part = take_first(rest);
            if (part == "..") {
                if (parts.empty()) {
                    return std::nullopt;
                }
                parts.pop_back();
            } else if (!part.empty() && part != ".") {
                parts.push_back(part);
            }
        }
    }
    std::string out;
    for (const auto part : parts) {
        out += out.empty() ? "" : "/";
        out += part;
    }
    return out;
}

std::string relative_to(std::string_view dir, std::string_view path) {
    while (!dir.empty() && !path.empty()) {
        auto from = dir;
        auto to = path;
        if (take_first(from) != take_first(to)) {
            break;
        }
        dir = from;
        path = to;
    }
    std::string out;
    while (!dir.empty()) {
        take_first(dir);
        out += out.empty() ? ".." : "/..";
    }
    if (!path.empty()) {
        out += out.empty() ? "" : "/";
        out += path;
    }
    return out;
}

IncludeWay include_way(std::string_view spec, bool angled, std::string_view importer,
                       std::string_view target, const ProjectConfig& project) {
    const auto leads = [&](std::string_view dir) {
        return !ProjectConfig::is_outside(dir) && joined(dir, spec) == target;
    };
    const bool beside = leads(directory_of(importer));
    if (beside && !angled) {
        return IncludeWay::beside;
    }
    // Where a compile command says the directories, `include` is one of them or none.
    const auto& dirs = project.include_dirs_for(importer, angled);
    const bool untold = project.lacks_include_dirs(importer);
    if (std::ranges::any_of(dirs, leads) || (untold && (leads("include") || leads("")))) {
        return IncludeWay::directory;
    }
    return beside || target.ends_with(spec) ? IncludeWay::only_one : IncludeWay::none;
}

std::string outside_header(std::string_view spec, bool angled, std::string_view importer,
                           std::string_view target, const ProjectConfig& project) {
    if (!angled && joined(directory_of(importer), spec) == target) {
        return {};
    }
    for (const auto& dir : project.include_dirs_for(importer, angled)) {
        if (!ProjectConfig::is_outside(dir)) {
            if (joined(dir, spec) == target) {
                break;
            }
            continue;
        }
        auto header = dir + "/" + std::string(spec);
        std::error_code ignored;
        if (std::filesystem::exists(core::path_from_utf8(header), ignored)) {
            return header;
        }
    }
    return {};
}

std::vector<std::string> include_spellings(const StaleImport& import, const Layouts& layouts) {
    const auto spec = import.was.spec;
    const auto& project = layouts.project;
    const auto old_dir = directory_of(import.was.importer);
    const auto beside = dotted_like(spec, relative_to(directory_of(import.importer), import.now));
    std::vector<std::string> out;
    const auto from = [&](std::string_view dir) {
        if (const auto rest = below(import.now, dir)) {
            add(out, std::string(*rest));
        }
    };
    if (!import.was.angled && joined(old_dir, spec) == import.target) {
        add(out, beside); // it was said from the file that includes it
    }
    // From the directory it was found below, whether a compile command names that or not.
    if (import.target.ends_with(spec) && !spec.empty()) {
        const auto root = import.target.substr(0, import.target.size() - spec.size());
        from(root.ends_with('/') ? std::string_view(root).substr(0, root.size() - 1) : root);
    }
    for (const auto& dir : project.include_dirs_for(import.was.importer, import.was.angled)) {
        from(dir);
    }
    from("include");
    if (!import.was.angled) {
        add(out, beside);
    }
    return out;
}

std::vector<std::string> path_spellings(const StaleImport& import, const Layouts& layouts) {
    const auto* language = layouts.languages.find(import.was.language);
    if (language == nullptr) {
        return {};
    }
    std::string spec(import.was.spec);
    std::vector<std::string> same; // found as it was, by the same rule
    std::vector<std::string> other;
    if (is_from_here(import.was)) {
        return {php_path(import.was, relative_to(directory_of(import.importer), import.now))};
    }
    for (const auto& resolver : language->spec().imports.resolvers) {
        const auto slashed = [&](std::string text) {
            for (auto at = text.find(resolver.separator);
                 !resolver.separator.empty() && at != std::string::npos;
                 at = text.find(resolver.separator, at + 1)) {
                text.replace(at, resolver.separator.size(), "/");
            }
            return text;
        };
        // A module's separator is its spelling; PHP's `\` is only another one of `/`.
        const auto separated = [&](std::string text) {
            if (resolver.separator.empty() || spec.find('/') != std::string::npos ||
                (resolver.separator == "\\" && spec.find('\\') == std::string::npos)) {
                return text;
            }
            for (auto at = text.find('/'); at != std::string::npos;
                 at = text.find('/', at + resolver.separator.size())) {
                text.replace(at, 1, resolver.separator);
            }
            return text;
        };
        const bool relative = resolver.kind == plugin::ResolverKind::relative;
        const bool from_top = spec.starts_with('/'); // a page's `/js/till.js`
        if ((relative && from_top) || (!relative && import.was.relative)) {
            continue;
        }
        auto roots = relative ? std::vector<std::string>{std::string(directory_of(import.importer))}
                              : resolver.roots;
        for (auto root : roots) {
            if (root.ends_with('/')) {
                root.pop_back();
            }
            const auto old_root = relative ? std::string(directory_of(import.was.importer)) : root;
            const auto old_path = joined(old_root, slashed(spec));
            const auto rest = below(import.now, root);
            if (!relative && !rest) {
                continue;
            }
            const auto path = relative ? relative_to(root, import.now) : std::string(*rest);
            auto suffixes = resolver.suffixes;
            const bool partial = import.was.language == "scss" && old_path &&
                                 import.target == partial_of(*old_path); // of `theme/colors.scss`
            if (suffixes.empty() || partial || (old_path && *old_path == import.target)) {
                suffixes.insert(suffixes.begin(), ""); // the file's whole name was written
            }
            for (const auto& suffix : suffixes) {
                if (!path.ends_with(suffix) || path.size() == suffix.size()) {
                    continue;
                }
                auto said = separated(path.substr(0, path.size() - suffix.size()));
                if (const auto at = said.size() - name_of(said).size(); // Sass finds the partial
                    import.was.language == "scss" && said.substr(at).starts_with('_') &&
                    !name_of(spec).starts_with('_')) {
                    said.erase(at, 1);
                }
                if (relative) {
                    said = import.was.language == "php" ? php_path(import.was, said)
                                                        : dotted_like(spec, said);
                }
                said.insert(0, from_top ? "/" : "");
                const bool as_before = old_path && *old_path + suffix == import.target;
                add(as_before ? same : other, std::move(said));
            }
        }
    }
    for (auto& each : other) {
        add(same, std::move(each));
    }
    return same;
}

} // namespace ulsp::edit::detail
