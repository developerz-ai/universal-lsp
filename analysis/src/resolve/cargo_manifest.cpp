#include "cargo_manifest.hpp"

#include "paths.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using Kind = TomlValue::Kind;

/// `path` as `dir` has it; none when it leaves the workspace.
std::optional<std::string> inside(std::string_view dir, std::string_view path) {
    if (path.starts_with('/') || path.empty()) {
        return std::nullopt;
    }
    return paths::join(dir, path);
}

std::uint16_t edition_of(const TomlValue& package) {
    if (package.bool_at({"edition", "workspace"}, false)) {
        return 0;
    }
    const auto text = package.string_at({"edition"});
    std::uint16_t year = CargoManifest::kFirstEdition;
    std::from_chars(text.data(), text.data() + text.size(), year);
    return year;
}

std::vector<std::string> strings(const TomlValue* list) {
    std::vector<std::string> out;
    for (const auto& item : list == nullptr ? std::vector<TomlValue>{} : list->items) {
        if (item.kind == Kind::string) {
            out.push_back(item.text);
        }
    }
    return out;
}

/// The entries of a dependency table. `build`: the build script's.
void dependencies(const TomlValue* table, std::string_view dir, bool build,
                  std::vector<CargoDependency>& out) {
    if (table == nullptr || table->kind != Kind::table) {
        return;
    }
    for (std::size_t i = 0; i < table->keys.size(); ++i) {
        const auto& value = table->items[i]; // a version, or a table that says more
        CargoDependency d;
        d.key = table->keys[i];
        d.package = value.string_at({"package"});
        d.renamed = !d.package.empty();
        d.package = d.renamed ? d.package : d.key;
        d.inherited = value.bool_at({"workspace"}, false);
        d.path = inside(dir, value.string_at({"path"}));
        d.build = build;
        out.push_back(std::move(d));
    }
}

/// Every dependency table of `in`: a manifest's root, or a `[target.<cfg>]` of it.
void dependency_tables(const TomlValue& in, std::string_view dir,
                       std::vector<CargoDependency>& out) {
    for (const std::string_view table : {"dependencies", "dev-dependencies", "dev_dependencies"}) {
        dependencies(in.at({table}), dir, false, out);
    }
    for (const std::string_view table : {"build-dependencies", "build_dependencies"}) {
        dependencies(in.at({table}), dir, true, out);
    }
}

void read_package(const TomlValue& document, CargoManifest& out) {
    const auto& package = *document.at({"package"});
    out.package = true;
    out.name = package.string_at({"name"});
    out.edition = edition_of(package);
    out.workspace = inside(out.dir, package.string_at({"workspace"}));

    constexpr std::array<std::pair<std::string_view, std::string_view>, 5> kinds{
        {{"lib", "autolib"},
         {"bin", "autobins"},
         {"example", "autoexamples"},
         {"test", "autotests"},
         {"bench", "autobenches"}}};
    for (std::size_t k = 0; k < kinds.size(); ++k) {
        const auto [table, automatic] = kinds.at(k);
        if (const auto* const flag = package.at({automatic}); flag != nullptr) {
            out.automatic.at(k) = flag->truth;
        }
        const auto add = [&](const TomlValue& target) {
            const auto path = target.string_at({"path"});
            out.targets.push_back({.kind = static_cast<CargoKind>(k),
                                   .name = std::string(target.string_at({"name"})),
                                   .path = inside(out.dir, path).value_or(std::string{})});
        };
        const auto* const declared = document.at({table});
        if (declared != nullptr && declared->kind == Kind::table) {
            add(*declared); // `[lib]`
            out.proc_macro = out.proc_macro || declared->bool_at({"proc-macro"}, false) ||
                             declared->bool_at({"proc_macro"}, false);
        } else if (declared != nullptr) {
            std::ranges::for_each(declared->items, add);
        }
    }
    // `build = "gen.rs"`; `false` for none; else build.rs where it is there.
    const auto* const build = package.at({"build"});
    if (build == nullptr || build->kind != Kind::boolean || build->truth) {
        const auto path = package.string_at({"build"});
        out.targets.push_back(
            {.kind = CargoKind::build,
             .name = {},
             .path = inside(out.dir, path.empty() ? "build.rs" : path).value_or(std::string{})});
    }
    dependency_tables(document, out.dir, out.dependencies);
    if (const auto* const targets = document.at({"target"}); targets != nullptr) {
        for (const auto& target : targets->items) { // `[target.'cfg(unix)'.dependencies]`
            dependency_tables(target, out.dir, out.dependencies);
        }
    }
}

} // namespace

std::string CargoManifest::crate_name(std::string_view name) {
    std::string out(name);
    std::ranges::replace(out, '-', '_');
    return out;
}

CargoManifest read_cargo_manifest(std::string_view dir, const TomlValue& document) {
    CargoManifest out;
    out.dir = dir;
    if (const auto* const package = document.at({"package"});
        package != nullptr && package->kind == Kind::table) {
        read_package(document, out);
    }
    if (const auto* const workspace = document.at({"workspace"}); workspace != nullptr) {
        out.root = true;
        out.members = strings(workspace->at({"members"}));
        out.exclude = strings(workspace->at({"exclude"}));
        if (const auto* const shared = workspace->at({"package"});
            shared != nullptr && shared->at({"edition"}) != nullptr) {
            out.shared_edition = edition_of(*shared);
        }
        dependencies(workspace->at({"dependencies"}), dir, false, out.shared);
    }
    if (const auto* const patch = document.at({"patch"}); patch != nullptr) {
        for (const auto& registry : patch->items) {
            dependencies(&registry, dir, false, out.patches);
        }
        std::erase_if(out.patches, [](const CargoDependency& d) { return !d.path; });
    }
    return out;
}

} // namespace ulsp::analysis::resolve
