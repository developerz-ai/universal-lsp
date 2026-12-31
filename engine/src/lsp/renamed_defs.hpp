// What a buffer calls otherwise than the text of its file that was indexed: `class Line` of what
// was `class Row`. Its members go by another full name then, and are the same members: whoever uses
// `Row.price` in a file that nobody touched uses the `Line.price` of this one.
#ifndef ULSP_ENGINE_SRC_LSP_RENAMED_DEFS_HPP
#define ULSP_ENGINE_SRC_LSP_RENAMED_DEFS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ulsp::indexer {
class Extracted;
} // namespace ulsp::indexer

namespace ulsp::lsp::detail {

/// Known for one alone of its kind that is gone from where another came, and for as many as that
/// that all had one name and have one now, the overloads of a function: of two others nobody tells
/// which is which. And only where the rest of it is as it was, a member of a type or the text
/// without the name: one that was deleted and one that was typed are two. Of a body of a few words,
/// `return 1`, only its length is known.
struct RenamedDefs {
    RenamedDefs() = default;
    /// `live` are the facts of `text`.
    RenamedDefs(const indexer::Extracted& file, const analysis::extract::FileFacts& live,
                std::string_view text);

    /// The full name of what is called otherwise, by the one it had: `A.Line` of `A.Row`, which
    /// says nothing of a `B.Row`.
    std::map<std::string, std::string, std::less<>> names;
    /// Those of the buffer that have their own name still, by their row in the indexed text; and
    /// the other way round.
    std::unordered_map<std::uint32_t, std::uint32_t> now;
    std::unordered_map<std::uint32_t, std::uint32_t> was;
    /// Those of the buffer that are called otherwise themselves: their row in the indexed text.
    std::unordered_map<std::uint32_t, std::uint32_t> called_before;

    /// `full`, what stands in front of a name in the indexed file, as the buffer has it.
    std::string translated(std::string_view full) const;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAMED_DEFS_HPP
