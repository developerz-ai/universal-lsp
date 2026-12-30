// What stands before a place in a text, read back from it: the accessor (`.`, `->`, `::`) and the
// receiver before that. A comment between them, `# Load it once.` on the line above, is no part of
// the code, and nor is what a string has.
#ifndef ULSP_ENGINE_SRC_INDEX_CODE_BEFORE_HPP
#define ULSP_ENGINE_SRC_INDEX_CODE_BEFORE_HPP

#include "analysis/extract/rules.hpp"

#include <tree_sitter/api.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::indexer {

struct Accessor {
    enum class Kind : std::uint8_t { none, member, path };
    Kind kind = Kind::none;
    std::size_t begin = 0; // where it starts
};

class CodeBefore {
public:
    /// `root` is of the tree that reads the text there, null where nobody has one: a comment is not
    /// told from code then. `quotes_lost`: extract::quotes_lost_at() of it.
    CodeBefore(std::string_view text, const analysis::extract::ReceiverRules& rules,
               TSNode root = {}, std::uint32_t quotes_lost = 0)
        : text_(text), rules_(rules), root_(root), quotes_lost_(quotes_lost) {}

    /// Where the code before `at` ends: past blanks, and the comments among them.
    std::size_t end(std::size_t at) const;

    /// The accessor that ends just before `at`.
    Accessor accessor(std::size_t at) const;

    /// What stands before the accessor that begins at `at`: `a.b` as written, `?` for an expression
    /// no chain of names spells, "" for nothing. A module loaded in place (`require('./x').run`) is
    /// the word that loads it.
    std::string_view receiver(std::size_t at) const;

private:
    /// Where the comment that ends at `end` begins, if one does.
    std::optional<std::size_t> comment(std::size_t end) const;
    /// Whether what looks like an accessor at `begin`, before `at`, is a string's: PHP's
    /// `"Open.$till"`.
    bool in_prose(std::size_t begin, std::size_t at) const;

    std::string_view text_;
    const analysis::extract::ReceiverRules& rules_;
    TSNode root_;
    std::uint32_t quotes_lost_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CODE_BEFORE_HPP
