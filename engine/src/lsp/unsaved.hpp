// What the index says of a file's references, for a buffer that holds another text by now. An edge
// is of a definition as it was indexed: `f()` in it may stand as it did, and the import above it
// take another `f`. So who reads the graph for such a buffer asks here what still holds, and who
// finds a definition by its name alone, with no edge, whether the text can mean it.
#ifndef ULSP_ENGINE_SRC_LSP_UNSAVED_HPP
#define ULSP_ENGINE_SRC_LSP_UNSAVED_HPP

#include "lsp/navigation.hpp"

#include <cstdint>
#include <span>
#include <stop_token>
#include <vector>

namespace ulsp::lsp::detail {

/// A reference of a buffer that means a symbol, or may.
struct LiveUse {
    std::uint32_t ref = 0;
    bool certain = false;
};

/// Where `view`, a buffer of `file` that is not the text the index read, uses `symbol`, a row of
/// the index, which has `sites` of it there. A reference that stands as it did means what it did:
/// in the same definition, written the same way, on a value of the same type, below the same
/// statements that say what its name is, while the names which the file writes come from where they
/// came from. What any other means its own text says.
std::vector<LiveUse> live_uses(Service& service, const Symbol& symbol, std::uint32_t file,
                               const DocView& view, std::span<const indexer::ReferenceSite> sites,
                               const std::stop_token& stop);

/// Of `found`, what the edges say that the reference at `cursor` of `view` means, where that is not
/// the text that was indexed: a reference that is not as it was means what its own text says, which
/// leaves out some of them and proves others. Where it leaves out all, whatever else has the name
/// is a guess. Of several that one which is as it was keeps what it meant itself: the edges are of
/// all that `source`, the node around it, writes.
void hold_to_text(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
                  std::uint32_t source, const std::stop_token& stop, std::vector<Symbol>& found);

/// The same of a name that no edge explains, where `found` are the definitions of the document that
/// it sees. One that the text leaves open is proven by its place only for a name that stands alone:
/// `open()` is the one around it, `door.open()` any.
void hold_in_sight(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
                   const std::stop_token& stop, std::vector<Symbol>& found);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_UNSAVED_HPP
