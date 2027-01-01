// The names by which a document writes what is called otherwise where it is declared. An import may
// say the name (`import { open as start }`), and it may not: `import Parent from "./base"` takes
// whatever that module has as its default, and `import { Q } from "./bridge"` what a module in
// between calls `Q`. Who looks through a text for the name alone passes over those.
#ifndef ULSP_ENGINE_SRC_LSP_OTHER_NAMES_HPP
#define ULSP_ENGINE_SRC_LSP_OTHER_NAMES_HPP

#include "lsp/asked.hpp"
#include "lsp/navigation.hpp"

#include <set>
#include <string_view>

namespace ulsp::lsp::detail {

/// The names by which `facts` may write what is called `name`, as far as its imports say so: that,
/// and those they give it.
std::set<std::string_view> names_in(const FileFacts& facts, std::string_view name);

/// The names by which the document of `ask` may write `symbol`; none where it does not. Those of
/// names_in(), and of a script and of Python each of `used` that an import binds to it by whatever
/// name: its module is followed as a jump follows it, and only where it may hand on `symbol`.
std::set<std::string_view> names_of(Asked& ask, const Symbol& symbol,
                                    const std::set<std::string_view>& used);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_OTHER_NAMES_HPP
