// What a doc comment or a docstring says, without the marks it is written with.
#ifndef ULSP_ANALYSIS_EXTRACT_DOC_TEXT_HPP
#define ULSP_ANALYSIS_EXTRACT_DOC_TEXT_HPP

#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// The lines of `raw` (FileFacts' defs.doc) without their marks: `///`, `/** ... */`, `#`,
/// `--`, `;;`, `(** *)`, `"""`. A line comment's mark is read from its first line. C# XML
/// documentation tags are dropped; for any other language `<value>` and `<item>` are words,
/// not markup. `language` is a plugin id (`csharp`), not a file extension.
std::string doc_text(std::string_view raw, std::string_view language);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_DOC_TEXT_HPP
