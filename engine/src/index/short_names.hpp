// C#'s `[Audit]`, which names the type `AuditAttribute` (a plugin's `extraction.attribute_suffix`):
// no search for that name finds it, and it follows the type's when that has another.
#ifndef ULSP_ENGINE_SRC_INDEX_SHORT_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_SHORT_NAMES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::indexer {

/// `Audit` of the type `row` called `AuditAttribute`; "" where an attribute writes its whole name.
std::string_view short_name(const IndexSnapshot& snap, analysis::index::Row row);

/// Whether reference `ref` spells `target` so.
bool by_short_name(const IndexSnapshot& snap, const analysis::extract::FileFacts& facts,
                   std::uint32_t ref, analysis::index::Row target);

/// What such a place has to say where `row` is called `name`: `Trace` for `TraceAttribute`, and
/// `Trace` too for a `Trace`. The whole of it where a type is called `Trace`: which of the two
/// `[Trace]` is no compiler says, and `[TraceAttribute]` is right wherever it stands. Of a `Trace`
/// beside a `TraceAttribute` nothing is: new_name() (engine/index/fixed_names.hpp) asks first.
std::string_view shortened(const IndexSnapshot& snap, analysis::index::Row row,
                           std::string_view name);

/// `name` without the end that an attribute leaves out, by the rules of its language.
std::string_view shortened(const analysis::extract::ExtractionRules& rules, std::string_view name);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SHORT_NAMES_HPP
