// Documentation written in XML: `/// <summary>Opens the <see cref="Store"/> file.</summary>`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_XML_DOC_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_XML_DOC_HPP

#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// Whether `text`, a comment without its marks, is documentation in XML: it begins as one does,
/// or has a `<see cref=...>`. No language is asked: C# writes these, and C++ under MSVC, and
/// nothing else opens a comment with `<summary>` or `<param name=`.
bool is_xml_doc(std::string_view text);

/// What it says: the text without the tags, each element of the top level a paragraph of its
/// own, `path: where` for `<param name="path">where</param>`, `Store` for the `<see>` above.
/// In one pass over `text`.
std::string xml_doc_text(std::string_view text);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_SRC_EXTRACT_XML_DOC_HPP
