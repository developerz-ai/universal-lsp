// The types that Python writes in strings, `till: "Till | None"`: each is read by the grammar of an
// annotation, where it stands. So whoever reads annotations reads these too, and the names in them
// have their places in the file.
#ifndef ULSP_ANALYSIS_PARSE_QUOTED_TYPES_HPP
#define ULSP_ANALYSIS_PARSE_QUOTED_TYPES_HPP

#include "analysis/parse/ts_handles.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

class QuotedTypes {
public:
    /// `source`: the text of the trees whose strings are asked of; it outlives this.
    explicit QuotedTypes(std::string_view source) : source_(source) {}

    /// The `type` node that `string`, a node of that name, would have as an annotation without its
    /// quotes. Its places are those of the file, and it lives as long as this. Null for a string
    /// that is no type: a sentence, one with an escape or a prefix, two that are written as one.
    TSNode in(TSNode string);

    /// Whether a type is expected where `string`, a node of the file's tree or of one that in() has
    /// made, stands: in an annotation, and not where that has a value (types_until).
    bool expected(TSNode string);

    /// Up to where `node` of an annotation, or of a type in quotes, may have types in it: its end
    /// for `list[Till]`, `[Till, int]` and `Till | None`, that of the first argument for
    /// `Annotated[Till, "text"]`, its begin for what has none, as `Literal["asc"]`; also where the
    /// file imports one of these by another name.
    std::uint32_t types_until(TSNode node);

    /// Whether `assignment`, with a type, is one that in() read that type in: the text has none.
    static bool made(TSNode assignment, std::string_view source);

private:
    /// `Literal` where `name` is what the file calls it, else `name`; so of `Annotated`.
    std::string_view meant(std::string_view name);

    std::string_view source_;
    /// The names that meant() knows, with what each is; none before it had to look.
    std::optional<std::map<std::string_view, std::string_view>> renamed_;
    std::string shown_; // `source_`, but for `_:` before the types asked of last
    std::map<std::uint32_t, TreeHandle> trees_; // by where the string begins; null for no type
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_QUOTED_TYPES_HPP
