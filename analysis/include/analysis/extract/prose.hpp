// Where a file's text is prose, by its grammar: comments, strings, and what a page says between
// its tags. A scan of the workspace for a name (engine/index/name_uses.hpp) asks what a place
// means, and of most places that no reference is at the answer is that somebody wrote about the
// thing. An extraction has the tree in its hands, so it writes down where; without that a scan
// parses the whole file again to find out (django: 48 of the 77 files that one `explore` parsed).
#ifndef ULSP_ANALYSIS_EXTRACT_PROSE_HPP
#define ULSP_ANALYSIS_EXTRACT_PROSE_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {
class InjectionNodes;
}

namespace ulsp::analysis::extract {

enum class ProseKind : std::uint8_t {
    comment,
    string,
    /// A regular expression, a character, the text in a JSX element.
    other,
    /// The page around a program (PHP outside of its tags): no prose, it names things.
    page,
};

/// A stretch whose innermost node is prose: `"a ${run} b"` is two of them.
struct Prose {
    Span span;
    ProseKind kind = ProseKind::comment;

    friend bool operator==(const Prose&, const Prose&) = default;
};

/// The prose of a tree, in order. `page`: the text is a page's (is_page). The words of a word_list
/// (code_words.hpp) are in none: they name things. It goes by every node, and shows each to
/// `embedded`, if there is one.
std::vector<Prose> find_prose(TSNode root, std::string_view text, bool page,
                              parse::InjectionNodes* embedded = nullptr);

/// `prose` as ProseMap reads it, some 3 bytes for each: the stretches that have a word, and that no
/// language of `guests`, sorted, reads by a grammar of its own. Those of one kind without a word
/// between them are one: the lines of a comment, the strings of a list.
std::string encode_prose(std::span<const Prose> prose, std::string_view text,
                         std::span<const Span> guests);

/// What encode_prose() wrote. Of a place that is in no stretch it says nothing: that may be code,
/// a word of a list or a guest's.
class ProseMap {
public:
    /// Of a file of which nothing is known.
    ProseMap() = default;
    /// Empty: nothing is known either. Throws InvariantError for bytes encode_prose() never wrote.
    explicit ProseMap(std::string_view encoded);

    bool known() const noexcept { return known_; }

    /// The kind of the stretch that holds all of [begin, end), which begins and ends with a byte of
    /// a word (name_byte): the `+` between two strings is of neither.
    std::optional<ProseKind> at(std::uint32_t begin, std::uint32_t end) const;

private:
    bool known_ = false;
    std::vector<Prose> prose_;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PROSE_HPP
