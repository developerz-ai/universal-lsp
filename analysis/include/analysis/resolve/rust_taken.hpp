// Which items the `use`s of a Rust file take by a name: the path followed module by module,
// `super`, `self` and `crate` too, through each `use` that hands it on. For who has the facts of an
// index and not the resolver's workspace. What no file here says is untold, never a guess.
#ifndef ULSP_ANALYSIS_RESOLVE_RUST_TAKEN_HPP
#define ULSP_ANALYSIS_RESOLVE_RUST_TAKEN_HPP

#include "analysis/resolve/rust_crates.hpp"
#include "analysis/resolve/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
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
    /// The `macro_rules!` of that name.
    virtual std::vector<SymRef> macros(std::string_view name) = 0;
};

struct RustTaken {
    /// By file and row; several where a type and a function have one name, or an `#[cfg]` picks.
    std::vector<SymRef> defs;
    /// Those of `defs` that a `use` on the way gives another name, whatever a later one calls them:
    /// `pub use a::till as low;` and `pub use low as till;`.
    std::vector<SymRef> renamed;
    /// What a path through them goes on in: with def == kNone the file of a `mod till;`.
    std::vector<SymRef> spaces;
    /// Or something of a crate that is not here, as a manifest says or as the toolchain has it.
    bool outside = false;
    /// Or something that nobody says: of a module that is not here, or written by a macro.
    bool untold = false;
};

/// Keeps what it works out, by module and name, for the files stay as they are: those of a
/// thousand modules that import from one are asked about at the cost of reading that one once. Of
/// one thread at a time.
class RustLinks {
public:
    /// `files` has to outlive it.
    explicit RustLinks(RustFiles& files);
    ~RustLinks();
    RustLinks(const RustLinks&) = delete;
    RustLinks& operator=(const RustLinks&) = delete;
    RustLinks(RustLinks&&) = delete;
    RustLinks& operator=(RustLinks&&) = delete;

    /// What `use` row `row` of `file` means by each `name` in it, also on the way: `till` of
    /// `use crate::till::Till`. `place`: by the one at that byte of its spec alone, for
    /// `use {a::Till, b::Till as Other}` has two.
    RustTaken taken(FileId file, std::uint32_t row, std::string_view name,
                    std::optional<std::uint32_t> place = std::nullopt);
    /// What it binds to `name`.
    RustTaken bound(FileId file, std::uint32_t row, std::string_view name);
    /// What `path` means that code writes at byte `at` of `file`, in module `module` of it (a
    /// definition; kNone: the file's own): `till::open` of a call.
    RustTaken reached(FileId file, std::uint32_t module, std::uint32_t at, std::string_view path);
    std::uint16_t edition(FileId file);

    /// How many answers it keeps.
    std::size_t kept() const noexcept;

private:
    class Walk;
    std::unique_ptr<Walk> walk_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_RUST_TAKEN_HPP
