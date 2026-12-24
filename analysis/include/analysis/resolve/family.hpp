// Which languages see each other's definitions. The resolver binds a
// reference only within its family; every name-based fallback above it (the
// LSP's same-name guess) keeps the same boundary, so a Python name never
// lands on a YAML key or a Markdown heading.
#ifndef ULSP_ANALYSIS_RESOLVE_FAMILY_HPP
#define ULSP_ANALYSIS_RESOLVE_FAMILY_HPP

#include <string_view>

namespace ulsp::analysis::resolve {

/// Languages that see each other's definitions: ts/tsx/js, c/cpp. Others are
/// their own family.
constexpr std::string_view family(std::string_view language) noexcept {
    if (language == "typescript" || language == "tsx" || language == "javascript") {
        return "js";
    }
    if (language == "c" || language == "cpp") {
        return "c";
    }
    return language;
}

/// The language whose rules the names of a file follow: an ERB template is written in Ruby.
constexpr std::string_view program_of(std::string_view language) noexcept {
    return language == "erb" ? "ruby" : language;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_FAMILY_HPP
