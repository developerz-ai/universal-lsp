// What belongs to a definition, for an edit of it: what wraps its node (`export`, `const a = 1;`,
// `template <class T>`), the attributes and decorators before it and its doc comment. An edit
// that takes the node alone gives them to whatever stands next: `@cache` to the function below,
// `#[cfg(test)]` to code that ships.
//
// The tree says most of it. A grammar calls an attribute one and a comment one (doc_comments.hpp),
// and a declaration around one definition is there for that definition. A plugin adds what no
// tree says: a wrapper by `extraction.wrappers`, a statement that is a definition's by
// `@doc.attribute` (Elixir's `@spec`).
//
// No fact of a file: made for an edit, and for the hash of a definition's text (DefDigest::body),
// and cached nowhere.
#ifndef ULSP_ANALYSIS_EXTRACT_DEF_EXTENTS_HPP
#define ULSP_ANALYSIS_EXTRACT_DEF_EXTENTS_HPP

#include "analysis/extract/text_ref.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// One attribute, decorator or template head before a definition, or its doc comment.
struct DefHead {
    Span at;
    std::string_view type; // the grammar's word for it; `comment` for a doc
};

struct DefExtent {
    /// The definition: its range, and the body that Dart's grammar has beside it.
    Span own;
    /// The definition with everything that is there for it alone.
    Span whole;
    /// Where the parts of `whole` before `own` start, the nearest to it first.
    std::vector<std::uint32_t> parts;
    /// What to cut, in document order, for the definition to be gone and nothing else: with
    /// the separator a list loses with it, and the whole lines where they hold nothing else.
    /// Empty when that is not certain; `uncertain` then says why.
    std::vector<Span> cut;
    std::string uncertain;
    /// Where a text put before it goes, and one put after it: at the start of its line and of
    /// the next, past its separator and the comment on its line. Or in the middle of a line, that
    /// other statements or elements share with it.
    std::uint32_t previous = 0;
    std::uint32_t next = 0;
};

struct DefExtents {
    /// Asked: the row of FileFacts::defs to say `target` of; kNone: of none.
    std::uint32_t row = kNone;
    /// Asked: the types of the file's values as well (Tier 3). An edit has no use for them, an
    /// index that wants to know what stands before each definition has.
    bool types = false;
    DefExtent target;
    /// Per row of FileFacts::defs: what stands before it that would mean another definition
    /// without it, in document order. None that the grammar has in the definition: C#'s
    /// `[Attribute] int a, b;`.
    std::vector<std::vector<DefHead>> heads;
    /// How many embedded regions (the script of a Vue file) do not parse: no error of the tree
    /// of the file.
    std::size_t broken_guests = 0;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_DEF_EXTENTS_HPP
