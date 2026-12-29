#include "rust_macro_blocks.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "lookup.hpp"
#include "records.hpp"

#include <algorithm>
#include <iterator>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;

RustOpaqueBlocks::RustOpaqueBlocks(std::span<const extract::Span> blocks,
                                   const std::vector<bool>& opaque,
                                   std::span<const extract::Span> modules) {
    // Blocks and modules nest. Swept in order, each one sets what holds inside it, and
    // its end gives back what held around it.
    struct Scope {
        extract::Span span;
        bool module = false;
        bool opaque = false;
    };

    std::vector<Scope> scopes;
    scopes.reserve(blocks.size() + modules.size());
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        scopes.push_back({blocks[i], false, opaque[i]});
    }
    for (const auto module : modules) {
        scopes.push_back({module, true, false});
    }
    std::ranges::sort(scopes, {}, [](const Scope& s) {
        return std::tuple{s.span.begin, ~s.span.end, !s.module};
    });
    std::vector<std::pair<std::uint32_t, std::uint32_t>> open; // end, what holds after it
    auto holds = kNone;
    const auto close_until = [&](std::uint32_t at) {
        while (!open.empty() && open.back().first <= at) {
            holds = open.back().second;
            marks_.emplace_back(open.back().first, holds);
            open.pop_back();
        }
    };
    for (const auto& scope : scopes) {
        close_until(scope.span.begin);
        open.emplace_back(scope.span.end, holds);
        holds = scope.module ? kNone : scope.opaque ? scope.span.begin : holds;
        marks_.emplace_back(scope.span.begin, holds);
    }
    close_until(kNone);
}

std::optional<std::uint32_t> RustOpaqueBlocks::around(std::uint32_t at) const {
    // The last mark at or before `at`: several at one offset, the last one counts.
    const auto after =
        std::ranges::upper_bound(marks_, at, {}, [](const auto& m) { return m.first; });
    if (after == marks_.begin() || std::prev(after)->second == kNone) {
        return std::nullopt;
    }
    return std::prev(after)->second;
}

std::optional<std::uint32_t> Lookup::rust_macro_block(std::uint32_t at) {
    ++ws_.candidates_examined;
    if (rust_opaque_ == nullptr) {
        // Once a file and batch: a type is followed into its file by a Lookup of its own.
        auto at_file = ws_.rust_opaque.find(file_);
        if (at_file == ws_.rust_opaque.end()) {
            FlatSet<Sid> consulted;
            std::vector<std::string> stems;
            auto blocks = Lookup(ws_, file_, facts_, consulted, stems).rust_opaque_blocks();
            at_file = ws_.rust_opaque
                          .emplace(file_, std::make_shared<RustOpaque>(RustOpaque{
                                              .blocks = std::move(blocks),
                                              .consulted = {consulted.begin(), consulted.end()},
                                              .stems = std::move(stems)}))
                          .first;
        }
        const auto& known = at_file->second;
        consulted_.insert(known->consulted.begin(), known->consulted.end());
        for (const auto& stem : known->stems) {
            if (rust_stems_.insert(ws_.strings.intern(stem)).second) {
                stems_.push_back(stem);
            }
        }
        rust_opaque_ = &known->blocks;
    }
    return rust_opaque_->around(at);
}

/// Which blocks may have items written into them, and the modules that start a scope of their
/// own inside one.
RustOpaqueBlocks Lookup::rust_opaque_blocks() {
    std::vector<std::pair<Sid, bool>> renamed; // asked already
    const auto is_renamed = [&](Sid name) {
        const auto seen = std::ranges::find(renamed, name, &std::pair<Sid, bool>::first);
        if (seen != renamed.end()) {
            return seen->second;
        }
        return renamed.emplace_back(name, rust_macro_renamed(name)).second;
    };
    std::vector<extract::Span> blocks;
    std::vector<bool> opaque;
    for (const auto& block : self_.macro_blocks) {
        blocks.push_back(block.span);
        opaque.push_back(block.opaque || std::ranges::any_of(block.calls, [&](Sid name) {
                             const bool known = extract::rust_known_macro(ws_.strings.str(name));
                             return (!known || is_renamed(name)) &&
                                    !rust_macro_inert(name, block.span.end - 1);
                         }));
    }
    std::vector<extract::Span> modules;
    for (std::uint32_t row = 0; row < facts_.defs.size(); ++row) {
        if (facts_.defs.kind[row] == DefKind::module) {
            modules.push_back(facts_.defs.range[row].bytes);
        }
    }
    return {blocks, opaque, modules};
}

bool Lookup::rust_macro_inert(Sid name, std::uint32_t at) {
    const auto text = ws_.strings.str(name);
    consult(text);
    // Every macro of the name, so that it does not matter which one is written nearest.
    bool any = false;
    for (const auto& e : ws_.names.by_name(name)) {
        ++ws_.candidates_examined;
        if (e.kind == DefKind::macro) {
            any = true;
            if ((rec(e.ref.file).surface().defs.modifiers[e.ref.def] & extract::modifier::inert) ==
                0) {
                return false;
            }
        }
    }
    if (!any) {
        return false; // another crate's
    }
    const auto here = std::exchange(at_, at);
    const auto found = rust_macro(text, rust_def_at(at));
    at_ = here;
    // One written below is not in scope, unless a path finds it: a crate's is meant.
    const auto in_scope = [&](SymRef macro) {
        return macro.file != file_ || self_.rust_exported(macro.def) ||
               facts_.defs.range[macro.def].bytes.begin < at;
    };
    return !found.refs.empty() && !found.external && std::ranges::all_of(found.refs, in_scope);
}

bool Lookup::rust_macro_renamed(Sid name) {
    // `println!` is the one known by that name unless a macro of its name is declared in
    // the workspace, or a `use` of this file may bring another in: one that binds the
    // name (`use tracing::info;` is the known one's) or a crate named alone (`#[macro_use]
    // extern crate`). A glob may bring in another `info!`, though none beside a `use` of
    // the known one, but never a macro of std's (rust_std_macro).
    const auto text = ws_.strings.str(name);
    consult(text);
    if (std::ranges::any_of(ws_.names.by_name(name),
                            [](const auto& e) { return e.kind == DefKind::macro; })) {
        return true;
    }
    const auto& uses = ws_.rust.uses(file_).all;
    const auto known = [&](const RustUse& use) {
        return !use.path.empty() && extract::rust_macro_crate(use.path.front()) &&
               (use.glob ? use.path.size() == 1
                         : use.path.size() == 2 && use.path.back() == text && use.bound == text);
    };
    std::vector<std::string_view> hidden; // the modules whose globs a `use` of it hides
    for (const auto& use : uses) {
        if (!use.glob && !use.in_block && !use.conditional && known(use)) {
            hidden.emplace_back(use.space);
        }
    }
    RustTrace trace;
    const auto renamed = std::ranges::any_of(uses, [&](const RustUse& use) {
        ++ws_.candidates_examined;
        if (!use.glob) {
            return use.path.size() == 1 || (use.bound == text && !known(use));
        }
        if (extract::rust_std_macro(text) || known(use) ||
            (!use.in_block && std::ranges::find(hidden, use.space) != hidden.end())) {
            return false;
        }
        const auto through = ws_.rust.through(file_, use, text, RefContext::macro, trace);
        return !through.refs.empty() || through.external;
    });
    rust_depend(trace);
    return renamed;
}

} // namespace ulsp::analysis::resolve
