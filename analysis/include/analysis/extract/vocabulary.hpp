// The kinds and contexts extraction speaks, with their capture-name spellings.
// One table each, so query validation, extraction and the golden dumps can
// never disagree on a name.
#ifndef ULSP_ANALYSIS_EXTRACT_VOCABULARY_HPP
#define ULSP_ANALYSIS_EXTRACT_VOCABULARY_HPP

#include "analysis/extract/rules.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::extract {

enum class DefKind : std::uint8_t {
    function,
    method,
    class_,
    interface,
    module,
    type,
    constant,
    macro,
    variable,
    field,
    /// A document section (Markdown heading).
    section,
    /// What a web framework serves: `GET /users/:id`.
    route,
};

enum class RefContext : std::uint8_t {
    call,
    read,
    write,
    type,
    import,
    inherit,
    instantiate,
    decorate,
    /// A name that is a constant by its spelling (Ruby `GET`, `Rack::GET`): a
    /// class, a module or a constant value, never the method of that name.
    constant,
};

enum class TestKind : std::uint8_t { test, suite };

/// `@route.<part>`: what a route is made of (rules.hpp).
inline constexpr std::array<std::string_view, 17> route_captures{
    "part",  "path",       "path.whole", "path.piece", "method", "handler",
    "on",    "controller", "action",     "only",       "except", "prefix",
    "binds", "mounts",     "module",     "rails",      "chain"};

std::string_view to_string(DefKind kind) noexcept;
std::string_view to_string(RefContext context) noexcept;
std::string_view to_string(Visibility visibility) noexcept;
std::string_view to_string(TestKind kind) noexcept;
/// Name of one modifier bit (`modifier::async_` -> "async"); empty for a non-bit.
std::string_view modifier_name(std::uint16_t bit) noexcept;

/// `definition.<suffix>` -> kind; nullopt for an unknown suffix.
std::optional<DefKind> def_kind_from_capture(std::string_view suffix) noexcept;

/// `reference.<suffix>` -> context, tags.scm aliases included. `class` is
/// resolved per node by the extractor and reported here as `type`.
std::optional<RefContext> ref_context_from_capture(std::string_view suffix) noexcept;

/// Precedence when two captures claim one reference: the more specific wins.
int ref_context_rank(RefContext context) noexcept;

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_VOCABULARY_HPP
