// What the editor colours: a language's highlights.scm run over a tree and
// resolved to one style per byte. The rule is tree-sitter's own highlighter's
// (docs/plugins/authoring.md): on one node the last pattern in the file wins,
// and an inner node paints over the one around it.
#ifndef ULSP_ENGINE_LSP_HIGHLIGHT_HPP
#define ULSP_ENGINE_LSP_HIGHLIGHT_HPP

#include "analysis/parse/injections.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/locals.hpp"
#include "engine/core/once.hpp"

#include <cstdint>
#include <limits>
#include <optional>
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

/// What highlighting reads of a whole text, whatever range is asked: a name in the
/// range may be declared anywhere in a scope around it, and a combined injection has
/// ranges from all over the file. Kept with the text, one version pays for it once.
/// Safe to share between threads; borrows the text.
class HighlightScan {
public:
    /// The locals of `root`, or null for a language without a locals query. Throws
    /// `Cancelled` when `stop` fires first: the next caller reads them.
    const analysis::parse::LocalsIndex* locals(const analysis::parse::Language& language,
                                               TSNode root, std::string_view source,
                                               const std::stop_token& stop) const;

    /// The regions of `root` in other languages; the same of `stop`.
    std::span<const analysis::parse::InjectionRegion>
    injections(const analysis::parse::Language& language, TSNode root, std::string_view source,
               const std::stop_token& stop) const;

private:
    mutable core::Once locals_once_;
    mutable std::optional<analysis::parse::LocalsIndex> locals_;
    mutable core::Once injections_once_;
    mutable std::vector<analysis::parse::InjectionRegion> injections_;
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
    /// `root`'s, kept from an earlier request for the same text; null: none is.
    const HighlightScan* scan = nullptr;
};

/// Sorted, never overlapping, injected languages included; one may span lines.
/// Empty for a language whose plugin has no highlights.scm. Throws
/// `Cancelled` when `stop` fires, ConfigError for a query that does not compile.
std::vector<Highlight> highlight(const HighlightRequest& request);

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_HIGHLIGHT_HPP
