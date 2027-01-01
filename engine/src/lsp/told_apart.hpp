// Which of several definitions of one name in one scope a place means: JavaScript has a static
// `veer` beside the one of the instances, Java a field `total` beside two methods of the name.
#ifndef ULSP_ENGINE_SRC_LSP_TOLD_APART_HPP
#define ULSP_ENGINE_SRC_LSP_TOLD_APART_HPP

#include "lsp/asked.hpp"
#include "lsp/navigation.hpp"

#include <vector>

namespace ulsp::lsp::detail {

/// `found`: definitions of `ask`'s document that the name at `cursor` may mean by the scope they
/// are in. Leaves those that the place can mean, by what it is asked of and by what it passes;
/// where they are more than one definition, none is certain.
void tell_apart(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_TOLD_APART_HPP
