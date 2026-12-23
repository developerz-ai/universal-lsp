// Names that say two things in one word: a JSX tag, which is an entry of the interface of
// elements whatever variable has its name, and a name in a pattern, which binds a variable
// and reads what the pattern takes apart. Only a jump to a definition leaves the variable for
// what is read: its rename and its references are the variable's (navigation.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_PATTERNS_HPP
#define ULSP_ENGINE_SRC_LSP_PATTERNS_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <vector>

namespace ulsp::lsp::detail {

/// The entries that `member` means: `p` in each interface `IntrinsicElements`. Certain when
/// there is one; none when the workspace has none.
std::vector<Symbol> entries(Service& service, const ViewPtr& view,
                            const analysis::parse::LocalNames::Member& member,
                            const std::stop_token& stop);

/// Where a jump from the cursor goes: at a name in a pattern to the field or the variable it
/// is read from, when that is known; else what resolve() says.
std::vector<Symbol> goes_to(Service& service, const ViewPtr& view, const Cursor& cursor,
                            const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_PATTERNS_HPP
