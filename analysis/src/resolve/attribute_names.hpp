// C#'s `[Audit]`, which names the class `AuditAttribute` (a plugin's `attribute_suffix`).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_ATTRIBUTE_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_ATTRIBUTE_NAMES_HPP

#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

class Lookup;

/// What the attribute written `text` from `enclosing` is: of the types `text` and `text` with
/// `suffix` the one that is built on System.Attribute, for C# refuses it where both are. Where
/// that does not tell them apart, either.
Outcome named_attribute(Lookup& lookup, Workspace& ws, std::string_view text,
                        std::string_view suffix, std::uint32_t enclosing);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_ATTRIBUTE_NAMES_HPP
