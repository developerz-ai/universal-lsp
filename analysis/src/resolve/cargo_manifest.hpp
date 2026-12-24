// What one Cargo.toml says of names: the package and its edition, the targets it
// declares and whether others are discovered, the crates its code may name, and what
// a workspace's root shares with its members. Read as data, never by asking cargo:
// what cargo would have to evaluate (a feature, a `cfg`, a version) is not decided
// here. Paths are workspace-relative.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CARGO_MANIFEST_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CARGO_MANIFEST_HPP

#include "toml.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// What a target is built as; `build` is the build script.
enum class CargoKind : std::uint8_t { lib, bin, example, test, bench, build };

/// `[lib]`, `[[bin]]`, `[[example]]`, `[[test]]`, `[[bench]]`; name and path empty
/// where it does not say.
struct CargoTarget {
    CargoKind kind = CargoKind::lib;
    std::string name;
    std::string path;

    friend bool operator==(const CargoTarget&, const CargoTarget&) = default;
};

struct CargoDependency {
    /// The name the manifest gives it, which code spells with `_` for `-`.
    std::string key;
    /// `package = "real-name"`, else the key.
    std::string package;
    bool renamed = false;
    /// `workspace = true`: the workspace's root says what it is.
    bool inherited = false;
    /// The directory of its package; none for a registry's or a git one, and for a
    /// path out of this workspace.
    std::optional<std::string> path;
    /// In `[build-dependencies]`: the build script's own.
    bool build = false;

    friend bool operator==(const CargoDependency&, const CargoDependency&) = default;
};

struct CargoManifest {
    /// The edition of a package that names none.
    static constexpr std::uint16_t kFirstEdition = 2015;

    std::string dir;
    /// It did not read: what it declares is not known.
    bool unknown = false;

    /// A `[package]`; without one, only a workspace's root.
    bool package = false;
    /// 0 when it is the workspace's to say.
    std::uint16_t edition = kFirstEdition;
    std::string name;
    /// `[package] workspace = ".."`.
    std::optional<std::string> workspace;
    /// `autolib`, `autobins`, ... by CargoKind.
    std::array<std::optional<bool>, 5> automatic;
    /// `[lib] proc-macro = true`: its public functions may be macros.
    bool proc_macro = false;
    std::vector<CargoTarget> targets;
    std::vector<CargoDependency> dependencies;

    /// A `[workspace]`: what its members inherit, and what it leaves out.
    bool root = false;
    std::uint16_t shared_edition = 0;
    std::vector<std::string> members;
    std::vector<std::string> exclude;
    std::vector<CargoDependency> shared;
    /// `[patch.<registry>]` entries with a path.
    std::vector<CargoDependency> patches;

    /// The name a crate has in code: `my-crate` is `my_crate`.
    static std::string crate_name(std::string_view name);

    friend bool operator==(const CargoManifest&, const CargoManifest&) = default;
};

CargoManifest read_cargo_manifest(std::string_view dir, const TomlValue& document);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CARGO_MANIFEST_HPP
