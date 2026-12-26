// What a file is compiled with as if its text stood there: `#include "commands.def"` in C.
// Such a file is in its includer's language, whatever it is called.
#ifndef ULSP_ANALYSIS_RESOLVE_INCLUDED_TEXT_HPP
#define ULSP_ANALYSIS_RESOLVE_INCLUDED_TEXT_HPP

#include "analysis/extract/file_facts.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct IncludedText {
    /// Where it is when it stands beside the includer; "" outside the workspace.
    std::string beside;
    /// The end of its path wherever it is: as written, without `./` and `../` in front.
    std::string ending;
};

/// Whether a file of `language` includes others as text.
bool includes_text(std::string_view language) noexcept;

/// Whether the file at `path` is a C or C++ header: whoever includes it has all that is in it,
/// what is `static` too.
bool is_header(std::string_view path) noexcept;

/// What the file `facts` are of, at `path`, includes by a name in quotes. Nothing in a
/// language whose imports name modules.
std::vector<IncludedText> included_texts(std::string_view path, const extract::FileFacts& facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_INCLUDED_TEXT_HPP
