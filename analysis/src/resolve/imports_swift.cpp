// Swift modules: `import Geometry` names a module, never a file, and a
// module's files see each other without importing. Nothing in a source file
// says which module it is in; SwiftPM's default layout does: a target is
// `<package>/Sources/<Target>/` or `<package>/Tests/<Target>/`, whole tree,
// and a package inside another has a Package.swift of its own.
// Any other layout (an Xcode project, a manifest `path:`) has no module here
// and keeps workspace-wide names.
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::string_view manifest = "Package.swift";

/// `fn(target directory)` for each `Sources/<Target>/` or `Tests/<Target>/`
/// in `path` that starts at or after `from`, outermost first.
template <class Fn>
void each_target(std::string_view path, std::size_t from, Fn&& fn) {
    for (auto begin = from;;) {
        const auto slash = path.find('/', begin);
        if (slash == std::string_view::npos) {
            return;
        }
        const auto dir = path.substr(begin, slash - begin);
        const auto end = path.find('/', slash + 1);
        if ((dir == "Sources" || dir == "Tests") && end != std::string_view::npos &&
            !fn(path.substr(0, end))) {
            return;
        }
        begin = slash + 1;
    }
}

/// The nearest directory around `path` with a manifest.
std::optional<std::string_view> manifest_dir(std::string_view path, const FileSet& files) {
    auto dir = paths::dirname(path);
    while (!files.swift_package(dir)) {
        if (dir.empty()) {
            return std::nullopt;
        }
        dir = paths::dirname(dir);
    }
    return dir;
}

/// The directory of the package `path` is in: `lib` for `lib/Sources/Geometry`.
std::optional<std::string_view> package_of(std::string_view path, const FileSet& files) {
    const auto root = swift_module_root(path, files);
    return root.empty() ? manifest_dir(path, files) : paths::dirname(paths::dirname(root));
}

} // namespace

bool is_swift_manifest(std::string_view path) {
    return paths::basename(path) == manifest;
}

std::vector<std::string_view> swift_target_names(std::string_view path) {
    std::vector<std::string_view> names;
    if (path.ends_with(".swift")) {
        each_target(path, 0, [&](std::string_view root) {
            const auto name = paths::basename(root);
            if (std::ranges::find(names, name) == names.end()) {
                names.push_back(name);
            }
            return true;
        });
    }
    return names;
}

// The outermost target of the innermost package that a manifest shows:
// `Sources/App/Tests/` is a folder of App unless `Sources/App` is a package.
std::string_view swift_module_root(std::string_view path, const FileSet& files) {
    std::string_view root;
    if (path.ends_with(".swift")) {
        const auto package = manifest_dir(path, files).value_or(std::string_view{});
        each_target(path, package.empty() ? 0 : package.size() + 1, [&](std::string_view found) {
            root = found;
            return false;
        });
    }
    return root;
}

bool swift_same_package(std::string_view a, std::string_view b, const FileSet& files) {
    return package_of(a, files) == package_of(b, files);
}

namespace detail {

ImportResolution resolve_swift(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    // `import struct Geometry.Circle`: the module leads, and the import shows
    // that one declaration.
    const auto dot = r.spec.find('.');
    const auto module = r.spec.substr(0, dot);
    out.implicit_binding = module;
    if (dot != std::string_view::npos) {
        out.original = r.spec.substr(r.spec.rfind('.') + 1);
    }
    const auto own = swift_module_root(r.importer, files);
    std::vector<std::pair<std::string_view, FileId>> in_targets;
    std::vector<std::string_view> roots;
    for (const auto file : files.in_module(module)) {
        const auto root = swift_module_root(files.path(file), files);
        if (root == own || paths::basename(root) != module) {
            continue;
        }
        in_targets.emplace_back(root, file);
        if (std::ranges::find(roots, root) == roots.end()) {
            roots.push_back(root);
        }
    }
    // The importer's own package first. Elsewhere only a name one package
    // has: which of two a manifest depends on is not known here.
    const auto package = package_of(r.importer, files);
    const auto same_package = std::ranges::find_if(roots, [&](std::string_view root) {
        return package && paths::dirname(paths::dirname(root)) == *package;
    });
    std::string_view target;
    if (same_package != roots.end()) {
        target = *same_package;
    } else if (roots.size() == 1) {
        target = roots.front();
    }
    for (const auto& [root, file] : in_targets) {
        if (root == target) {
            out.targets.push_back(file);
        }
    }
    std::ranges::sort(out.targets);
    out.external = out.targets.empty();
    return out;
}

} // namespace detail

// Another target sees what is `public` there, what is `package` when it is in
// the same package, or everything after `@testable import`. Nothing sees
// another file's `private`.
Lookup::Reach Lookup::swift_sees(SymRef ref) const {
    if (ref.file == file_ || ref.def == extract::kNone) {
        return Reach::yes;
    }
    const auto& defs = rec(ref.file).surface().defs;
    if (defs.visibility[ref.def] == extract::Visibility::private_) {
        return Reach::no;
    }
    const auto own = swift_module_root(ws_.files.path(file_), ws_.files);
    const auto there = swift_module_root(ws_.files.path(ref.file), ws_.files);
    if (own == there || own.empty() || there.empty()) {
        return Reach::yes;
    }
    for (std::size_t i = 0; i < self_.imports.size(); ++i) {
        // The query names a `@testable import`, which needs no name, after its module.
        if (self_.surface().imports.bound_count[i] != 0 &&
            std::ranges::binary_search(self_.imports[i].targets, ref.file)) {
            return Reach::yes;
        }
    }
    for (auto def = ref.def; def != extract::kNone; def = defs.parent[def]) {
        const auto parent = defs.parent[def];
        const auto visibility = defs.visibility[def];
        if (visibility == extract::Visibility::public_) {
            continue;
        }
        if (visibility == extract::Visibility::package) {
            if (!swift_same_package(ws_.files.path(file_), ws_.files.path(ref.file), ws_.files)) {
                return Reach::no;
            }
            continue;
        }
        // A protocol's requirements and an enum's cases are as visible as it is.
        if (visibility == extract::Visibility::unspecified && parent != extract::kNone &&
            (defs.kind[parent] == extract::DefKind::interface ||
             defs.kind[def] == extract::DefKind::enum_member)) {
            continue;
        }
        // `public extension` gives its members its own level: the facts do not say.
        const bool in_extension =
            parent == extract::kNone && rec(ref.file).def_qname[def] != rec(ref.file).def_name[def];
        return visibility == extract::Visibility::unspecified && in_extension ? Reach::maybe
                                                                              : Reach::no;
    }
    return Reach::yes;
}

void Lookup::limit_to_seen(Outcome& o) const {
    if (std::erase_if(o.targets, [&](SymRef ref) { return swift_sees(ref) == Reach::no; }) != 0) {
        o.count = static_cast<std::uint32_t>(o.targets.size());
        if (o.targets.empty()) {
            o.kind = Outcome::Kind::parked;
        }
    }
    if (o.certain() && (swift_sees(o.targets.front()) == Reach::maybe ||
                        !swift_same_package(ws_.files.path(file_),
                                            ws_.files.path(o.targets.front().file), ws_.files))) {
        o.demote();
    }
}

bool Lookup::swift_imports(SymRef ref) const {
    if (swift_sees(ref) == Reach::no) {
        return false;
    }
    const auto& facts = rec(ref.file).surface();
    const auto name = facts.str(facts.defs.qualified_name[ref.def]);
    const auto top = name.substr(0, name.find('.'));
    return std::ranges::any_of(self_.imports, [&](const ImportResolution& imp) {
        return (imp.original.empty() || imp.original == top) &&
               std::ranges::binary_search(imp.targets, ref.file);
    });
}

bool Lookup::prefer_swift_module(std::vector<SymRef>& refs) const {
    const auto own = swift_module_root(ws_.files.path(file_), ws_.files);
    const auto in_own = [&](SymRef ref) {
        return ref.file == file_ ||
               (!own.empty() && swift_module_root(ws_.files.path(ref.file), ws_.files) == own);
    };
    const auto in_imported = [&](SymRef ref) { return swift_imports(ref); };
    if (std::ranges::any_of(refs, in_own)) {
        std::erase_if(refs, [&](SymRef ref) { return !in_own(ref); });
        return true;
    }
    if (std::ranges::any_of(refs, in_imported)) {
        std::erase_if(refs, [&](SymRef ref) { return !in_imported(ref); });
        return true;
    }
    return own.empty(); // no module here: names are the workspace's
}

Outcome Lookup::swift_module(Sid name, extract::RefContext context) {
    const auto entries = ws_.names.by_name(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        return {}; // global() reports it over the cap; bounded work either way
    }
    const auto own = swift_module_root(ws_.files.path(file_), ws_.files);
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || !reachable(e) ||
            is_member(rec(e.ref.file).surface(), e.ref.def) || !accepts(context, e.kind)) {
            continue;
        }
        const auto& target = rec(e.ref.file);
        const auto& defs = target.surface().defs;
        // Top level only: `extension Circle { struct Box }` declares Circle.Box.
        if (defs.parent[e.ref.def] != extract::kNone || target.def_qname[e.ref.def] != name ||
            swift_sees(e.ref) == Reach::no) {
            continue;
        }
        const bool visible =
            (!own.empty() && swift_module_root(ws_.files.path(e.ref.file), ws_.files) == own) ||
            swift_imports(e.ref);
        if (visible) {
            found.push_back(e.ref);
        }
    }
    // A module's own declaration shadows an imported one of the same name.
    prefer_swift_module(found);
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
