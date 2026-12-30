// The strings of a Python file that stand for a type. `till: "Till | None"` means what it would
// without the quotes, once somebody asks: each is read as an annotation is (parse::QuotedTypes),
// and the queries of the language say of its names what they say of any.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_QUOTED_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_QUOTED_HPP

#include "analysis/extract/text_ref.hpp"
#include "analysis/parse/quoted_types.hpp"

#include <tree_sitter/api.h>

#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class PythonQuoted {
public:
    /// `source`: the text of the file, which outlives this.
    explicit PythonQuoted(std::string_view source) : source_(source), read_(source) {}

    /// The types of `root`, a tree of the file or of a program in it, in the order of the text; one
    /// in another, `'list["Till"]'`, after that. Not `asc` of `Literal["asc"]`, nor what
    /// `Annotated[Till, "text"]` has behind its type. The nodes live as long as this, the span
    /// until the next call.
    std::span<const TSNode> read(TSNode root);

    /// Where the ones stand that read() found in no other, ascending in each tree.
    std::span<const Span> places() const noexcept { return places_; }

private:
    /// The type that `string` is, if it is one, and those in it.
    void add(TSNode string);

    std::string_view source_;
    parse::QuotedTypes read_;
    std::vector<TSNode> types_; // of the last tree
    std::vector<Span> places_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_QUOTED_HPP
