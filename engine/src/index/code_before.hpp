// What stands before a place in a text, read back from it: the accessor (`.`, `->`, `::`) and the
// receiver before that. A comment between them, `# Load it once.` on the line above, is no part of
// the code, and nor is what a string has.
#ifndef ULSP_ENGINE_SRC_INDEX_CODE_BEFORE_HPP
#define ULSP_ENGINE_SRC_INDEX_CODE_BEFORE_HPP

#include "analysis/extract/rules.hpp"
#include "index/syntax_text.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::indexer {

/// Whether `code` may end with a comment that needs no line of its own.
bool closes_a_comment(std::string_view code);

struct Accessor {
    enum class Kind : std::uint8_t { none, member, path };
    Kind kind = Kind::none;
    std::size_t begin = 0; // where it starts
};

class CodeBefore {
public:
    /// Where nobody has a tree of the text: a comment is not told from code then.
    CodeBefore(std::string_view text, const analysis::extract::ReceiverRules& rules)
        : text_(text), rules_(rules) {}

    /// `tree`, one of `read`, is what reads the text there. Both must outlive this.
    CodeBefore(std::string_view text, const analysis::extract::ReceiverRules& rules,
               const SyntaxText& read, const SyntaxText::Tree& tree)
        : text_(text), rules_(rules), read_(&read), tree_(&tree) {}

    /// Where the code before `at` ends: past blanks, and the comments among them.
    std::size_t end(std::size_t at) const;

    /// The accessor that ends just before `at`. The `::` of a type, `total :: Int`, is none.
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
    /// Whether the `::` at `at`, which has a blank before it, begins a path, as in `return ::a::b`,
    /// and does not go on with one, as in `ns :: a`. Without a tree it is taken for a begin.
    bool from_root(std::size_t at) const;

    std::string_view text_;
    const analysis::extract::ReceiverRules& rules_;
    const SyntaxText* read_ = nullptr;
    const SyntaxText::Tree* tree_ = nullptr;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CODE_BEFORE_HPP
