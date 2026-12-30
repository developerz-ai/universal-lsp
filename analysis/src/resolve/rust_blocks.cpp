#include "rust_blocks.hpp"

#include "cargo_manifest.hpp"
#include "records.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::kNone;
using extract::RefContext;

RustBlocks::From RustBlocks::from(const RustUse& use) const {
    constexpr std::size_t longest = 32; // nobody chains `use`s like this
    // Before 2018 the path of a `use` starts at the crate's root.
    if (!use.in_block || use.of_crate || use.path.empty() ||
        in_.ws_.rust.edition(in_.file_) == CargoManifest::kFirstEdition) {
        return From::module;
    }
    const auto first = in_.ws_.strings.find(use.path.front());
    if (!first) {
        return From::module;
    }
    const auto at = in_.facts_.imports.range[use.row].bytes.begin;
    const auto& uses = in_.ws_.rust.uses(in_.file_);
    std::size_t bound = 0;
    uses.named.around(*first, at, [&](const auto& entry) {
        const auto& other = uses.all[entry.row];
        bound += other.in_block && other.space == use.space && other.row != use.row &&
                         std::ranges::find(without_, other.row) == without_.end()
                     ? 1U
                     : 0U;
        return bound < 2;
    });
    const auto& defs = in_.facts_.defs;
    const bool item = std::ranges::any_of(in_.self_.by_name.find(*first), [&](std::uint32_t row) {
        const auto parent = defs.parent[row];
        return parent != kNone && extract::callable(defs.kind[parent]) &&
               defs.range[parent].bytes.begin <= at && at < defs.range[parent].bytes.end &&
               accepts(RefContext::type, defs.kind[row]);
    });
    if (bound == 0 && !item) {
        return From::module;
    }
    // One `use` leads to one other: a name costs no more than the chain is long.
    const bool followed = bound < 2 && without_.size() < longest && (!use.glob || without_.empty());
    return followed ? From::block : From::unknown;
}

RustFound RustBlocks::start(const RustUse& use, RustNeed need) {
    std::vector<std::uint32_t> without(without_.begin(), without_.end());
    without.push_back(use.row);
    Lookup there(in_.ws_, in_.file_, in_.facts_, in_.consulted_, in_.stems_);
    there.at_ = in_.facts_.imports.range[use.row].bytes.begin;
    return there.rust_visible(use.path.front(), need, there.rust_def_at(there.at_), without);
}

RustFound RustBlocks::used(const RustUse& use, std::string_view text, RustNeed need,
                           RustTrace& trace) {
    auto& rust = in_.ws_.rust;
    const RustSpace here{in_.file_, use.space};
    const auto of_module = [&] {
        return use.glob ? rust.through(in_.file_, use, text, need, trace)
                        : rust.used(here, use, need, trace);
    };
    const auto where = from(use);
    const bool whole = use.path.size() == 1 && !use.glob; // `use a as b;`
    const auto first = where == From::block ? start(use, whole ? need : std::nullopt) : RustFound{};
    if (first.refs.empty() && !first.external) { // the block does not have it after all
        auto found = of_module();
        found.doubt = found.doubt || where == From::unknown;
        return found;
    }
    auto found = first;
    if (!whole) {
        found = rust.walk(first, std::span(use.path).subspan(1), use.glob ? std::nullopt : need,
                          here, trace);
        found.external = first.external || found.refs.empty();
    }
    if (use.glob) {
        found = rust.shown(std::move(found), here, text, need, trace);
    }
    if (rust.edition(in_.file_) == 0) { // no manifest says which of the two
        found.add(of_module());
        found.doubt = true;
    }
    return found;
}

RustFound RustBlocks::files(const RustUse& use, RustTrace& trace) {
    auto& rust = in_.ws_.rust;
    const auto where = from(use);
    auto found = rust.files(
        in_.file_, use,
        where == From::block ? std::optional(start(use, std::nullopt)) : std::nullopt, trace);
    found.doubt = found.doubt || where == From::unknown ||
                  (where == From::block && rust.edition(in_.file_) == 0);
    return found;
}

} // namespace ulsp::analysis::resolve
