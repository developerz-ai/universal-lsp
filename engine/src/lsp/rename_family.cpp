#include "lsp/rename_family.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/index/queries.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/typed_kin.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

/// The methods of the index that are renamed with `symbol`, itself first; none where it has not
/// that one.
indexer::NameFamily family_of(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return {};
    }
    auto family = indexer::name_family(*symbol.snap, symbol.snap->row_node(symbol.row),
                                       name_scan(service, symbol, 0, stop));
    // A base that only may declare the method does not stop an editor: it would rename no
    // method of a class with a framework's base. The MCP tool, which can be told to go on, says so.
    const auto outside =
        std::ranges::find(family.outside, true, &indexer::NameFamily::Outside::said);
    if (outside != family.outside.end()) {
        const auto v = indexer::view(*symbol.snap, outside->node);
        refuse("rename of `" + symbol.name + "` refused: " + v.name + " (" + v.path + ":" +
                   std::to_string(v.line) + ") overrides a method of " +
                   (outside->base.empty() ? "a base" : "`" + outside->base + "`") +
                   " that is not indexed; nothing was changed",
               "keep the name, or use the MCP rename tool with allow_heuristic if no library "
               "declares it");
    }
    return family;
}

/// Whether `symbol`, which only its document has, says there that it is another's: by the word
/// `override`, in Rust by the trait of its `impl`.
bool says_it_overrides(const Symbol& symbol, const std::stop_token& stop) {
    const auto& facts = symbol.view->facts(stop);
    return (facts.defs.modifiers[symbol.def] & analysis::extract::modifier::override_) != 0 ||
           (facts.language == "rust" && !facts.receiver_of(symbol.def).empty() &&
            analysis::extract::callable(facts.defs.kind[symbol.def]));
}

/// While each of `typed`, all there is of a symbol, says that it overrides one, and nobody knows
/// which: `public override string ToString()` of C# is run by that name.
void refuse_unknown_base(const std::vector<Symbol>& typed, const std::stop_token& stop) {
    const auto overrides = [&](const Symbol& each) {
        return each.view && each.def != kNone && says_it_overrides(each, stop);
    };
    if (!typed.empty() && std::ranges::all_of(typed, overrides)) {
        refuse("rename of `" + typed.front().name +
                   "` refused: it overrides a method of a base that is not indexed; nothing was "
                   "changed",
               "keep the name, or edit it by hand if no library declares it");
    }
}

} // namespace

std::vector<Symbol> RenameFamily::all(Service& service, const std::stop_token& stop) const {
    std::vector<Symbol> out;
    if (symbol.row != kNoRow || typed.empty()) {
        out.push_back(symbol);
    }
    for (std::size_t i = 1; i < indexed.nodes.size(); ++i) {
        const auto row = symbol.snap->graph().ref(indexed.nodes[i]).row;
        out.push_back(symbol_for_row(service, symbol.folder, symbol.snap, row, true, stop));
    }
    out.insert(out.end(), typed.begin(), typed.end());
    return out;
}

RenameFamily rename_family(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    RenameFamily out{symbol, family_of(service, symbol, stop), {}};
    const bool fresh = !symbol.snap || symbol.row == kNoRow;
    const auto snap = !fresh          ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (!snap) {
        return out;
    }
    if (fresh) {
        out.typed.push_back(symbol);
    }
    // One that was typed may lead to others of the index, and those to more that were typed.
    for (;;) {
        TypedKin kin = typed_kin(service, snap, out.all(service, stop), stop);
        refuse_typed(symbol.name, kin.perhaps);
        std::vector<std::uint32_t> nodes;
        bool more = false;
        for (Symbol& each : kin.its) {
            if (each.row == kNoRow) {
                out.typed.push_back(std::move(each));
                continue;
            }
            nodes.push_back(snap->row_node(each.row));
            if (out.symbol.row == kNoRow) {
                out.symbol = std::move(each);
                out.indexed = family_of(service, out.symbol, stop);
                more = true;
            }
        }
        if (!nodes.empty()) {
            more |= indexer::take_in(*snap, out.indexed, nodes,
                                     name_scan(service, out.symbol, 0, stop));
        }
        if (!more) {
            if (out.symbol.row == kNoRow) {
                refuse_unknown_base(out.typed, stop);
            }
            return out;
        }
    }
}

} // namespace ulsp::lsp::detail
