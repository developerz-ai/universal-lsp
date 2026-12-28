// What TypeScript says and the grammar has no place for. It then reads names side by side, and of
// a long file loses the block around them. So the parser is given something else that is as long
// (parse/prefix_macros.hpp).
#ifndef ULSP_ANALYSIS_PARSE_TS_UNREAD_HPP
#define ULSP_ANALYSIS_PARSE_TS_UNREAD_HPP

#include "analysis/parse/prefix_macros.hpp"

#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

/// `using file = open();`, `await using file = open();`, a `const` that is closed at the end of
/// its block: each `using` of `source` that declares something, which is read as `const`, and the
/// `await` in front of it, ascending. `using` is a name as well (`using = 1`, `for (using of
/// all)`), and is left where it is one.
std::vector<MacroSpan> ts_using_declarations(std::string_view source);

/// The `[]` of `import("./a").Item[]`, ascending. What a type of another file is by such a path no
/// lookup says, with the `[]` or without.
std::vector<MacroSpan> ts_import_arrays(std::string_view source);

/// `(handler: H): App` and then `<E>(handler: H<E>): App` on a line of its own, with no `;` between
/// them: the grammar ends a member at the line's end, but not where the next one begins with `<`,
/// and loses the type and what stands behind it. The blank before each such `<`, ascending, which
/// is read as `;`. One at the very start of its line is left, and one in a type that stands outside
/// of an `interface` and a `type`, as in `const on: { ... }`.
std::vector<MacroSpan> ts_generic_signatures(std::string_view source);

/// All three, ascending. For JavaScript too: its grammar has a `using` declaration, and so
/// everything that says what a `const` declares would have to say it twice.
std::vector<MacroSpan> ts_unread(std::string_view source);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_TS_UNREAD_HPP
