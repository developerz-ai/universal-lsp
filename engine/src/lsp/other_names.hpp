// The names by which a document writes what is called otherwise where it is declared. An import may
// say the name (`import { open as start }`), and it may not: `import Parent from "./base"` takes
// whatever that module has as its default, and `import { Q } from "./bridge"` what a module in
// between calls `Q`. A language may spell a use otherwise as well. Who looks through a text for the
// name alone passes over those.
#ifndef ULSP_ENGINE_SRC_LSP_OTHER_NAMES_HPP
#define ULSP_ENGINE_SRC_LSP_OTHER_NAMES_HPP

#include "lsp/asked.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <set>
#include <string_view>

namespace ulsp::lsp::detail {

/// What the code of `language` has where it uses what is called `name`: `level` for Ruby's
/// `level=`, which `till.level = 1` calls, and `q` for Elixir's `sigil_q`, which `~q(bar)` does.
std::string_view spelling(std::string_view name, std::string_view language);

/// Whether `text`, of `language`, may use what is called `name`: a cheap look before its facts.
bool may_use(std::string_view text, std::string_view name, std::string_view language);

/// Whether reference `ref` gives something to a member, `till.level = 1`, in Ruby, where that calls
/// a method.
bool sets(const FileFacts& facts, std::uint32_t ref);

/// Whether reference `ref` writes what is called `name`, as indexer::FileRefs::of_name() has it.
bool writes(const FileFacts& facts, std::uint32_t ref, std::string_view name);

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
