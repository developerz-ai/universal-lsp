// The language whose rules the names of a file follow. Which languages see each other's
// definitions is theirs to say (parse::LanguageRegistry::family, a plugin's
// `receivers.family`). The resolver binds a reference only within its family; every
// name-based fallback above it (the LSP's same-name guess) keeps the same boundary, so a
// Python name never lands on a YAML key or a Markdown heading.
#ifndef ULSP_ANALYSIS_RESOLVE_FAMILY_HPP
#define ULSP_ANALYSIS_RESOLVE_FAMILY_HPP

#include <string_view>

namespace ulsp::analysis::resolve {

/// A template is written in another one, ERB in Ruby and HEEx in Elixir.
constexpr std::string_view program_of(std::string_view language) noexcept {
    if (language == "erb") {
        return "ruby";
    }
    return language == "heex" ? "elixir" : language;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_FAMILY_HPP
