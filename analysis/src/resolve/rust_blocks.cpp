#include "rust_blocks.hpp"

#include "cargo_manifest.hpp"
#include "records.hpp"
#include "rust_kinds.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::kNone;
using extract::RefContext;

namespace {

/// `crate::a`, `self::a`, `super::a`, `::a`: a path that says itself where it starts.
bool rooted(std::string_view first) {
    return first.empty() || first == "crate" || first == "self" || first == "super";
}

} // namespace

RustBlocks::From RustBlocks::from(const RustUse& use, RustNeed need) const {
    constexpr std::size_t longest = 32; // nobody chains `use`s like this
    // Before 2018 the path of a `use` starts at the crate's root.
    if (!use.in_block || use.of_crate || use.path.empty() || rooted(use.path.front()) ||
        in_.ws_.rust.edition(in_.file_) == CargoManifest::kFirstEdition) {
        return From::module;
    }
    const auto at = in_.facts_.imports.range[use.row].bytes.begin;
    const auto& uses = in_.ws_.rust.uses(in_.file_);
    const auto beside = [&](const RustUse& other) {
        return other.in_block && other.space == use.space && other.row != use.row &&
               std::ranges::find(without_, other.row) == without_.end();
    };
    std::size_t bound = 0;
    auto block = kNone; // the innermost that binds the name in every build: it hides those around
    bool item = false;
    if (const auto first = in_.ws_.strings.find(use.path.front())) {
        uses.named.around(*first, at, [&](const auto& entry) {
            const auto& other = uses.all[entry.row];
            if (block != kNone && entry.begin != block) {
                return false;
            }
            if (beside(other)) {
                ++bound;
                block = other.conditional ? block : entry.begin;
            }
            return bound < 2;
        });
        const auto& defs = in_.facts_.defs;
        item = std::ranges::any_of(in_.self_.by_name.find(*first), [&](std::uint32_t row) {
            const auto parent = defs.parent[row];
            const auto kind = defs.kind[row];
            const auto its = in_.facts_.block_of(row); // no other block sees it
            return parent != kNone && extract::callable(defs.kind[parent]) &&
                   defs.range[parent].bytes.begin <= at && at < defs.range[parent].bytes.end &&
                   (its.empty() || (its.begin <= at && at < its.end)) &&
                   kind != extract::DefKind::macro &&
                   (need ? rust_accepts(*need, kind) : accepts(RefContext::type, kind));
        });
    }
    // One `use` leads to one other: a name costs no more than the chain is long. A glob that is
    // asked for the start of another `use` is not followed further.
    const bool followed = without_.size() < longest && (!use.glob || without_.empty());
    if (bound == 0 && !item) {
        bool glob = false; // else nothing but the module has the name
        uses.globs.around(0, at, [&](const auto& entry) {
            glob = beside(uses.all[entry.row]);
            return !glob && uses.all[entry.row].in_block; // those of the module are further out
        });
        return glob && followed ? From::globs : From::module;
    }
    return followed && bound < 2 ? From::block : From::unknown;
}

std::vector<std::uint32_t> RustBlocks::without(const RustUse& use) const {
    std::vector<std::uint32_t> out(without_.begin(), without_.end());
    out.push_back(use.row);
    return out;
}

RustFound RustBlocks::start(const RustUse& use, RustNeed need) {
    Lookup there(in_.ws_, in_.file_, in_.facts_, in_.consulted_, in_.stems_);
    there.at_ = in_.facts_.imports.range[use.row].bytes.begin;
    return there.rust_visible(use.path.front(), need, there.rust_def_at(there.at_), without(use));
}

RustFound RustBlocks::shown(const RustUse& use, RustNeed need, RustTrace& trace) {
    std::size_t left = 16; // more globs than anybody opens in a block: what those have is not told
    const auto rows = without(use);
    RustBlocks others(in_, rows);
    const auto& uses = in_.ws_.rust.uses(in_.file_);
    RustFound out;
    auto block = kNone;
    bool settled = false; // in every build: it hides what the blocks around show
    uses.globs.around(0, in_.facts_.imports.range[use.row].bytes.begin, [&](const auto& entry) {
        const auto& glob = uses.all[entry.row];
        if (left == 0 || !glob.in_block || (entry.begin != block && settled)) {
            return false;
        }
        block = entry.begin;
        if (glob.space == use.space && std::ranges::find(rows, glob.row) == rows.end()) {
            auto found = others.used(glob, use.path.front(), need, trace);
            found.absent = found.absent || glob.conditional;
            settled = settled || (!found.refs.empty() && !found.absent);
            out.add(found);
            --left;
        }
        return true;
    });
    return out;
}

RustFound RustBlocks::used(const RustUse& use, std::string_view text, RustNeed need,
                           RustTrace& trace) {
    auto& rust = in_.ws_.rust;
    const RustSpace here{in_.file_, use.space};
    const auto of_module = [&] {
        return use.glob ? rust.through(in_.file_, use, text, need, trace)
                        : rust.used(here, use, need, trace);
    };
    const bool whole = use.path.size() == 1 && !use.glob; // `use a as b;`
    const auto of_first = whole ? need : std::nullopt;
    const auto where = from(use, of_first);
    auto first = where == From::block   ? start(use, of_first)
                 : where == From::globs ? shown(use, of_first, trace)
                                        : RustFound{};
    if (where == From::globs) {
        first.external = false; // one that is not here says nothing of what is around the block
    }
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
    } else if (where == From::globs) {
        if (const auto around = of_module(); !around.refs.empty() && around.refs != found.refs) {
            found.add(around);
            found.doubt = true;
        }
    }
    return found;
}

RustFound RustBlocks::files(const RustUse& use, RustTrace& trace) {
    auto& rust = in_.ws_.rust;
    const auto where = from(use, std::nullopt);
    std::optional<RustFound> first;
    if (where == From::block) {
        if (auto found = start(use, std::nullopt); !found.refs.empty() || found.external) {
            first = std::move(found); // else the block does not have it after all
        }
    } else if (where == From::globs) {
        if (auto found = shown(use, std::nullopt, trace); !found.refs.empty()) {
            first = std::move(found);
        }
    }
    auto found = rust.files(in_.file_, use, first, trace);
    found.doubt = found.doubt || where == From::unknown || (first && rust.edition(in_.file_) == 0);
    if (first && where == From::globs) {
        const auto around = rust.files(in_.file_, use, std::nullopt, trace);
        found.doubt = found.doubt || (!around.refs.empty() && around.refs != found.refs);
    }
    return found;
}

} // namespace ulsp::analysis::resolve
