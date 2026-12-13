// Swift modules: `import Geometry` names a module, never a file, and a
// module's files see each other without importing. Nothing in a source file
// says which module it is in; SwiftPM's default layout does: a target is
// `<package>/Sources/<Target>/` or `<package>/Tests/<Target>/`, whole tree.
// Any other layout (an Xcode project, a manifest `path:`) has no module here
// and keeps workspace-wide names.
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

// The package a module root belongs to: `lib` for `lib/Sources/Geometry`.
std::string_view package_of(std::string_view root) {
    return paths::dirname(paths::dirname(root));
}

} // namespace

std::string_view swift_module_root(std::string_view path) {
    if (!path.ends_with(".swift")) {
        return {};
    }
    // The innermost one: a package nested in another's tree is its own.
    std::string_view root;
    for (const std::string_view dir : {"Sources/", "Tests/"}) {
        for (auto at = path.find(dir); at != std::string_view::npos; at = path.find(dir, at + 1)) {
            if (at != 0 && path[at - 1] != '/') {
                continue;
            }
            const auto end = path.find('/', at + dir.size());
            if (end != std::string_view::npos && end > root.size()) {
                root = path.substr(0, end);
            }
        }
    }
    return root;
}

namespace detail {

ImportResolution resolve_swift(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    // `import struct Geometry.Circle`, `import UIKit.UIView`: the module leads.
    const auto module = r.spec.substr(0, r.spec.find('.'));
    out.implicit_binding = module;
    const auto own = swift_module_root(r.importer);
    std::vector<std::string_view> roots;
    for (const auto file : files.in_module(module)) {
        const auto root = swift_module_root(files.path(file));
        if (std::ranges::find(roots, root) == roots.end()) {
            roots.push_back(root);
        }
    }
    // The importer's own package first. Elsewhere only a name one package
    // has: which of two a manifest depends on is not known here.
    const auto same_package = std::ranges::find_if(roots, [&](std::string_view root) {
        return !own.empty() && root != own && package_of(root) == package_of(own);
    });
    std::string_view target;
    if (same_package != roots.end()) {
        target = *same_package;
    } else if (roots.size() == 1 && roots.front() != own) {
        target = roots.front();
    }
    if (!target.empty()) {
        for (const auto file : files.in_module(module)) {
            if (swift_module_root(files.path(file)) == target) {
                out.targets.push_back(file);
            }
        }
        std::ranges::sort(out.targets);
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace detail

void Lookup::prefer_swift_module(std::vector<SymRef>& refs) const {
    const auto own = swift_module_root(ws_.files.path(file_));
    const auto in_own = [&](SymRef ref) {
        return !own.empty() && swift_module_root(ws_.files.path(ref.file)) == own;
    };
    const auto in_imported = [&](SymRef ref) {
        return std::ranges::any_of(self_.imports, [&](const ImportResolution& imp) {
            return std::ranges::binary_search(imp.targets, ref.file);
        });
    };
    if (std::ranges::any_of(refs, in_own)) {
        std::erase_if(refs, [&](SymRef ref) { return !in_own(ref); });
    } else if (std::ranges::any_of(refs, in_imported)) {
        std::erase_if(refs, [&](SymRef ref) { return !in_imported(ref); });
    }
}

Outcome Lookup::swift_module(Sid name, extract::RefContext context) {
    const auto entries = ws_.names.by_name(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        return {}; // global() reports it over the cap; bounded work either way
    }
    const auto own = swift_module_root(ws_.files.path(file_));
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || !reachable(e) || member_kind(e.kind) ||
            !accepts(context, e.kind)) {
            continue;
        }
        const auto& target = rec(e.ref.file);
        const auto& defs = target.surface().defs;
        // Top level only: `extension Circle { struct Box }` declares Circle.Box.
        if (defs.parent[e.ref.def] != extract::kNone || target.def_qname[e.ref.def] != name ||
            (e.ref.file != file_ && defs.visibility[e.ref.def] == extract::Visibility::private_)) {
            continue;
        }
        const auto root = swift_module_root(ws_.files.path(e.ref.file));
        const bool visible = (!own.empty() && root == own) ||
                             std::ranges::any_of(self_.imports, [&](const ImportResolution& imp) {
                                 return std::ranges::binary_search(imp.targets, e.ref.file);
                             });
        if (visible) {
            found.push_back(e.ref);
        }
    }
    // A module's own declaration shadows an imported one of the same name.
    prefer_swift_module(found);
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
