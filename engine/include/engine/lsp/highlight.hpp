// What the editor colours: a language's highlights.scm run over a tree and
// resolved to one style per byte. The rule is tree-sitter's own highlighter's
// (docs/plugins/authoring.md): on one node the last pattern in the file wins,
// and an inner node paints over the one around it.
#ifndef ULSP_ENGINE_LSP_HIGHLIGHT_HPP
#define ULSP_ENGINE_LSP_HIGHLIGHT_HPP

#include "analysis/parse/language_registry.hpp"

#include <cstdint>
#include <limits>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp {

/// Indexes into highlight_types() and, as bits, highlight_modifiers().
struct HighlightStyle {
    std::uint32_t type = 0;
    std::uint32_t modifiers = 0;

    friend bool operator==(const HighlightStyle&, const HighlightStyle&) = default;
};

/// The semantic token legend, in order. A wire contract: append, never reorder.
std::span<const std::string_view> highlight_types() noexcept;
std::span<const std::string_view> highlight_modifiers() noexcept;

/// "function.defaultLibrary".
std::string style_name(HighlightStyle style);

struct Highlight {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    HighlightStyle style;
};

struct HighlightRequest {
    const analysis::parse::Language* language = nullptr;
    /// Finds the languages injections name.
    const analysis::parse::LanguageRegistry* registry = nullptr;
    TSNode root{};
    std::string_view source;
    /// Only highlights overlapping [from, to).
    std::uint32_t from = 0;
    std::uint32_t to = std::numeric_limits<std::uint32_t>::max();
    std::stop_token stop;
};

/// Sorted, never overlapping, injected languages included; one may span lines.
/// Empty for a language whose plugin has no highlights.scm. Throws
/// `Cancelled` when `stop` fires, ConfigError for a query that does not compile.
std::vector<Highlight> highlight(const HighlightRequest& request);

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_HIGHLIGHT_HPP
