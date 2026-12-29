#include "cargo_crates.hpp"

#include "paths.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

std::string under(std::string_view dir, std::string_view name) {
    return dir.empty() ? std::string(name) : std::string(dir) + "/" + std::string(name);
}

/// Where cargo looks for the targets of `kind` that no manifest declares.
std::string_view folder_of(CargoKind kind) {
    switch (kind) {
    case CargoKind::bin:
        return "src/bin";
    case CargoKind::example:
        return "examples";
    case CargoKind::test:
        return "tests";
    case CargoKind::bench:
        return "benches";
    case CargoKind::lib:
    case CargoKind::build:
        break;
    }
    return {};
}

bool at_or_below(std::string_view path, std::string_view dir) {
    return dir.empty() ||
           (path.starts_with(dir) && (path.size() == dir.size() || path[dir.size()] == '/'));
}

/// `root` leaves `package` out of its workspace, as cargo has it: under an `exclude`d
/// path, and under no `members` entry spelled without a glob.
bool excludes(const CargoManifest& root, const CargoManifest& package) {
    const auto under_one = [&](const std::vector<std::string>& entries) {
        return std::ranges::any_of(entries, [&](const std::string& entry) {
            const auto dir = paths::join(root.dir, entry);
            return dir && at_or_below(package.dir, *dir);
        });
    };
    return under_one(root.exclude) && !under_one(root.members);
}

void add_unique(std::vector<FileId>& files, FileId file) {
    if (std::ranges::find(files, file) == files.end()) {
        files.push_back(file);
    }
}

} // namespace

bool CargoCrates::is_config(std::string_view path) noexcept {
    return paths::basename(path) == "Cargo.toml";
}

core::Result<bool> CargoCrates::set(std::string_view path, std::string_view content) {
    auto document = read_toml(content);
    CargoManifest next;
    if (document) {
        next = read_cargo_manifest(paths::dirname(path), document.value());
    } else {
        next.dir = paths::dirname(path);
        next.unknown = true;
    }
    const auto [held, added] = manifests_.try_emplace(next.dir);
    const bool changed = added || held->second != next;
    if (changed) {
        held->second = std::move(next);
        linked_ = false;
    }
    if (!document) {
        return core::fail(core::ConfigError{"resolve::CargoCrates::set",
                                            std::string(path) + ": " + document.error().what(),
                                            "fix the file; until then the crates its package "
                                            "names are unknown"});
    }
    return changed;
}

void CargoCrates::remove(std::string_view path) {
    if (const auto it = manifests_.find(paths::dirname(path)); it != manifests_.end()) {
        manifests_.erase(it);
        linked_ = false;
    }
}

const CargoManifest* CargoCrates::manifest_at(std::string_view dir) const {
    const auto it = manifests_.find(dir);
    return it == manifests_.end() ? nullptr : &it->second;
}

const CargoManifest* CargoCrates::package_of(std::string_view file) const {
    for (auto dir = paths::dirname(file);; dir = paths::dirname(dir)) {
        const auto* const manifest = manifest_at(dir);
        if (manifest != nullptr && (manifest->unknown || manifest->package)) {
            return manifest->unknown ? nullptr : manifest;
        }
        if (dir.empty()) {
            return nullptr;
        }
    }
}

const CargoManifest* CargoCrates::workspace_of(const CargoManifest& package) const {
    if (package.root) {
        return &package;
    }
    if (package.workspace) {
        const auto* const named = manifest_at(*package.workspace);
        return named != nullptr && named->root ? named : nullptr;
    }
    for (std::string_view dir = package.dir; !dir.empty();) {
        dir = paths::dirname(dir);
        const auto* const above = manifest_at(dir);
        if (above != nullptr && above->unknown) {
            return nullptr;
        }
        if (above != nullptr && above->root && !excludes(*above, package)) {
            return above;
        }
    }
    return nullptr;
}

void CargoCrates::add_root(const CargoManifest& package, CargoKind kind, FileId file) {
    auto& targets = targets_[file];
    targets.push_back({&package, kind});
    if (targets.size() == 1) {
        roots_[std::string(paths::dirname(files_.path(file)))].push_back(file);
    }
}

void CargoCrates::add_targets(const CargoManifest& package, CargoKind kind,
                              const StringMap<std::vector<FileId>>& mains) {
    std::vector<FileId> found;
    const auto add = [&](const std::string& path) {
        const auto file = files_.find(path);
        if (file) {
            add_unique(found, *file);
        }
        return file.has_value();
    };
    const auto folder = under(package.dir, folder_of(kind));
    const auto main = under(package.dir, "src/main.rs");
    bool declared = false;
    for (const auto& target : package.targets) {
        if (target.kind != kind) {
            continue;
        }
        declared = true;
        if (!target.path.empty()) {
            add(target.path);
        } else if (kind != CargoKind::build && !add(under(folder, target.name + ".rs")) &&
                   !add(under(folder, target.name + "/main.rs")) && kind == CargoKind::bin &&
                   target.name == package.name) {
            add(main);
        }
    }
    // In the 2015 edition a target declared by hand turns discovery off.
    const auto edition = packages_.at(&package).edition;
    if (kind != CargoKind::build &&
        package.automatic.at(static_cast<std::size_t>(kind))
            .value_or(edition != CargoManifest::kFirstEdition || !declared)) {
        for (const auto file : files_.in_dir(folder)) {
            const auto path = files_.path(file);
            if (paths::extension(path) == ".rs" && !paths::basename(path).starts_with('.')) {
                add_unique(found, file);
            }
        }
        if (const auto dirs = mains.find(folder); dirs != mains.end()) {
            for (const auto file : dirs->second) {
                add_unique(found, file);
            }
        }
        if (kind == CargoKind::bin) {
            add(main);
        }
    }
    for (const auto file : found) {
        add_root(package, kind, file);
    }
}

void CargoCrates::add_crates(const CargoManifest& package, Package& out) const {
    const auto* const workspace = workspace_of(package);
    const auto library = [&](const std::string& dir) -> const Package* {
        const auto* const manifest = manifest_at(dir);
        const auto known = packages_.find(manifest);
        return manifest == nullptr || known == packages_.end() ? nullptr : &known->second;
    };
    const auto add_library = [&](CargoCrate& crate, const Package& of) {
        crate.known = true;
        if (const auto root = files_.find(of.lib)) {
            crate.doubt = crate.doubt || (!crate.roots.empty() && crate.roots.front() != *root);
            add_unique(crate.roots, *root);
        } else if (!of.lib.empty()) {
            crate.awaited.push_back(of.lib);
        }
    };
    add_library(out.crates[0][out.lib_name], out);
    for (const auto& written : package.dependencies) {
        const auto* dependency = &written;
        if (written.inherited) {
            const auto shared =
                workspace == nullptr
                    ? std::vector<CargoDependency>::const_iterator{}
                    : std::ranges::find(workspace->shared, written.key, &CargoDependency::key);
            if (workspace != nullptr && shared != workspace->shared.end()) {
                dependency = &*shared;
            }
        }
        const auto* const of = dependency->path ? library(*dependency->path) : nullptr;
        const auto name = dependency->renamed || of == nullptr || of->lib_name.empty()
                              ? CargoManifest::crate_name(dependency->key)
                              : of->lib_name;
        auto& crate = out.crates.at(written.build ? 1 : 0)[name];
        crate.known = true;
        if (of != nullptr) {
            add_library(crate, *of);
            continue;
        }
        crate.lost =
            crate.lost || dependency->path || (written.inherited && dependency == &written);
        for (const auto& patch : workspace == nullptr ? package.patches : workspace->patches) {
            const auto* const patched = patch.package == dependency->package && !dependency->path
                                            ? library(*patch.path)
                                            : nullptr;
            if (patched != nullptr) { // where its version is one that is asked for
                add_library(crate, *patched);
                crate.doubt = true;
            }
        }
    }
}

void CargoCrates::link() {
    packages_.clear();
    targets_.clear();
    roots_.clear();
    // `<dir>/x/main.rs` by <dir>: a target of several files is a directory of its own.
    StringMap<std::vector<FileId>> mains;
    for (const auto file :
         manifests_.empty() ? std::span<const FileId>{} : files_.by_basename("main.rs")) {
        mains[std::string(paths::dirname(paths::dirname(files_.path(file))))].push_back(file);
    }
    for (const auto& [dir, manifest] : manifests_) {
        if (!manifest.package) {
            continue;
        }
        Package package;
        const auto* const workspace = manifest.edition == 0 ? workspace_of(manifest) : nullptr;
        package.edition = workspace == nullptr ? manifest.edition : workspace->shared_edition;
        const auto lib = std::ranges::find(manifest.targets, CargoKind::lib, &CargoTarget::kind);
        const bool declared = lib != manifest.targets.end();
        if (declared || manifest.automatic[0].value_or(true)) {
            package.lib =
                declared && !lib->path.empty() ? lib->path : under(manifest.dir, "src/lib.rs");
        }
        package.lib_name =
            CargoManifest::crate_name(declared && !lib->name.empty() ? lib->name : manifest.name);
        packages_.emplace(&manifest, std::move(package));
    }
    for (auto& [manifest, package] : packages_) {
        if (const auto root = files_.find(package.lib)) {
            add_root(*manifest, CargoKind::lib, *root);
        }
        for (const auto kind : {CargoKind::bin, CargoKind::example, CargoKind::test,
                                CargoKind::bench, CargoKind::build}) {
            add_targets(*manifest, kind, mains);
        }
        add_crates(*manifest, package);
    }
}

void CargoCrates::link_if_stale() {
    if (!linked_) {
        link();
        linked_ = true;
    }
}

bool CargoCrates::is_root(FileId file) {
    link_if_stale();
    return targets_.contains(file);
}

std::span<const FileId> CargoCrates::roots_in(std::string_view dir) {
    link_if_stale();
    const auto found = roots_.find(dir);
    return found == roots_.end() ? std::span<const FileId>{} : found->second;
}

bool CargoCrates::proc_macros(FileId file) {
    link_if_stale();
    const auto found = targets_.find(file);
    return found != targets_.end() && std::ranges::any_of(found->second, [](const Target& t) {
               return t.kind == CargoKind::lib && t.package->proc_macro;
           });
}

std::vector<CargoCrates::Target> CargoCrates::built_as(std::string_view file,
                                                       std::span<const FileId> roots) const {
    std::vector<Target> out;
    for (const auto root : roots) {
        if (const auto found = targets_.find(root); found != targets_.end()) {
            out.insert(out.end(), found->second.begin(), found->second.end());
        }
    }
    if (const auto* const package = out.empty() ? package_of(file) : nullptr) {
        out.push_back({package, CargoKind::lib});
    }
    return out;
}

std::uint16_t CargoCrates::edition(std::string_view file, std::span<const FileId> roots) {
    link_if_stale();
    std::uint16_t out = 0;
    for (const auto& target : built_as(file, roots)) {
        const auto one = packages_.at(target.package).edition;
        if (one == 0 || (out != 0 && out != one)) {
            return 0;
        }
        out = one;
    }
    return out;
}

CargoCrate CargoCrates::named(std::string_view file, std::span<const FileId> roots,
                              std::string_view name) {
    link_if_stale();
    CargoCrate out;
    const auto targets = built_as(file, roots);
    for (auto target = targets.begin(); target != targets.end(); ++target) {
        const bool build = target->kind == CargoKind::build;
        if (std::any_of(targets.begin(), target, [&](const Target& t) {
                return t.package == target->package && (t.kind == CargoKind::build) == build;
            })) {
            continue;
        }
        const auto& crates = packages_.at(target->package).crates.at(build ? 1 : 0);
        const auto found = crates.find(name);
        if (found == crates.end()) {
            out.doubt = out.doubt || out.known;
            continue;
        }
        const auto& one = found->second;
        out.doubt = out.doubt || one.doubt || (out.known && out.roots != one.roots);
        out.known = true;
        out.lost = out.lost || one.lost;
        for (const auto root : one.roots) {
            add_unique(out.roots, root);
        }
        out.awaited.insert(out.awaited.end(), one.awaited.begin(), one.awaited.end());
    }
    return out;
}

} // namespace ulsp::analysis::resolve
