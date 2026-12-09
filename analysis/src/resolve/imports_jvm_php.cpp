// Import resolution for the JVM (Java/Kotlin packages over source roots) and
// PHP (composer PSR-4): languages whose imports name a package or a class,
// never a file.
#include "imports.hpp"
#include "paths.hpp"
#include "project_config.hpp"

#include <algorithm>
#include <optional>
#include <string>

namespace ulsp::analysis::resolve::detail {

namespace {

// `<p>/src/<set>/<kotlin|java>` when `importer` sits in a Gradle/Maven source
// set, else nothing.
std::optional<std::string_view> source_set_root(std::string_view importer) {
    const auto src = importer.starts_with("src/") ? 0 : importer.rfind("/src/");
    if (src == std::string_view::npos) {
        return std::nullopt;
    }
    const auto set_at = src == 0 ? 4 : src + 5;
    const auto lang_at = importer.find('/', set_at);
    if (lang_at == std::string_view::npos) {
        return std::nullopt;
    }
    const auto end = importer.find('/', lang_at + 1);
    if (end == std::string_view::npos) {
        return std::nullopt;
    }
    const auto lang = importer.substr(lang_at + 1, end - lang_at - 1);
    if (lang != "kotlin" && lang != "java") {
        return std::nullopt;
    }
    return importer.substr(0, end);
}

// The JVM class files of package directory `package` (`com/acme`), under the
// source roots the importer sees. From a Gradle/Maven source set
// (`<p>/src/<set>/<kotlin|java>/...`): that root and the project's main roots
// (`<p>/src/main/kotlin`, `<p>/src/main/java`), since a package spans main and
// test; nothing above them, which is another tree. Elsewhere: the nearest
// ancestor directory holding the package. One directory probe per root, never
// a workspace scan; a package under an unrelated project stays unresolved.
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
    if (const auto root = source_set_root(r.importer)) {
        probe(*root);
        const auto project = root->substr(0, root->rfind("src/"));
        for (const std::string_view main : {"src/main/kotlin", "src/main/java"}) {
            probe(std::string(project) + std::string(main));
        }
        return;
    }
    for (std::string_view root = paths::dirname(r.importer);; root = paths::dirname(root)) {
        probe(root);
        if (!out.empty() || root.empty()) {
            return;
        }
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

} // namespace ulsp::analysis::resolve::detail
