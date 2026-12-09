// Import resolution for the JVM (Java/Kotlin packages over source roots) and
// PHP (composer PSR-4): languages whose imports name a package or a class,
// never a file.
#include "imports.hpp"
#include "paths.hpp"
#include "project_config.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve::detail {

namespace {

// The JVM source roots `importer` sees. In a Gradle/Maven source set
// (`<p>/src/<set>/<kotlin|java>/...`, the leftmost such run of segments): both
// language roots of its set and of `main`, since a package spans main and test
// and Kotlin and Java; nothing above `<p>`, which is another tree
// (`all` = true: every root counts). Elsewhere: the importer's ancestors,
// nearest first (`all` = false: the nearest root holding the name wins).
struct Roots {
    std::vector<std::string> dirs;
    bool all = false;
};

Roots visible_roots(std::string_view importer) {
    for (auto at = importer.find("src/"); at != std::string_view::npos;
         at = importer.find("src/", at + 1)) {
        if (at != 0 && importer[at - 1] != '/') {
            continue;
        }
        const auto set_end = importer.find('/', at + 4);
        const auto lang_end =
            set_end == std::string_view::npos ? set_end : importer.find('/', set_end + 1);
        if (lang_end == std::string_view::npos) {
            break;
        }
        const auto lang = importer.substr(set_end + 1, lang_end - set_end - 1);
        if (lang != "kotlin" && lang != "java") {
            continue;
        }
        const std::string project(importer.substr(0, at));
        const auto set = importer.substr(at + 4, set_end - at - 4);
        Roots out{.dirs = {}, .all = true};
        for (const std::string_view s : {set, std::string_view{"main"}}) {
            for (const std::string_view l : {"kotlin", "java"}) {
                auto dir = project + "src/" + std::string(s) + "/" + std::string(l);
                if (std::ranges::find(out.dirs, dir) == out.dirs.end()) {
                    out.dirs.push_back(std::move(dir));
                }
            }
        }
        return out;
    }
    Roots out;
    for (std::string_view dir = paths::dirname(importer);; dir = paths::dirname(dir)) {
        out.dirs.emplace_back(dir);
        if (dir.empty()) {
            return out;
        }
    }
}

// Runs `probe(root)` over the visible roots; it appends to `found`. Nearest
// first, it stops at the first root where this probe added something.
template <class Probe>
void over_roots(const Roots& roots, const std::vector<FileId>& found, Probe probe) {
    for (const auto& dir : roots.dirs) {
        const auto before = found.size();
        probe(dir);
        if (!roots.all && found.size() != before) {
            return;
        }
    }
}

// The class file `rel` (`com/acme/Circle`, no extension) in a visible root.
void class_files(const Roots& roots, const FileSet& files, std::string_view rel,
                 std::vector<FileId>& out) {
    over_roots(roots, out, [&](std::string_view root) {
        for (const std::string_view ext : {".java", ".kt"}) {
            if (const auto p = paths::join(root, std::string(rel) + std::string(ext))) {
                add_if(files, *p, out);
            }
        }
    });
}

// The Java class file `rel` in a visible root.
void java_class_files(const Roots& roots, const FileSet& files, std::string_view rel,
                      std::vector<FileId>& out) {
    over_roots(roots, out, [&](std::string_view root) {
        if (const auto p = paths::join(root, std::string(rel) + ".java")) {
            add_if(files, *p, out);
        }
    });
}

// Every class file of package directory `package` (`com/acme`) in a visible
// root; `kotlin_only` for a Kotlin top-level declaration.
void package_files(const Roots& roots, const FileSet& files, std::string_view package,
                   bool kotlin_only, std::vector<FileId>& out) {
    over_roots(roots, out, [&](std::string_view root) {
        if (const auto dir = paths::join(root, package)) {
            for (const auto id : files.in_dir(*dir)) {
                const auto ext = paths::extension(files.path(id));
                if (ext == ".kt" || (!kotlin_only && ext == ".java")) {
                    add_if(files, files.path(id), out);
                }
            }
        }
    });
}

// Outside the visible roots, a class file found under exactly one root of the
// whole workspace (`<anything>/com/acme/Circle.java`): a dependency project or
// a layout visible_roots does not know. Two or more copies are a guess: none.
void unique_class_file(const FileSet& files, std::string_view rel, std::vector<FileId>& out) {
    std::vector<FileId> found;
    for (const std::string_view ext : {".java", ".kt"}) {
        const auto file = std::string(rel) + std::string(ext);
        for (const auto id : files.by_basename(paths::basename(file))) {
            const auto p = files.path(id);
            if (p == file || p.ends_with("/" + file)) {
                found.push_back(id);
            }
        }
    }
    if (found.size() == 1) {
        out.push_back(found.front());
    }
}

// `a/b/C` → {`a/b`, `C`}; a name without a package → {"", name}.
std::pair<std::string, std::string> split_last(const std::string& path) {
    const auto slash = path.rfind('/');
    if (slash == std::string::npos) {
        return {"", path};
    }
    return {path.substr(0, slash), path.substr(slash + 1)};
}

} // namespace

// Only the source roots the importer sees (visible_roots), one probe per
// root and form, never a workspace-wide basename match: a same-named class
// of a sibling project is not this import.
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
    const auto roots = visible_roots(r.importer);
    if (out.wildcard) {
        // `a.b.*`: the package a/b; else `a.b.C.*`, the members of class C.
        package_files(roots, files, path, false, out.targets);
        if (out.targets.empty()) {
            class_files(roots, files, path, out.targets);
        }
    } else if (const auto [owner, member] = split_last(path); r.language == "kotlin") {
        // `import a.b.Circle`: the class file a/b/Circle when there is one.
        // Otherwise, and always for `import a.b.assist` (lowerCamel, Kotlin's
        // spelling of a top-level function or property, whatever its file is
        // named): any Kotlin file of package a/b (the lookup picks the one
        // declaring it), or a Java class a/b/assist. Else `a.b.C.m`, a member
        // of C.
        out.original = member;
        if (member.empty() || std::islower(static_cast<unsigned char>(member.front())) == 0) {
            class_files(roots, files, path, out.targets);
        }
        if (out.targets.empty()) {
            package_files(roots, files, owner, true, out.targets);
            java_class_files(roots, files, path, out.targets);
        }
        if (out.targets.empty() && !owner.empty()) {
            class_files(roots, files, owner, out.targets);
        }
        if (out.targets.empty()) {
            unique_class_file(files, path, out.targets);
        }
    } else {
        // `a.b.C`: class C; else `a.b.C.m` (a static or nested member): C.
        class_files(roots, files, path, out.targets);
        if (out.targets.empty() && !owner.empty()) {
            class_files(roots, files, owner, out.targets);
            out.original = member;
        }
        if (out.targets.empty()) {
            unique_class_file(files, path, out.targets);
            out.original.clear();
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
