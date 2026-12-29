// Which items the `use`s of a Rust file take by a name: the path followed module by module,
// `super`, `self` and `crate` too, through each `use` that hands it on. For who has the facts of an
// index and not the resolver's workspace. What no file here says is untold, never a guess.
#ifndef ULSP_ANALYSIS_RESOLVE_RUST_TAKEN_HPP
#define ULSP_ANALYSIS_RESOLVE_RUST_TAKEN_HPP

#include "analysis/resolve/rust_crates.hpp"
#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// The files of who asks.
class RustFiles {
public:
    RustFiles() = default;
    RustFiles(const RustFiles&) = delete;
    RustFiles& operator=(const RustFiles&) = delete;
    RustFiles(RustFiles&&) = delete;
    RustFiles& operator=(RustFiles&&) = delete;
    virtual ~RustFiles() = default;

    /// Null: no file of Rust.
    virtual const extract::FileFacts* facts(FileId file) = 0;
    virtual std::string_view path(FileId file) = 0;
    virtual std::optional<FileId> file(std::string_view path) = 0;
    virtual const RustCrates& crates() = 0;
    /// The `#[macro_export]` macros of that name.
    virtual std::vector<SymRef> exported_macros(std::string_view name) = 0;
};

struct RustTaken {
    /// By file and row; several where a type and a function have one name, or an `#[cfg]` picks.
    std::vector<SymRef> defs;
    /// What a path through them goes on in: with def == kNone the file of a `mod till;`.
    std::vector<SymRef> spaces;
    bool outside = false; // or something of a crate that is not here
    /// Or something that nobody says: of a module that is not here, or written by a macro.
    bool untold = false;
};

/// What `use` row `row` of `file` means by each `name` in it, also on the way: `till` of
/// `use crate::till::Till`. `place`: by the one at that byte of its spec alone, for
/// `use {a::Till, b::Till as Other}` has two.
RustTaken rust_taken(RustFiles& files, FileId file, std::uint32_t row, std::string_view name,
                     std::optional<std::uint32_t> place = std::nullopt);
/// What it binds to `name`.
RustTaken rust_bound(RustFiles& files, FileId file, std::uint32_t row, std::string_view name);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_RUST_TAKEN_HPP
