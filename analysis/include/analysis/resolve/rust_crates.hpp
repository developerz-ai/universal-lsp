// The crates that the Cargo.toml files of a workspace make (ADR 0026), for who has an index and not
// the resolver's workspace. Made once for a set of files; every question is then a lookup, from
// any thread.
#ifndef ULSP_ANALYSIS_RESOLVE_RUST_CRATES_HPP
#define ULSP_ANALYSIS_RESOLVE_RUST_CRATES_HPP

#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class RustCrates {
public:
    struct Source {
        FileId file; // as the caller counts them
        std::string_view path;
    };

    struct Manifest {
        std::string_view path;
        std::string_view text;
    };

    struct Named {
        std::vector<FileId> roots; // of the library, where the workspace has it
        /// A manifest has the name, and nothing that would say more is missing: with no root the
        /// crate is outside of the workspace.
        bool known = false;
        bool doubt = false; // two dependencies of the name, or `[patch]`
    };

    RustCrates(std::span<const Source> sources, std::span<const Manifest> manifests);
    ~RustCrates();
    RustCrates(const RustCrates&) = delete;
    RustCrates& operator=(const RustCrates&) = delete;
    RustCrates(RustCrates&&) = delete;
    RustCrates& operator=(RustCrates&&) = delete;

    /// The file at `path` is in a package whose manifest reads: a file that is no target's root
    /// is no crate's there, whatever it is called.
    bool packaged(std::string_view path) const;
    bool is_root(FileId file) const;
    /// It is the root of a library of procedural macros.
    bool proc_macros(FileId file) const;
    /// The root files of the targets in `dir`.
    std::vector<FileId> roots_in(std::string_view dir) const;
    std::vector<FileId> sources_in(std::string_view dir) const;
    /// All source files of this immutable snapshot, in the caller's ids.
    std::span<const FileId> sources() const;
    /// Whether the code of the file at `path`, of the crates `roots`, reads the path of a `use`
    /// from the root of its crate: the edition of 2015.
    bool paths_from_root(std::string_view path, std::span<const FileId> roots) const;
    /// Zero when the build targets do not establish a single edition.
    std::uint16_t edition(std::string_view path, std::span<const FileId> roots) const;
    /// What crate `name` is to that code.
    Named named(std::string_view path, std::span<const FileId> roots, std::string_view name) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_RUST_CRATES_HPP
