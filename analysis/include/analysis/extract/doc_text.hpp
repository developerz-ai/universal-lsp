// What a doc comment or a docstring says, without the marks it is written with.
#ifndef ULSP_ANALYSIS_EXTRACT_DOC_TEXT_HPP
#define ULSP_ANALYSIS_EXTRACT_DOC_TEXT_HPP

#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// The lines of `raw` (FileFacts' defs.doc) without their marks: `///`, `/** ... */`, `#`,
/// `--`, `;;`, `(** *)`, `"""`. A line comment's mark is read from its first line, so no
/// language is named here and none has to say how it writes comments. Of documentation in XML
/// (`<summary>`) what it says, without the tags.
std::string doc_text(std::string_view raw);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_DOC_TEXT_HPP
