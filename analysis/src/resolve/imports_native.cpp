// Import rules for the module systems that need build-file data or a module
// tree: TS/JS (tsconfig, package.json), Rust (crate/mod tree), Go (go.mod),
// Java/Kotlin (package directories), C/C++ (include paths).
#include "imports.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace ulsp::analysis::resolve::detail {
namespace {

void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    if (const auto id = files.find(path); id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
}

// ---- TS / JS -------------------------------------------------------------

constexpr std::array kJsExtensions{
    std::string_view{".ts"},  std::string_view{".tsx"}, std::string_view{".d.ts"},
    std::string_view{".js"},  std::string_view{".jsx"}, std::string_view{".mjs"},
    std::string_view{".cjs"},
};

// The file a module path names: as is, with an extension, as a directory
// index; TS ESM's `./x.js` that is really `./x.ts` included.
std::vector<FileId> js_file(const FileSet& files, std::string_view base) {
    std::vector<FileId> out;
    if (!paths::extension(base).empty()) {
        add_if(files, base, out);
        if (!out.empty()) {
            return out;
        }
    }
    std::string stripped(base);
    const auto ext = paths::extension(base);
    if (ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs") {
        stripped = paths::without_extension(base);
    }
    for (const auto e : kJsExtensions) {
        add_if(files, stripped + std::string(e), out);
        if (!out.empty()) {
            return out;
        }
    }
    for (const auto e : kJsExtensions) {
        add_if(files, (stripped.empty() ? "index" : stripped + "/index") + std::string(e), out);
        if (!out.empty()) {
            return out;
        }
    }
    return out;
}

// A package.json target in the package's build output (`dist/index.js`,
// `lib/x.d.ts`), which a source checkout rarely holds: the source file it
// was built from, by the universal convention (`src/index.ts`, `src/x.ts`).
// Nothing when the target exists or no source file mirrors it.
std::vector<FileId> package_file(const FileSet& files, std::string_view pkg_dir,
                                 std::string_view target) {
    auto out = js_file(files, target);
    if (!out.empty()) {
        return out;
    }
    std::string_view rel = target;
    if (!pkg_dir.empty()) {
        if (!rel.starts_with(pkg_dir) || rel.substr(pkg_dir.size()).front() != '/') {
            return out;
        }
        rel.remove_prefix(pkg_dir.size() + 1);
    }
    const auto slash = rel.find('/');
    const auto top = rel.substr(0, slash);
    if (slash == std::string_view::npos || (top != "dist" && top != "build" && top != "lib" &&
                                            top != "out" && top != "esm" && top != "cjs")) {
        return out;
    }
    std::string source = (pkg_dir.empty() ? "" : std::string(pkg_dir) + "/") + "src/" +
                         std::string(rel.substr(slash + 1));
    if (source.ends_with(".d.ts")) {
        source.resize(source.size() - 5);
    }
    return js_file(files, source);
}

// `@scope/pkg/sub` -> ("@scope/pkg", "./sub"); `pkg` -> ("pkg", ".").
std::pair<std::string_view, std::string> split_package(std::string_view spec) {
    auto slash = spec.find('/');
    if (spec.starts_with('@') && slash != std::string_view::npos) {
        slash = spec.find('/', slash + 1);
    }
    if (slash == std::string_view::npos) {
        return {spec, "."};
    }
    return {spec.substr(0, slash), "./" + std::string(spec.substr(slash + 1))};
}

// `pattern` with at most one `*`: the text the star matched, or nullopt.
std::optional<std::string_view> star_match(std::string_view pattern, std::string_view text) {
    const auto star = pattern.find('*');
    if (star == std::string_view::npos) {
        return pattern == text ? std::optional<std::string_view>{std::string_view{}} : std::nullopt;
    }
    const auto prefix = pattern.substr(0, star);
    const auto suffix = pattern.substr(star + 1);
    if (text.size() < prefix.size() + suffix.size() || !text.starts_with(prefix) ||
        !text.ends_with(suffix)) {
        return std::nullopt;
    }
    return text.substr(prefix.size(), text.size() - prefix.size() - suffix.size());
}

std::string replace_star(std::string_view target, std::string_view with) {
    std::string out(target);
    if (const auto star = out.find('*'); star != std::string::npos) {
        out.replace(star, 1, with);
    }
    return out;
}

// ---- Rust ----------------------------------------------------------------

// The directory holding a crate's lib.rs / main.rs above `file`.
std::optional<std::string> crate_root(const FileSet& files, std::string_view file) {
    std::string_view dir = paths::dirname(file);
    while (true) {
        for (const std::string_view root : {"lib.rs", "main.rs"}) {
            if (files.contains(dir.empty() ? std::string(root)
                                           : std::string(dir) + "/" + std::string(root))) {
                return std::string(dir);
            }
        }
        if (dir.empty()) {
            return std::nullopt;
        }
        dir = paths::dirname(dir);
    }
}

// Where a module's children live: src/a.rs and src/a/mod.rs -> "src/a";
// src/lib.rs -> "src".
std::string module_dir(std::string_view file) {
    const auto base = paths::basename(file);
    if (base == "mod.rs" || base == "lib.rs" || base == "main.rs") {
        return std::string(paths::dirname(file));
    }
    return std::string(paths::without_extension(file));
}

// The file defining the module whose children live in `dir`.
std::optional<std::string> module_file(const FileSet& files, std::string_view dir,
                                       std::string_view crate_dir) {
    const std::string d(dir);
    if (dir == crate_dir) {
        for (const std::string_view root : {"lib.rs", "main.rs"}) {
            auto p = d.empty() ? std::string(root) : d + "/" + std::string(root);
            if (files.contains(p)) {
                return p;
            }
        }
    }
    if (files.contains(d + ".rs")) {
        return d + ".rs";
    }
    if (files.contains(d + "/mod.rs")) {
        return d + "/mod.rs";
    }
    return std::nullopt;
}

std::vector<std::string_view> split(std::string_view s, std::string_view sep) {
    std::vector<std::string_view> out;
    while (true) {
        const auto at = s.find(sep);
        out.push_back(s.substr(0, at));
        if (at == std::string_view::npos) {
            return out;
        }
        s.remove_prefix(at + sep.size());
    }
}

} // namespace

ImportResolution resolve_js(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config) {
    ImportResolution out;
    const auto spec = r.spec;
    if (spec.starts_with('.')) {
        if (const auto base = paths::join(paths::dirname(r.importer), spec)) {
            out.targets = js_file(files, *base);
        }
        out.external = false; // a relative import that misses is unresolved, not external
        return out;
    }
    const auto ts = config.tsconfig_for(r.importer);
    for (const auto& [pattern, targets] : ts.paths) {
        if (const auto star = star_match(pattern, spec)) {
            for (const auto& target : targets) {
                out.targets = js_file(files, replace_star(target, *star));
                if (!out.targets.empty()) {
                    return out;
                }
            }
        }
    }
    if (ts.has_base_url) {
        if (const auto base = paths::join(ts.base_url, spec)) {
            out.targets = js_file(files, *base);
            if (!out.targets.empty()) {
                return out;
            }
        }
    }
    const auto [name, sub] = split_package(spec);
    if (const auto* pkg = config.package_named(name)) {
        for (const auto& [subpath, target] : pkg->exports) {
            if (const auto star = star_match(subpath, sub)) {
                out.targets = package_file(files, pkg->dir, replace_star(target, *star));
                if (!out.targets.empty()) {
                    return out;
                }
            }
        }
        if (sub == "." && !pkg->main.empty()) {
            out.targets = package_file(files, pkg->dir, pkg->main);
        }
        if (out.targets.empty()) {
            if (const auto base = paths::join(pkg->dir, sub)) {
                out.targets = js_file(files, *base);
            }
        }
        if (out.targets.empty() && sub == ".") {
            out.targets = js_file(files, pkg->dir.empty() ? "src" : pkg->dir + "/src");
        }
        return out;
    }
    out.external = true;
    return out;
}

ImportResolution resolve_rust(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    if (const auto as = spec.find(" as "); as != std::string_view::npos) {
        spec = spec.substr(0, as);
        out.original = std::string(split(spec, "::").back());
    }
    if (const auto group = spec.find("::{"); group != std::string_view::npos) {
        spec = spec.substr(0, group);
    }
    if (spec.ends_with("::*")) {
        out.wildcard = true;
        spec.remove_suffix(3);
    }
    const auto crate = crate_root(files, r.importer);
    if (!crate) {
        out.external = true;
        return out;
    }
    auto segs = split(spec, "::");
    std::string dir;
    std::size_t i = 0;
    std::uint32_t inline_left = r.inline_modules;
    if (segs[0] == "crate") {
        dir = *crate;
        i = 1;
    } else if (segs[0] == "self" || segs[0] == "super") {
        dir = module_dir(r.importer);
        for (; i < segs.size() && (segs[i] == "self" || segs[i] == "super"); ++i) {
            if (segs[i] == "super") {
                if (inline_left > 0) {
                    --inline_left; // leaving an inline `mod { }` stays in this file
                } else {
                    dir = std::string(paths::dirname(dir));
                }
            }
        }
    } else if (module_file(files, (crate->empty() ? "" : *crate + "/") + std::string(segs[0]),
                           *crate)) {
        dir = *crate; // 2015-style crate-relative path
    } else {
        out.external = true;
        return out;
    }
    auto file = module_file(files, dir, *crate);
    for (; i < segs.size(); ++i) {
        const auto child = (dir.empty() ? "" : dir + "/") + std::string(segs[i]);
        const auto f = module_file(files, child, *crate);
        if (!f) {
            break; // the rest names items inside `file`
        }
        dir = child;
        file = f;
    }
    if (file) {
        add_if(files, *file, out.targets);
    }
    return out;
}

ImportResolution resolve_go(const ImportRequest& r, const FileSet& files,
                            const ProjectConfig& config) {
    ImportResolution out;
    out.implicit_binding = std::string(paths::basename(r.spec));
    const auto [module, mod_dir] = config.go_module_for(r.importer);
    std::optional<std::string> dir;
    if (!module.empty() && r.spec == module) {
        dir = std::string(mod_dir);
    } else if (!module.empty() && r.spec.starts_with(module) && r.spec.size() > module.size() &&
               r.spec[module.size()] == '/') {
        dir = paths::join(mod_dir, r.spec.substr(module.size() + 1));
    }
    if (!dir) {
        out.external = true;
        return out;
    }
    for (const auto id : files.in_dir(*dir)) {
        const auto p = files.path(id);
        if (paths::extension(p) == ".go" && !p.ends_with("_test.go")) {
            out.targets.push_back(id);
        }
    }
    return out;
}

namespace {

// The JVM class files of package directory `package` (`com/acme`), under the
// source roots the importer sees: each of its ancestor directories, then,
// from a Gradle/Maven source set (`<p>/src/test/kotlin/...`), the project's
// main roots (`<p>/src/main/kotlin`, `<p>/src/main/java`). One directory
// probe per root, never a workspace scan; a package under an unrelated project stays
// unresolved.
void package_files(const ImportRequest& r, const FileSet& files, std::string_view package,
                   bool kotlin_only, std::vector<FileId>& out) {
    const auto probe = [&](std::string_view root) {
        if (const auto dir = paths::join(root, package)) {
            for (const auto id : files.in_dir(*dir)) {
                const auto ext = paths::extension(files.path(id));
                if (ext == ".kt" || (!kotlin_only && ext == ".java")) {
                    add_if(files, files.path(id), out);
                }
            }
        }
    };
    // The importer's own source root: the nearest ancestor holding the
    // package. Higher ancestors are other trees (a stray root-level copy).
    for (std::string_view root = paths::dirname(r.importer);; root = paths::dirname(root)) {
        const auto before = out.size();
        probe(root);
        if (out.size() != before || root.empty()) {
            break;
        }
    }
    const auto src = r.importer.starts_with("src/") ? 0 : r.importer.rfind("/src/");
    if (src == std::string_view::npos) {
        return;
    }
    // A package spans main and test: the project's main roots always count.
    const auto project = r.importer.substr(0, src == 0 ? 0 : src + 1);
    for (const std::string_view main : {"src/main/kotlin", "src/main/java"}) {
        probe(std::string(project) + std::string(main));
    }
}

} // namespace

ImportResolution resolve_jvm(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    if (spec.starts_with("static ")) {
        spec.remove_prefix(7);
    }
    if (spec.ends_with(".*")) {
        out.wildcard = true;
        spec.remove_suffix(2);
    }
    std::string path(spec);
    std::ranges::replace(path, '.', '/');
    // `a.b.C` is a class file; `a.b.C.member` (static import) is one up.
    for (int attempt = 0; attempt < 2 && out.targets.empty(); ++attempt) {
        for (const std::string_view ext : {".java", ".kt"}) {
            const auto rel = path + std::string(ext);
            for (const auto id : files.by_basename(paths::basename(rel))) {
                const auto p = files.path(id);
                if (p == rel || p.ends_with("/" + rel)) {
                    out.targets.push_back(id);
                }
            }
        }
        if (out.targets.empty() && out.wildcard) {
            // `a.b.*`: every class file of package directory a/b.
            package_files(r, files, path, false, out.targets);
            break;
        }
        if (out.targets.empty()) {
            const auto dot = path.rfind('/');
            if (dot == std::string::npos) {
                break;
            }
            out.original = path.substr(dot + 1);
            path.resize(dot);
        }
    }
    if (out.targets.empty() && !out.wildcard && r.importer.ends_with(".kt")) {
        // `import com.acme.assist`: a Kotlin top-level declaration lives in
        // any file of its package directory, not in one named after it.
        std::string package(r.spec);
        if (const auto dot = package.rfind('.'); dot != std::string::npos) {
            out.original = package.substr(dot + 1);
            package.resize(dot);
            std::ranges::replace(package, '.', '/');
            package_files(r, files, package, true, out.targets);
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_psr4(const ImportRequest& r, const FileSet& files,
                              const ProjectConfig& config) {
    ImportResolution out;
    std::string_view spec = r.spec;
    if (spec.starts_with('\\')) {
        spec.remove_prefix(1);
    }
    // `use App\B as Bee`: the target declares B, whatever the import binds.
    out.original = std::string(spec.substr(spec.rfind('\\') + 1));
    // The longest matching prefix decides; an empty prefix is the fallback
    // namespace, as composer has it.
    for (const auto& rule : config.psr4_for(r.importer)) {
        if (!spec.starts_with(rule.prefix)) {
            continue;
        }
        std::string rel(spec.substr(rule.prefix.size()));
        std::ranges::replace(rel, '\\', '/');
        if (const auto p = paths::join(rule.dir, rel + ".php")) {
            add_if(files, *p, out.targets);
        }
        if (!out.targets.empty()) {
            break;
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_c(const ImportRequest& r, const FileSet& files,
                           const ProjectConfig& config) {
    ImportResolution out;
    out.wildcard = true;
    // The quote form searches the includer's directory first; the angle form
    // skips it, but extraction has already dropped the delimiters, so both
    // search it — a workspace header shadowing a system one is the rarer case.
    if (const auto p = paths::join(paths::dirname(r.importer), r.spec)) {
        add_if(files, *p, out.targets);
    }
    if (out.targets.empty()) {
        for (const auto& dir : config.include_dirs_for(r.importer)) {
            if (const auto p = paths::join(dir, r.spec)) {
                add_if(files, *p, out.targets);
                if (!out.targets.empty()) {
                    break;
                }
            }
        }
    }
    if (out.targets.empty()) {
        for (const std::string_view dir : {"include", ""}) {
            if (const auto p = paths::join(dir, r.spec)) {
                add_if(files, *p, out.targets);
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
