// A `use` in a block of a Rust function: its path starts where it stands, as any other in the block
// does, at another `use` of it or at an item of it (`use crate::a; use a::f;`), or at what a glob
// of it shows (`use crate::all::*; use a::f;`). A name that a glob and what is around the block
// both have, each another thing, rustc refuses there (E0659), and it is either here.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_BLOCKS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_BLOCKS_HPP

#include "lookup.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

class RustBlocks {
public:
    /// `without`: rows of the imports that are being read, one for the other.
    explicit RustBlocks(Lookup& in, std::span<const std::uint32_t> without = {})
        : in_(in), without_(without) {}

    /// What `text` is by `use`: the name that it binds, or one that its glob shows.
    RustFound used(const RustUse& use, std::string_view text, RustNeed need, RustTrace& trace);
    /// The files `use` goes through: the last module it names.
    RustFound files(const RustUse& use, RustTrace& trace);

private:
    /// What says what the first name of a `use` is: its module, its block, or the globs of the
    /// blocks around it, where they show it, else its module. Unknown: several of one block, one
    /// that some builds have in front of one further out, or a chain too long to follow.
    enum class From : std::uint8_t { module, block, globs, unknown };

    /// `need`: what the first name is wanted as, a function too where it is all of the path.
    From from(const RustUse& use, RustNeed need) const;
    /// What that name, wanted as `need`, is in the block.
    RustFound start(const RustUse& use, RustNeed need);
    /// What it is by the globs: those of the blocks around it, up to the first that shows it in
    /// every build.
    RustFound shown(const RustUse& use, RustNeed need, RustTrace& trace);
    /// `without_`, and `use`.
    std::vector<std::uint32_t> without(const RustUse& use) const;

    Lookup& in_;
    std::span<const std::uint32_t> without_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_BLOCKS_HPP
