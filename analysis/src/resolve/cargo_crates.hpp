// The crates of the workspace as its Cargo.toml files make them: which files are the
// root of a target, declared or discovered as cargo discovers them, and which crate a
// name is to the code of a package (its own library, a path dependency, through
// `workspace = true` and `package =`). ADR 0026.
//
// Never a guess: a crate of a registry is known and outside, one `[patch]` may put a
// path in place of is in doubt, a manifest that does not read decides nothing.
//
// Linked to the files once per change, before the next question: loading N manifests
// is linear, not N relinks.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CARGO_CRATES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CARGO_CRATES_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "cargo_manifest.hpp"
#include "engine/core/error.hpp"
#include "file_set.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// What a name is among the crates some code may name.
struct CargoCrate {
    /// The library's root file, where the workspace has it.
    std::vector<FileId> roots;
    /// Where one would be that is not there (yet).
    std::vector<std::string> awaited;
    /// A manifest has the name: with no root, the crate is outside.
    bool known = false;
    /// But for what is not read here: the manifest of its path, or the workspace's that says more.
    bool lost = false;
    /// `[patch]`, or two dependencies of one name, decide which one it is.
    bool doubt = false;
};

class CargoCrates {
public:
    explicit CargoCrates(const FileSet& files) : files_(files) {}

    CargoCrates(const CargoCrates&) = delete;
    CargoCrates& operator=(const CargoCrates&) = delete;
    CargoCrates(CargoCrates&&) = delete;
    CargoCrates& operator=(CargoCrates&&) = delete;
    ~CargoCrates() = default;

    /// Cargo.toml.
    static bool is_config(std::string_view path) noexcept;

    /// Replaces the manifest at `path`; false when nothing read here changed (a
    /// version, a feature). One that does not read is kept as a manifest of unknown
    /// content and fails with ConfigError.
    core::Result<bool> set(std::string_view path, std::string_view content);
    void remove(std::string_view path);

    /// A file came or went: a target may have.
    void files_changed() noexcept { linked_ = false; }

    /// `file` is a target's root.
    bool is_root(FileId file);
    /// The targets' root files in `dir`, build scripts among them.
    std::span<const FileId> roots_in(std::string_view dir);
    /// `file` is the root of a library of procedural macros.
    bool proc_macros(FileId file);

    /// `file` is in a package whose manifest reads: what is no target's root there is
    /// no crate's.
    bool packaged(std::string_view file) const { return package_of(file) != nullptr; }

    /// The edition of the code of `file`, built as the targets `roots`; 0 when no
    /// manifest here says.
    std::uint16_t edition(std::string_view file, std::span<const FileId> roots);

    /// What crate `name` is to the code of `file`, built as the targets `roots`.
    CargoCrate named(std::string_view file, std::span<const FileId> roots, std::string_view name);

private:
    /// A package's library, and the crates its code names, by name: [1] those of its
    /// build script, [0] those of every other target.
    struct Package {
        std::string lib;      // its root file
        std::string lib_name; // in code
        std::uint16_t edition = 0;
        std::array<StringMap<CargoCrate>, 2> crates;
    };

    struct Target {
        const CargoManifest* package = nullptr;
        CargoKind kind = CargoKind::lib;
    };

    using Manifests = std::map<std::string, CargoManifest, std::less<>>; // by directory

    void link();
    void link_if_stale();
    /// The files of the targets of `package`, as `kind`.
    void add_targets(const CargoManifest& package, CargoKind kind,
                     const StringMap<std::vector<FileId>>& mains);
    void add_root(const CargoManifest& package, CargoKind kind, FileId file);
    void add_crates(const CargoManifest& package, Package& out) const;
    /// The nearest manifest at or above `file` that has a package; null when there is
    /// none, or one that did not read is nearer.
    const CargoManifest* package_of(std::string_view file) const;
    const CargoManifest* manifest_at(std::string_view dir) const;
    /// The root of the workspace `package` is in: itself, the one it names, or the
    /// nearest above that does not exclude it. Null when it is not here.
    const CargoManifest* workspace_of(const CargoManifest& package) const;
    /// The packages `roots` are of, and whether as the build script; the one around
    /// `file` when no root is known.
    std::vector<Target> built_as(std::string_view file, std::span<const FileId> roots) const;

    const FileSet& files_;
    Manifests manifests_;
    std::map<const CargoManifest*, Package> packages_;
    FlatMap<FileId, std::vector<Target>> targets_; // by root file
    StringMap<std::vector<FileId>> roots_;         // by directory
    bool linked_ = true;                           // the three above reflect the rest
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CARGO_CRATES_HPP
