// What a name means of the definitions of its own document that it has in sight, where no index has
// looked: a file that was never saved, one in no folder, a definition that was typed since. To
// stand in the scope of a definition proves it for a name that stands alone. What is called on
// something, `other.veer()`, means the `veer` of what that is, and the one in sight only where the
// text says that it is of that very scope: `this.veer()`, `Quay.veer()`, `quay.veer()` of a
// `quay = new Quay()`.
#ifndef ULSP_ENGINE_SRC_LSP_IN_SIGHT_HPP
#define ULSP_ENGINE_SRC_LSP_IN_SIGHT_HPP

#include "lsp/asked.hpp"

#include <vector>

namespace ulsp::lsp::detail {

/// `found`: definitions of `ask`'s document that the name at `cursor` has in sight. What is not
/// proven to be meant is a guess, beside whatever else has the name; or it goes, for what the value
/// in front of the name is known to have.
void hold_to_sight(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_IN_SIGHT_HPP
