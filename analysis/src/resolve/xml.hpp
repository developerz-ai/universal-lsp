// A small XML reader for the build files resolution reads as data (MSBuild's
// .csproj, Directory.Build.props/.targets): elements, attributes, text, comments,
// CDATA and the predefined and numeric entities. Not a validating parser: a
// document type, an unknown entity or a malformed tag is refused, never guessed at.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_XML_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_XML_HPP

#include "engine/core/error.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct XmlElement {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attrs;
    /// The element's own character data, CDATA included, children's not.
    std::string text;
    std::vector<XmlElement> children;

    /// The attribute `key` (compared in any case, as MSBuild does); empty when absent.
    std::string_view attr(std::string_view key) const;
    bool has_attr(std::string_view key) const;
};

/// ASCII case-insensitive equality: MSBuild names compare so.
bool same_name(std::string_view a, std::string_view b) noexcept;

/// The one root element of `text`; a ConfigError saying where it stopped otherwise.
core::Result<XmlElement> read_xml(std::string_view text);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_XML_HPP
