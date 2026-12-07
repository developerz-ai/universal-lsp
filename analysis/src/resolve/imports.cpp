#include "imports.hpp"

#include "paths.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::resolve {
namespace {

void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    if (const auto id = files.find(path); id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
}

std::string dotted_to_path(std::string_view dotted) {
    std::string out(dotted);
    std::ranges::replace(out, '.', '/');
    return out;
}

ImportResolution resolve_python(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    out.wildcard = std::ranges::find(r.bound, "*") != r.bound.end();
    std::vector<std::string> bases;
    if (spec.starts_with('.')) {
        std::string_view dir = paths::dirname(r.importer);
        std::size_t dots = 0;
        while (dots < spec.size() && spec[dots] == '.') {
            ++dots;
        }
        for (std::size_t up = 1; up < dots; ++up) {
            if (dir.empty()) {
                out.external = true;
                return out;
            }
            dir = paths::dirname(dir);
        }
        if (auto b = paths::join(dir, dotted_to_path(spec.substr(dots)))) {
            bases.push_back(std::move(*b));
        }
    } else {
        // sys.path roots: the importer's own directory, the workspace root, src/.
        for (const std::string_view root :
             {paths::dirname(r.importer), std::string_view{}, std::string_view{"src"}}) {
            if (auto b = paths::join(root, dotted_to_path(spec))) {
                bases.push_back(std::move(*b));
            }
        }
    }
    for (const auto& base : bases) {
        const auto before = out.targets.size();
        add_if(files, base + ".py", out.targets);
        add_if(files, base + "/__init__.py", out.targets);
        for (const auto name : r.bound) {
            add_if(files, (base.empty() ? "" : base + "/") + std::string(name) + ".py",
                   out.targets);
        }
        if (out.targets.size() != before) {
            break; // first root that has the module wins, as on sys.path
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_ruby(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    out.wildcard = true;
    const std::string spec =
        paths::extension(r.spec) == ".rb" ? std::string(r.spec) : std::string(r.spec) + ".rb";
    // require_relative first; then the load path roots Bundler and Rails set up.
    for (const std::string_view root : {paths::dirname(r.importer), std::string_view{"lib"},
                                        std::string_view{"app"}, std::string_view{}}) {
        if (const auto p = paths::join(root, spec)) {
            add_if(files, *p, out.targets);
            if (!out.targets.empty()) {
                break;
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_lua(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    const auto rel = dotted_to_path(r.spec);
    for (const std::string_view root : {std::string_view{}, std::string_view{"lua"},
                                        std::string_view{"src"}, paths::dirname(r.importer)}) {
        if (const auto p = paths::join(root, rel)) {
            add_if(files, *p + ".lua", out.targets);
            add_if(files, *p + "/init.lua", out.targets);
            if (!out.targets.empty()) {
                break;
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

std::string underscore(std::string_view camel) {
    std::string out;
    for (std::size_t i = 0; i < camel.size(); ++i) {
        const char c = camel[i];
        if (c >= 'A' && c <= 'Z') {
            const bool after_lower = i > 0 && camel[i - 1] >= 'a' && camel[i - 1] <= 'z';
            const bool acronym_end = i > 0 && i + 1 < camel.size() && camel[i - 1] >= 'A' &&
                                     camel[i - 1] <= 'Z' && camel[i + 1] >= 'a' &&
                                     camel[i + 1] <= 'z';
            if (after_lower || acronym_end) {
                out += '_';
            }
            out += static_cast<char>(c - 'A' + 'a');
        } else {
            out += c;
        }
    }
    return out;
}

} // namespace

ImportResolution resolve_import(const ImportRequest& request, const FileSet& files,
                                const ProjectConfig& config) {
    const auto lang = request.language;
    if (lang == "typescript" || lang == "tsx" || lang == "javascript") {
        return detail::resolve_js(request, files, config);
    }
    if (lang == "python") {
        return resolve_python(request, files);
    }
    if (lang == "ruby") {
        return resolve_ruby(request, files);
    }
    if (lang == "lua") {
        return resolve_lua(request, files);
    }
    if (lang == "rust") {
        return detail::resolve_rust(request, files);
    }
    if (lang == "go") {
        return detail::resolve_go(request, files, config);
    }
    if (lang == "java" || lang == "kotlin") {
        return detail::resolve_jvm(request, files);
    }
    if (lang == "c" || lang == "cpp") {
        return detail::resolve_c(request, files, config);
    }
    return {
        .targets = {}, .external = true, .wildcard = false, .original = {}, .implicit_binding = {}};
}

std::vector<std::string> import_stems(std::string_view spec) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const auto s = paths::without_extension(cur);
        if (!s.empty() && std::ranges::find(out, s) == out.end()) {
            out.emplace_back(s);
        }
        cur.clear();
    };
    for (const char c : spec) {
        if (c == '/' || c == '.' || c == ':' || c == '{' || c == '}' || c == ',' || c == ' ') {
            flush();
        } else {
            cur += c;
        }
    }
    flush();
    if (out.empty()) {
        out.emplace_back(); // "." / "..": re-resolved whenever any file comes or goes
    }
    return out;
}

std::vector<std::string_view> file_stems(std::string_view path) {
    std::vector<std::string_view> out{paths::stem(path), {}};
    if (const auto dir = paths::basename(paths::dirname(path)); !dir.empty()) {
        out.push_back(dir);
    }
    return out;
}

std::string_view family(std::string_view language) noexcept {
    if (language == "typescript" || language == "tsx" || language == "javascript") {
        return "js";
    }
    if (language == "c" || language == "cpp") {
        return "c";
    }
    return language;
}

std::string zeitwerk_path(std::string_view constant) {
    std::string out;
    while (!constant.empty()) {
        const auto sep = constant.find("::");
        if (!out.empty()) {
            out += '/';
        }
        out += underscore(constant.substr(0, sep));
        constant = sep == std::string_view::npos ? std::string_view{} : constant.substr(sep + 2);
    }
    return out;
}

std::vector<FileId> zeitwerk_files(std::string_view constant, const FileSet& files) {
    const auto rel = zeitwerk_path(constant) + ".rb";
    std::vector<FileId> out;
    for (const auto id : files.by_basename(paths::basename(rel))) {
        const auto p = files.path(id);
        if (!p.ends_with(rel)) {
            continue;
        }
        const auto root = p.substr(0, p.size() - rel.size());
        // lib/ or app/<anything>/ — Rails autoloads every app/* directory.
        const bool app =
            root.starts_with("app/") && std::ranges::count(root, '/') == 2 && root.ends_with('/');
        if (root == "lib/" || app || root.empty()) {
            out.push_back(id);
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
